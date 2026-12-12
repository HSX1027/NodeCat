/**
 * @file test_touch_gesture.cpp
 * @brief 触摸手势归类单元测试（**纯逻辑，无需触摸屏**）。
 *
 * 为什么值得单独测：`poll_touch()` 原来派发的事件**不带 region / gesture**
 * （两个字段都是 0），而 `match()` 里 `r.key == 0 || ...` 比的是**规则自己**
 * 有没有限定 ⇒ 写了 `gesture:"swipe"` 或 `region:3` 的规则
 * **永远不会触发**（死了），且不报任何错。
 *
 * ⚠️ 我最初把后果猜反了（以为"任何触摸都会触发所有手势规则"）。
 *    实际方向是"死规则"而非"误报" —— 详见 §6 里那条断言的说明。
 *    两者都静默，但**猜错方向会让人去修错的地方**。
 *
 * 所以这组用例守两件事：
 *   ① 手势归类本身正确（tap / swipe / long_press 各自成立的条件）
 *   ② **编号契约**：本模块的手势码必须与 `io_engine` 的 GESTURE_NAMES 一致 ——
 *      错位不会报错，只会让"滑动"触发"长按"的规则。
 */
#include <cstdio>
#include <cstring>
#include "app_touch_gesture.h"
#include "io_engine.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static app_touch_timing_t T;
static app_touch_state_t st;
static app_touch_gesture_t g;
static uint8_t reg;

static void reset() { app_touch_state_init(&st); }

/* 返回是否产生手势 */
static int feed(int ev, uint16_t x, uint16_t y, uint32_t t) {
  g = APP_TOUCH_GESTURE_ANY; reg = APP_TOUCH_REGION_ANY;
  return app_touch_feed(&st, ev, x, y, t, &T, &g, &reg);
}
static int poll(uint32_t t) {
  g = APP_TOUCH_GESTURE_ANY; reg = APP_TOUCH_REGION_ANY;
  return app_touch_poll(&st, t, &T, &g, &reg);
}

