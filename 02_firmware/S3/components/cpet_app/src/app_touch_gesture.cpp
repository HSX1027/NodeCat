/**
 * @file app_touch_gesture.cpp
 * @brief 触摸手势归类（纯逻辑实现）。判据见头文件。
 */
#include "app_touch_gesture.h"

/* 与 cst820.h 的 cst820_event_t 保持一致；这里不 include 驱动头，
 * 以免把 ESP 依赖带进纯逻辑层（那样就上不了宿主机了）。 */
#define TOUCH_EV_NONE 0
#define TOUCH_EV_DOWN 1
#define TOUCH_EV_UP   2
#define TOUCH_EV_MOVE 3

app_touch_timing_t app_touch_timing_default(void) {
  app_touch_timing_t t;
  t.long_ms = 600;
  t.swipe_min_px = 400;
  t.bounce_ms = 20;
  return t;
}

void app_touch_state_init(app_touch_state_t* st) {
  if (!st) return;
  st->down = 0;
  st->x0 = st->y0 = st->x = st->y = 0;
  st->down_ms = 0;
}

uint8_t app_touch_region_of(uint16_t x, uint16_t y) {
  /* 先夹到范围内，越界坐标不该产生"区域 5"这种不存在的值 */
  if (x > APP_TOUCH_COORD_MAX) x = APP_TOUCH_COORD_MAX;
  if (y > APP_TOUCH_COORD_MAX) y = APP_TOUCH_COORD_MAX;
  const uint16_t half = APP_TOUCH_COORD_MAX / 2;
  const uint8_t col = (x <= half) ? 0 : 1;   /* 0=左 1=右 */
  const uint8_t row = (y <= half) ? 0 : 1;   /* 0=上 1=下 */
  /* 1=左上 2=右上 3=左下 4=右下 */
  return (uint8_t)(1 + col + row * 2);
}

const char* app_touch_gesture_name(app_touch_gesture_t g) {
  switch (g) {
    case APP_TOUCH_GESTURE_ANY:        return "any";
    case APP_TOUCH_GESTURE_TAP:        return "tap";
    case APP_TOUCH_GESTURE_SWIPE:      return "swipe";
    case APP_TOUCH_GESTURE_LONG_PRESS: return "long_press";
    default:                           return "?";
  }
}

app_touch_swipe_dir_t app_touch_swipe_dir(const app_touch_state_t* st) {
  if (!st) return TOUCH_SWIPE_NONE;
  const int32_t dx = (int32_t)st->x - (int32_t)st->x0;
  const int32_t dy = (int32_t)st->y - (int32_t)st->y0;
  const int32_t adx = dx < 0 ? -dx : dx;
  const int32_t ady = dy < 0 ? -dy : dy;
  if (adx == 0 && ady == 0) return TOUCH_SWIPE_NONE;
  if (adx >= ady) {
    return (dx < 0) ? TOUCH_SWIPE_LEFT : TOUCH_SWIPE_RIGHT;
  }
  return (dy < 0) ? TOUCH_SWIPE_UP : TOUCH_SWIPE_DOWN;
}

const char* app_touch_swipe_dir_name(app_touch_swipe_dir_t dir) {
  switch (dir) {
    case TOUCH_SWIPE_UP:    return "up";
    case TOUCH_SWIPE_DOWN:  return "down";
    case TOUCH_SWIPE_LEFT:  return "left";
    case TOUCH_SWIPE_RIGHT: return "right";
    default:                return "none";
  }
}

/* 曼哈顿位移：比欧氏距离省一次开方，且对"斜滑"同样敏感。
 * 判"是不是滑动"用绝对值之和就够了 —— 我们只需要一个稳定的阈值语义。 */
static uint32_t touch_delta(const app_touch_state_t* st) {
  const int32_t dx = (int32_t)st->x - (int32_t)st->x0;
  const int32_t dy = (int32_t)st->y - (int32_t)st->y0;
  return (uint32_t)((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy));
}

int app_touch_feed(app_touch_state_t* st, int ev, uint16_t x, uint16_t y,
                   uint32_t now_ms, const app_touch_timing_t* tm,
                   app_touch_gesture_t* out_gesture, uint8_t* out_region) {
  if (out_gesture) *out_gesture = APP_TOUCH_GESTURE_ANY;
  if (out_region)  *out_region = APP_TOUCH_REGION_ANY;
  if (!st) return 0;
  const app_touch_timing_t T = tm ? *tm : app_touch_timing_default();

  switch (ev) {
    case TOUCH_EV_DOWN:
      st->down = 1;
      st->x0 = x; st->y0 = y;
      st->x = x;  st->y = y;
      st->down_ms = now_ms;
      return 0;                       /* 按下不产生手势（见头文件的取舍） */

    case TOUCH_EV_MOVE:
      st->x = x; st->y = y;
      return 0;                       /* 移动只更新坐标，否则滑动会连续派发 */

    case TOUCH_EV_UP: {
      if (!st->down) return 0;        /* 没按下就抬起 */
      st->x = x; st->y = y;
      st->down = 0;
      const uint32_t held = now_ms - st->down_ms;
      if (held < T.bounce_ms) return 0;              /* 抖动忽略 */
      const uint32_t d = touch_delta(st);
      if (d >= T.swipe_min_px) {
        if (out_gesture) *out_gesture = APP_TOUCH_GESTURE_SWIPE;
        if (out_region)  *out_region = app_touch_region_of(st->x0, st->y0);
        return 1;
      }
      if (held < T.long_ms) {
        if (out_gesture) *out_gesture = APP_TOUCH_GESTURE_TAP;
        if (out_region)  *out_region = app_touch_region_of(st->x0, st->y0);
        return 1;
      }
      /* 按住够久但没动：抬起时补报 LONG_PRESS。
       * 若 poll() 已经报过，down 已被清掉，不会走到这里（也就不会重复）。 */
      if (out_gesture) *out_gesture = APP_TOUCH_GESTURE_LONG_PRESS;
      if (out_region)  *out_region = app_touch_region_of(st->x0, st->y0);
      return 1;
    }

    default:
      return 0;
  }
}

int app_touch_poll(app_touch_state_t* st, uint32_t now_ms,
                   const app_touch_timing_t* tm,
                   app_touch_gesture_t* out_gesture, uint8_t* out_region) {
  if (out_gesture) *out_gesture = APP_TOUCH_GESTURE_ANY;
  if (out_region)  *out_region = APP_TOUCH_REGION_ANY;
  if (!st || !st->down) return 0;
  const app_touch_timing_t T = tm ? *tm : app_touch_timing_default();

  /* 按住不动超过 long_ms ⇒ 直接报 LONG_PRESS，不必等抬起。
   * 报完把 down 清掉：否则每 20ms 轮询一次会**重复报**同一个长按。 */
  if (now_ms - st->down_ms >= T.long_ms) {
    st->down = 0;
    if (out_gesture) *out_gesture = APP_TOUCH_GESTURE_LONG_PRESS;
    if (out_region)  *out_region = app_touch_region_of(st->x0, st->y0);
    return 1;
  }
  return 0;
}
