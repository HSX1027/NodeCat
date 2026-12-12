/**
 * @file test_key_gesture.cpp
 * @brief 按键手势归类单元测试（**纯逻辑，无需 GPIO**）。
 *
 * 为什么值得单独测：v0.8.9 把真机按键边沿接进了规则引擎，但只派发 `SINGLE` ——
 * 因为 `long`/`double` 需要**时间信息**，而驱动层只给边沿。补上这层之后，
 * "什么时序算长按、什么时序算双击"成了判据，而这类判据在真机上**只能靠手指感觉**。
 *
 * 守住的不变量（每条都对应一个真实的误判）：
 *   ① 短按**不立刻**报 SINGLE —— 否则双击会被报成"两次单击"（规则跑两遍）
 *   ② 双击窗口内两次短按 ⇒ DOUBLE，且**只报一次**
 *   ③ 按住超 long_ms ⇒ LONG，**不等抬起**（长按不放也该有反应）
 *   ④ 长按之后接一次短按 **不是**双击
 *   ⑤ 抖动（短于 bounce_ms）不计入单击 / 不破坏等待中的双击
 *   ⑥ 同一次按住期间重复"按下"边沿不破坏状态
 */
#include <cstdio>
#include <cstring>
#include "app_key_gesture.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 用显式时序做测试，避免依赖默认值 */
static app_key_timing_t T;
static app_key_state_t st;

static void reset() { app_key_state_init(&st, 1); }
static app_key_gesture_t feed(int pressed, uint32_t t) { return app_key_feed(&st, pressed, t, &T); }
static app_key_gesture_t poll(uint32_t t) { return app_key_poll(&st, t, &T); }