int main() {
  printf("=== app_touch_gesture 单元测试 ===\n\n");
  T = app_touch_timing_default();

  /* ---- 1. 默认值与区域划分 ---- */
  printf("[1] 区域划分\n");
  {
    check(T.long_ms == 600 && T.swipe_min_px == 400 && T.bounce_ms == 20, "默认时序");
    check(app_touch_region_of(0, 0) == 1, "左上 -> 1");
    check(app_touch_region_of(4095, 0) == 2, "右上 -> 2");
    check(app_touch_region_of(0, 4095) == 3, "左下 -> 3");
    check(app_touch_region_of(4095, 4095) == 4, "右下 -> 4");
    check(app_touch_region_of(2000, 2000) == 1, "正中偏左上 -> 1（half 含等于）");
    check(app_touch_region_of(65535, 65535) == 4, "越界坐标被夹住 -> 4（不是区域 5）");
    check(APP_TOUCH_REGION_ANY == 0, "ANY 区域是 0（规则通配语义）");
  }

  /* ---- 2. 单击 ---- */
  printf("\n[2] 单击\n");
  {
    reset();
    check(feed(1, 500, 500, 1000) == 0, "按下不产生手势");
    check(feed(2, 500, 500, 1080) == 1, "快速抬起 -> 产生手势");
    check(g == APP_TOUCH_GESTURE_TAP, "手势 = tap");
    check(reg == 1, "区域取自**按下点**（500,500 在左上）");
  }

  /* ---- 3. 滑动 ---- */
  printf("\n[3] 滑动\n");
  {
    reset();
    feed(1, 500, 500, 1000);
    check(feed(3, 1500, 500, 1040) == 0, "MOVE 不产生手势（否则会连续派发）");
    check(feed(2, 1500, 500, 1080) == 1, "位移够大，抬起 -> 手势");
    check(g == APP_TOUCH_GESTURE_SWIPE, "手势 = swipe");
    check(reg == 1, "区域取自起点（左上）");

    /* 边界：恰好等于阈值应判为滑动（>= 语义） */
    reset();
    feed(1, 100, 100, 1000);
    feed(2, 500, 100, 1080);            /* dx = 400 = swipe_min_px */
    check(g == APP_TOUCH_GESTURE_SWIPE, "位移恰好等于阈值 -> swipe（>= 语义）");

    /* 差一点：375 < 400 -> 不是滑动 */
    reset();
    feed(1, 100, 100, 1000);
    feed(2, 475, 100, 1080);            /* dx = 375 */
    check(g == APP_TOUCH_GESTURE_TAP, "位移不足阈值 -> tap（不是 swipe）");
  }

  /* ---- 4. 长按 ---- */
  printf("\n[4] 长按\n");
  {
    /* 4a: 按住不动，poll 到点即报（不等抬起） */
    reset();
    feed(1, 3000, 3000, 1000);
    check(poll(1500) == 0, "按住 500ms（<600）-> 还不是长按");
    check(poll(1600) == 1, "按住 600ms -> 报 long_press（不等抬起）");
    check(g == APP_TOUCH_GESTURE_LONG_PRESS, "手势 = long_press");
    check(reg == 4, "区域取自起点（右下）");
    check(poll(1800) == 0, "长按**不重复报**（每 20ms 轮询只报一次）");
    check(feed(2, 3000, 3000, 1900) == 0, "已报过之后抬起不再产生手势");

    /* 4b: 按住够久但期间没 poll，抬起时补报 */
    reset();
    feed(1, 100, 100, 1000);
    check(feed(2, 100, 100, 1700) == 1, "按住 700ms 后抬起 -> 补报 long_press");
    check(g == APP_TOUCH_GESTURE_LONG_PRESS, "手势 = long_press");
  }

  /* ---- 5. 抖动与稳健性 ---- */
  printf("\n[5] 抖动与边界\n");
  {
    reset();
    check(feed(2, 100, 100, 1000) == 0, "未按下就抬起 -> 无手势（不崩）");

    reset();
    feed(1, 100, 100, 1000);
    check(feed(2, 100, 100, 1010) == 0, "10ms 抖动抬起 -> 无手势（< bounce_ms）");

    reset();
    check(poll(1000) == 0, "空闲时 poll -> 无手势");

    check(app_touch_feed(nullptr, 1, 0, 0, 0, &T, &g, &reg) == 0, "st=nullptr -> 0（不崩）");
    check(app_touch_poll(nullptr, 0, &T, &g, &reg) == 0, "poll st=nullptr -> 0（不崩）");
    reset();
    feed(1, 100, 100, 1000);
    check(app_touch_poll(&st, 1700, nullptr, &g, &reg) == 1, "tm=nullptr -> 用默认时序");
    check(g == APP_TOUCH_GESTURE_LONG_PRESS, "默认时序下仍判 long_press");

    /* 输出指针可为空 */
    reset();
    feed(1, 100, 100, 1000);
    check(app_touch_feed(&st, 2, 100, 100, 1080, &T, nullptr, nullptr) == 1,
          "out 指针可传 nullptr（不崩）");

    check(strcmp(app_touch_gesture_name(APP_TOUCH_GESTURE_TAP), "tap") == 0, "名字 tap");
    check(strcmp(app_touch_gesture_name(APP_TOUCH_GESTURE_SWIPE), "swipe") == 0, "名字 swipe");
    check(strcmp(app_touch_gesture_name(APP_TOUCH_GESTURE_LONG_PRESS), "long_press") == 0,
          "名字 long_press");
    check(strcmp(app_touch_gesture_name(APP_TOUCH_GESTURE_ANY), "any") == 0, "名字 any");
  }

  /* ---- 6. 🔴 编号契约：必须与 io_engine 的 GESTURE_NAMES 一致 ----
   * 这是本测试最重要的部分。规则里的 `gesture:"swipe"` 由引擎按名字表转成编号，
   * 而固件派发事件时用的是**本模块的编号** ⇒ 两边错位不会报错，
   * 只会让"滑动"触发"长按"的规则。 */
  printf("\n[6] 与 io_engine 的手势编号契约\n");
  {
    struct Pair { app_touch_gesture_t mine; const char* name; };
    const Pair pairs[] = {
      { APP_TOUCH_GESTURE_TAP,        "tap" },
      { APP_TOUCH_GESTURE_SWIPE,      "swipe" },
      { APP_TOUCH_GESTURE_LONG_PRESS, "long_press" },
    };
    /* 逐条用**引擎自己**去解析这些名字，断言解析出的编号与我的枚举相同。
     * 做法：装一条用该手势的规则，然后派发"我算出的手势码"，必须命中；
     * 再用**别的**手势码派发，必须**不**命中 —— 后者才能证明编号没串台。 */
    struct NullH : public HardwareHal {
      int beeps = 0;
      void led_set(uint32_t) override {}
      void led_flash(uint32_t, uint16_t, uint16_t) override {}
      void led_pulse(uint32_t, uint16_t) override {}
      void beep(uint16_t, uint16_t) override { ++beeps; }
      void ui_page(UiPage) override {}
      void ui_face(Face) override {}
      void ui_text(const char*) override {}
      void a2dp_mute(bool) override {}
      void a2dp_volume(uint8_t) override {}
      void mp3_control(Mp3Cmd) override {}
      void backlight(uint8_t) override {}
      void timer_set(const char*, uint32_t) override {}
      void system_action(SystemAction) override {}
      int32_t sensor_read(SensorId) override { return 0; }
      int32_t input_read(InputSrc) override { return 0; }
      void notify(uint32_t) override {}
    };
    int ok_cases = 0;
    for (const Pair& p : pairs) {
      char json[400];
      snprintf(json, sizeof(json),
        "{\"schema_version\":\"1.0.0\",\"name\":\"t\",\"rules\":["
        "{\"id\":\"r\",\"enabled\":true,\"when\":{\"type\":\"touch_gesture\",\"gesture\":\"%s\"},"
        "\"then\":[{\"do\":\"beep\",\"freq_hz\":440,\"duration_ms\":10}]}]}", p.name);
      NullH h;
      IoRuleEngine eng(h);
      char err[160] = {0};
      if (!eng.load(json, strlen(json), err, sizeof(err))) {
        printf("       [diag] 装载 %s 失败: %s\n", p.name, err);
        continue;
      }
      IoRuleEngine::Event ev;
      ev.type  = IoRuleEngine::TriggerType::TOUCH;
      ev.key   = 0;                       /* 区域任意 */
      ev.value = (int32_t)p.mine;         /* **我的**手势码 */
      auto d = eng.dispatch(ev);
      if (d.matched && h.beeps == 1) ++ok_cases;
      else printf("       [diag] %s（码 %d）未命中\n", p.name, (int)p.mine);
    }
    check(ok_cases == 3, "3 个手势名与我的枚举编号一一对应（未错位）");

    /* 串台检查：tap 的规则不该被 swipe 的码触发 */
    {
      NullH h;
      IoRuleEngine eng(h);
      const char* json =
        "{\"schema_version\":\"1.0.0\",\"name\":\"t\",\"rules\":["
        "{\"id\":\"r\",\"enabled\":true,\"when\":{\"type\":\"touch_gesture\",\"gesture\":\"tap\"},"
        "\"then\":[{\"do\":\"beep\",\"freq_hz\":440,\"duration_ms\":10}]}]}";
      char err[160] = {0};
      check(eng.load(json, strlen(json), err, sizeof(err)), "装载 tap 规则");
      IoRuleEngine::Event ev;
      ev.type = IoRuleEngine::TriggerType::TOUCH;
      ev.value = (int32_t)APP_TOUCH_GESTURE_SWIPE;
      check(!eng.dispatch(ev).matched, "swipe 的码**不**触发 tap 规则（编号不串台）");
      ev.value = (int32_t)APP_TOUCH_GESTURE_TAP;
      check(eng.dispatch(ev).matched, "tap 的码触发 tap 规则");
    }

    /* 🔴 这一条记录**原来那个 bug 的真实形状** ——
     * 而它的形状与我最初的猜测**相反**，所以必须写下来。
     *
     * `match()` 里是：
     *     (r.key == 0 || r.key == ev.key) && (r.value == 0 || r.value == ev.value)
     * 注意两个 `== 0` 比的是**规则自己的** key/value（即"规则没限定"），
     * **不是**事件的值。所以：
     *
     *   · 老代码派发 `ev.value = 0`（不带任何字段）；
     *   · 规则写的是 `gesture:"swipe"` ⇒ **规则**的 value = 2 ⇒ `2 == 0` 不成立
     *     ⇒ **不匹配**。
     *
     * ⇒ 后果是"手势/区域规则**从来不触发**"（死了），
     *   **而不是**我一度以为的"任何触摸都触发所有手势规则"（误报）。
     *   两者都静默，但方向相反 —— 而"死规则"与前面 7 次同类缺陷是同一个形状。
     *
     * 只有**完全通配**的规则（既不限区域也不限手势，`ev.key=0 && ev.value=0`
     * 恰好满足 `r.key==0 && r.value==0`）才会触发。 */
    {
      NullH h;
      IoRuleEngine eng(h);
      const char* json =
        "{\"schema_version\":\"1.0.0\",\"name\":\"t\",\"rules\":["
        "{\"id\":\"r\",\"enabled\":true,\"when\":{\"type\":\"touch_gesture\",\"gesture\":\"swipe\"},"
        "\"then\":[{\"do\":\"beep\",\"freq_hz\":440,\"duration_ms\":10}]}]}";
      char err[160] = {0};
      eng.load(json, strlen(json), err, sizeof(err));
      IoRuleEngine::Event ev;
      ev.type = IoRuleEngine::TriggerType::TOUCH;
      ev.value = 0;                       /* ← 老代码派发的值 */
      check(!eng.dispatch(ev).matched,
            "value=0 **不**触发 swipe 规则 ⇒ 老代码下该规则**永远是死的**");
    }
    /* 对照：只在**规则完全通配**时 ev=0 才匹配（那正是"没限定"的语义） */
    {
      NullH h;
      IoRuleEngine eng(h);
      const char* json =
        "{\"schema_version\":\"1.0.0\",\"name\":\"t\",\"rules\":["
        "{\"id\":\"r\",\"enabled\":true,\"when\":{\"type\":\"touch_gesture\"},"
        "\"then\":[{\"do\":\"beep\",\"freq_hz\":440,\"duration_ms\":10}]}]}";
      char err[160] = {0};
      check(eng.load(json, strlen(json), err, sizeof(err)), "装载不限手势的规则");
      IoRuleEngine::Event ev;
      ev.type = IoRuleEngine::TriggerType::TOUCH;
      ev.value = 0;
      check(eng.dispatch(ev).matched,
            "不限手势的规则在 ev.value=0 时匹配（这才是 0 的通配语义）");
    }
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
