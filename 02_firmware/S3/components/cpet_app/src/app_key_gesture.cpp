/**
 * @file app_key_gesture.cpp
 * @brief 按键手势归类（纯逻辑实现）。判据见头文件的时序说明。
 */
#include "app_key_gesture.h"
#include <string.h>

app_key_timing_t app_key_timing_default(void) {
  app_key_timing_t t;
  t.long_ms = 600;
  t.double_ms = 350;
  t.bounce_ms = 25;
  return t;
}

void app_key_state_init(app_key_state_t* st, int count) {
  if (!st || count <= 0) return;
  memset(st, 0, sizeof(app_key_state_t) * (size_t)count);
}

const char* app_key_gesture_name(app_key_gesture_t g) {
  switch (g) {
    case APP_KEY_GESTURE_NONE:   return "none";
    case APP_KEY_GESTURE_SINGLE: return "single";
    case APP_KEY_GESTURE_LONG:   return "long";
    case APP_KEY_GESTURE_DOUBLE: return "double";
    default:                     return "?";
  }
}

app_key_gesture_t app_key_feed(app_key_state_t* st, int pressed, uint32_t now_ms,
                               const app_key_timing_t* tm) {
  if (!st) return APP_KEY_GESTURE_NONE;
  app_key_timing_t T = tm ? *tm : app_key_timing_default();

  if (pressed) {
    /* ---- 按下边沿 ---- */
    if (st->down) return APP_KEY_GESTURE_NONE;      /* 已在按住（去抖后不该发生） */
    st->down = 1;
    st->down_ms = now_ms;

    if (st->waiting_double) {
      /* 在双击窗口内又按下了一次。
       * ⚠️ 这里**不立刻报 DOUBLE** —— 要等这次抬起，否则"按下-按下-长按"
       * 会被误判成 DOUBLE。窗口本身由 app_key_poll 的超时兜住。 */
      return APP_KEY_GESTURE_NONE;
    }
    return APP_KEY_GESTURE_NONE;
  }

  /* ---- 抬起边沿 ---- */
  if (!st->down) return APP_KEY_GESTURE_NONE;       /* 没按过就抬起 */
  const uint32_t held = now_ms - st->down_ms;
  st->down = 0;

  /* 抖动：太短的"按下"忽略（不计入单击，也不计入双击的第一次） */
  if (held < T.bounce_ms) {
    if (!st->waiting_double) return APP_KEY_GESTURE_NONE;
    /* 已经在等第二次：这次抖动不算第二次，继续等 */
    return APP_KEY_GESTURE_NONE;
  }

  if (held >= T.long_ms) {
    /* 长按：不再参与双击判定（长按之后接一次短按不该算双击） */
    st->waiting_double = 0;
    return APP_KEY_GESTURE_LONG;
  }

  /* 短按（held < long_ms）*/
  if (st->waiting_double) {
    /* 这是第二次短按的抬起 ⇒ 双击成立 */
    st->waiting_double = 0;
    st->first_up_ms = now_ms;
    return APP_KEY_GESTURE_DOUBLE;
  }

  /* 第一次短按：**不报 SINGLE**，先等双击窗口（见头文件的取舍说明） */
  st->waiting_double = 1;
  st->first_up_ms = now_ms;
  return APP_KEY_GESTURE_NONE;
}

app_key_gesture_t app_key_poll(app_key_state_t* st, uint32_t now_ms,
                               const app_key_timing_t* tm) {
  if (!st) return APP_KEY_GESTURE_NONE;
  app_key_timing_t T = tm ? *tm : app_key_timing_default();

  /* ① 按住不放超过 long_ms ⇒ 长按（不必等抬起）。
   *    用 `down_ms != 0` 之外还要看 down —— down_ms 可能是 0（上电即按）。 */
  if (st->down) {
    if (now_ms - st->down_ms >= T.long_ms) {
      st->down = 0;              /* 已产出 LONG，后续抬起不再产出 */
      st->waiting_double = 0;
      return APP_KEY_GESTURE_LONG;
    }
    return APP_KEY_GESTURE_NONE;
  }

  /* ② 短按后双击窗口超时 ⇒ 单击 */
  if (st->waiting_double) {
    if (now_ms - st->first_up_ms >= T.double_ms) {
      st->waiting_double = 0;
      return APP_KEY_GESTURE_SINGLE;
    }
  }
  return APP_KEY_GESTURE_NONE;
}