int main() {
  printf("=== app_key_gesture 单元测试（按键手势归类）===\n\n");

  T.long_ms = 600; T.double_ms = 350; T.bounce_ms = 25;

  /* ---- 1. 默认值与名字 ---- */
  printf("[1] 默认值\n");
  {
    app_key_timing_t d = app_key_timing_default();
    check(d.long_ms == 600, "默认 long_ms = 600");
    check(d.double_ms == 350, "默认 double_ms = 350");
    check(d.bounce_ms == 25, "默认 bounce_ms = 25");
    check(strcmp(app_key_gesture_name(APP_KEY_GESTURE_SINGLE), "single") == 0, "名字 single");
    check(strcmp(app_key_gesture_name(APP_KEY_GESTURE_LONG), "long") == 0, "名字 long");
    check(strcmp(app_key_gesture_name(APP_KEY_GESTURE_DOUBLE), "double") == 0, "名字 double");
    check(strcmp(app_key_gesture_name(APP_KEY_GESTURE_NONE), "none") == 0, "名字 none");
  }

  /* ---- 2. 单击：按下-抬起，抬起时**不报**，窗口超时才报 ---- */
  printf("\n[2] 单击\n");
  {
    reset();
    check(feed(1, 1000) == APP_KEY_GESTURE_NONE, "按下 -> 不产生手势");
    /* 短按 100ms 后抬起 */
    check(feed(0, 1100) == APP_KEY_GESTURE_NONE,
          "抬起 **不立刻**报 SINGLE（要等双击窗口）");
    check(poll(1200) == APP_KEY_GESTURE_NONE, "窗口未到 -> 仍不报");
    check(poll(1100 + 350) == APP_KEY_GESTURE_SINGLE, "窗口到 -> SINGLE");
    check(poll(2000) == APP_KEY_GESTURE_NONE, "SINGLE 只报一次（不重复）");
  }

  /* ---- 3. 双击 ---- */
  printf("\n[3] 双击\n");
  {
    reset();
    feed(1, 1000); feed(0, 1080);                      /* 第一次短按 */
    check(poll(1100) == APP_KEY_GESTURE_NONE, "第一次短按后仍在等第二次");
    feed(1, 1200);                                     /* 窗口内第二次按下 */
    check(feed(0, 1260) == APP_KEY_GESTURE_DOUBLE, "第二次抬起 -> DOUBLE");
    check(poll(1600) == APP_KEY_GESTURE_NONE,
          "DOUBLE 之后不再冒出一次 SINGLE（双击只报一次）");
  }

  /* ---- 4. 长按 ---- */
  printf("\n[4] 长按\n");
  {
    /* 4a: 按住超过 long_ms 且一直不抬 -> poll 出 LONG */
    reset();
    feed(1, 1000);
    check(poll(1500) == APP_KEY_GESTURE_NONE, "按住 500ms（<600）-> 还不是长按");
    check(poll(1600) == APP_KEY_GESTURE_LONG, "按住 600ms -> LONG（不等抬起）");
    check(feed(0, 1700) == APP_KEY_GESTURE_NONE, "LONG 之后抬起不再产出");
    check(poll(2000) == APP_KEY_GESTURE_NONE, "LONG 之后也不再冒 SINGLE");

    /* 4b: 按住够久然后抬起 -> 抬起时就报 LONG */
    reset();
    feed(1, 1000);
    check(feed(0, 1700) == APP_KEY_GESTURE_LONG, "按住 700ms 后抬起 -> LONG");
  }

  /* ---- 5. 长按之后接短按**不是**双击 ---- */
  printf("\n[5] 长按+短按 不是双击\n");
  {
    reset();
    feed(1, 1000);
    check(feed(0, 1800) == APP_KEY_GESTURE_LONG, "长按 800ms -> LONG");
    feed(1, 1900);
    check(feed(0, 1950) == APP_KEY_GESTURE_NONE,
          "紧接着的短按不构成 DOUBLE（被当成新的第一次）");
    check(poll(1950 + 350) == APP_KEY_GESTURE_SINGLE, "它自己超时后成为 SINGLE");
  }

  /* ---- 6. 抖动 ---- */
  printf("\n[6] 抖动\n");
  {
    /* 6a: 极短按下（<bounce_ms）不产生手势 */
    reset();
    feed(1, 1000);
    check(feed(0, 1010) == APP_KEY_GESTURE_NONE, "10ms 抖动抬起 -> 无手势");
    check(poll(1100) == APP_KEY_GESTURE_NONE, "抖动不进入等待双击");
    check(poll(2000) == APP_KEY_GESTURE_NONE, "也不会在窗口后变成 SINGLE");

    /* 6b: 等待双击期间的抖动不破坏状态 */
    reset();
    feed(1, 1000); feed(0, 1080);                    /* 第一次短按，进入等待 */
    feed(1, 1150);
    check(feed(0, 1160) == APP_KEY_GESTURE_NONE, "等待期间的抖动抬起 -> 不报 DOUBLE");
    feed(1, 1200);                                   /* 真正的第二次 */
    check(feed(0, 1260) == APP_KEY_GESTURE_DOUBLE, "抖动之后仍能正确判出 DOUBLE");
  }

  /* ---- 7. 边界与稳健性 ---- */
  printf("\n[7] 边界\n");
  {
    reset();
    check(feed(0, 1000) == APP_KEY_GESTURE_NONE, "未按下就抬起 -> 无手势（不崩）");

    reset();
    feed(1, 1000);
    check(feed(1, 1050) == APP_KEY_GESTURE_NONE, "按住期间重复按下边沿 -> 无手势且不重置");
    check(feed(0, 1700) == APP_KEY_GESTURE_LONG, "重复按下不破坏长按判定（仍从 1000 起算）");

    /* 恰好等于阈值：long_ms 应算长按（>=） */
    reset();
    feed(1, 1000);
    check(feed(0, 1600) == APP_KEY_GESTURE_LONG, "恰好按住 long_ms -> LONG（>= 语义）");

    /* null 参数不崩 */
    check(app_key_feed(nullptr, 1, 0, &T) == APP_KEY_GESTURE_NONE, "st=nullptr -> NONE（不崩）");
    check(app_key_poll(nullptr, 0, &T) == APP_KEY_GESTURE_NONE, "poll st=nullptr -> NONE（不崩）");
    reset();
    feed(1, 1000);
    check(app_key_poll(&st, 1700, nullptr) == APP_KEY_GESTURE_LONG,
          "tm=nullptr -> 用默认时序（600）仍判出 LONG");

    /* 多键：状态互相独立 */
    app_key_state_t keys[APP_KEY_COUNT];
    app_key_state_init(keys, APP_KEY_COUNT);
    app_key_feed(&keys[0], 1, 1000, &T);
    check(app_key_feed(&keys[1], 1, 1000, &T) == APP_KEY_GESTURE_NONE, "键 1 按下不影响键 0");
    check(app_key_feed(&keys[0], 0, 1700, &T) == APP_KEY_GESTURE_LONG, "键 0 独立判出 LONG");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
