#ifndef APP_TOUCH_GESTURE_H
#define APP_TOUCH_GESTURE_H

/**
 * @file app_touch_gesture.h
 * @brief 把触摸的**原始边沿 + 坐标**归类成 tap / swipe / long_press，并算出区域。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要它（实测缺口，第 8 次同类）
 * ══════════════════════════════════════════════════════════════════════════
 * `hal_bridge.cpp` 的 `poll_touch()` 只在 DOWN 时派发一个**不带任何字段**的事件：
 *
 *     IoRuleEngine::Event e;
 *     e.type = IoRuleEngine::TriggerType::TOUCH;   // e.key / e.value 都是 0
 *     io_engine.dispatch(e);
 *
 * 而规则引擎里 `key`（区域）与 `value`（手势码）**默认就是 0**，`match()` 是：
 *
 *     case TriggerType::TOUCH: return (r.key == 0 || r.key == ev.key) &&
 *                                     (r.value == 0 || r.value == ev.value);
 *
 * ⚠️ 注意两个 `== 0` 比的是**规则自己的**字段（"规则有没有限定"），
 *    不是事件的值。所以后果是：
 *   · 写 `gesture:"swipe"` 的规则 ⇒ 规则 value=2，而事件 value=0 ⇒ **不匹配**
 *     ⇒ 这条规则**永远不触发**；`region:N` 同理。
 *   · 只有**完全通配**的规则（既没写 region 也没写 gesture）才碰巧会触发。
 *   ⇒ 现象是"我写的手势规则毫无反应"，**死规则**，且不报任何错。
 *
 *    我最初把方向猜反了（以为"任何触摸都会触发所有手势规则"）。
 *    两者都静默，但**猜错方向会让人去修错的地方** —— 已由宿主用例钉住真实形状。
 *
 * 前面 7 次同类缺陷都是"能力在、AI 不知道"或"没人调用"；
 * 这第 8 次是**触发器字段没被填**，形态不同、危害同样实在。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 判据（全部可在宿主机逐条断言）
 * ══════════════════════════════════════════════════════════════════════════
 *   按下 ──┐
 *          │ 位移 >= swipe_min_px（曼哈顿距离）⇒ **SWIPE**（抬起时定案）
 *          │ 按住 >= long_ms 且位移小      ⇒ **LONG_PRESS**（可不等抬起）
 *          └ 抬起时：位移小且时长短         ⇒ **TAP**
 *
 * ⚠️ 与按键手势一致的取舍：**TAP 在抬起时才成立**，不是按下就报 ——
 *    否则"按下"会先报一次 TAP，用户一次轻点后续做滑动又会多报一次。
 *
 * ⚠️ 区域用**固定 2×2**（左上/右上/左下/右下），编号 1..4。
 *    刻意不做 3×3 或自由分区：区域只是"规则的粗筛"，越细越难让用户预测，
 *    而 0 保留给"任意区域"，正好是规则引擎的通配语义。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 与 io_engine 的 GESTURE_NAMES 顺序**必须一致**（0=任意 / 1=tap / 2=swipe / 3=long_press）。
 *  这个对应关系由宿主契约测试钉住（见 test_touch_gesture.cpp）。 */
typedef enum {
  APP_TOUCH_GESTURE_ANY        = 0,
  APP_TOUCH_GESTURE_TAP        = 1,
  APP_TOUCH_GESTURE_SWIPE      = 2,
  APP_TOUCH_GESTURE_LONG_PRESS = 3
} app_touch_gesture_t;

/** 滑动方向（与旧 app_touch_gesture_t 解耦，保持规则引擎与 test_touch_gesture 100% 兼容） */
typedef enum {
  TOUCH_SWIPE_NONE  = 0,
  TOUCH_SWIPE_UP    = 1,
  TOUCH_SWIPE_DOWN  = 2,
  TOUCH_SWIPE_LEFT  = 3,
  TOUCH_SWIPE_RIGHT = 4
} app_touch_swipe_dir_t;

/** 区域编号：0=任意（规则通配用），1..4 = 左上/右上/左下/右下 */
#define APP_TOUCH_REGION_ANY 0

/** 面板原始坐标范围（CST820 报的是 0..TOUCH_COORD_MAX 比例值）。
 *  与 amoled_co5300 的 410×502 无关：这里只做**相对分格**，不需要真实像素。 */
#define APP_TOUCH_COORD_MAX 4095

typedef struct {
  uint16_t long_ms;       /* 按住多久算长按（默认 600，与按键一致） */
  uint16_t swipe_min_px;  /* 位移多少算滑动（默认 400，约 1/10 屏宽） */
  uint16_t bounce_ms;     /* 短于此的按下忽略（默认 20，给触摸去抖留余量） */
} app_touch_timing_t;

typedef struct {
  uint8_t  down;          /* 当前是否按住 */
  uint16_t x0, y0;        /* 本次按下的起点（用于算位移） */
  uint16_t x, y;          /* 最新坐标 */
  uint32_t down_ms;
} app_touch_state_t;

app_touch_timing_t app_touch_timing_default(void);
void app_touch_state_init(app_touch_state_t* st);

/** 坐标 → 区域编号（1..4）。越界坐标会被夹到范围内。 */
uint8_t app_touch_region_of(uint16_t x, uint16_t y);

/**
 * @brief 喂一个触摸边沿 / 坐标更新。
 *
 * @param st       状态
 * @param ev       事件：0=NONE 1=DOWN 2=UP 3=MOVE（与 cst820_event_t 对齐）
 * @param x,y      当前坐标（UP 时通常是最末坐标）
 * @param now_ms   单调毫秒
 * @param tm       时序参数（nullptr ⇒ 默认）
 * @param out_gesture 输出：产生的手势；未产生则填 ANY
 * @param out_region  输出：手势所属区域（产生手势时有效）
 * @return 1 = 本次产生了一个手势（应派发事件）；0 = 没有
 *
 * ⚠️ MOVE 只更新坐标、**不产生手势** —— 否则滑动过程中会连续派发。
 */
int app_touch_feed(app_touch_state_t* st, int ev, uint16_t x, uint16_t y,
                   uint32_t now_ms, const app_touch_timing_t* tm,
                   app_touch_gesture_t* out_gesture, uint8_t* out_region);

/**
 * @brief 周期调用：按住不放超过 long_ms ⇒ LONG_PRESS（不等抬起）。
 * @return 1 = 产生了一个手势
 */
int app_touch_poll(app_touch_state_t* st, uint32_t now_ms,
                   const app_touch_timing_t* tm,
                   app_touch_gesture_t* out_gesture, uint8_t* out_region);

const char* app_touch_gesture_name(app_touch_gesture_t g);

/** 根据最近一次滑动的起点/终点计算主方向（|dx| >= |dy| ? LEFT/RIGHT : UP/DOWN） */
app_touch_swipe_dir_t app_touch_swipe_dir(const app_touch_state_t* st);
const char* app_touch_swipe_dir_name(app_touch_swipe_dir_t dir);

#ifdef __cplusplus
}
#endif

#endif /* APP_TOUCH_GESTURE_H */
