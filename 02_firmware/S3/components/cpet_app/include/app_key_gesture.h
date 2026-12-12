#ifndef APP_KEY_GESTURE_H
#define APP_KEY_GESTURE_H

/**
 * @file app_key_gesture.h
 * @brief 把"按下/抬起"两个**边沿**归类成 SINGLE / LONG / DOUBLE。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要这一层（实测缺口）
 * ══════════════════════════════════════════════════════════════════════════
 * v0.8.9 把真机按键边沿接进了规则引擎，但桥接**只派发 `SINGLE`**，理由写在那里：
 * 驱动层只报"按下/抬起"，而 `long`/`double` 需要**时间信息**。
 * 于是规则模式里 `mode:"long"` 与 `mode:"double"` 的规则**永远匹配不上** ——
 * 提示词里列着这两种模式，AI 会照着写，而它们**必然是死的**。
 *
 * 本模块补上缺失的那层信息：按时间把边沿归类。它是**纯逻辑**（不碰 GPIO、
 * 不碰 io_engine、只吃"时间戳 + 边沿"），所以在宿主机上可以逐条断言
 * "什么时序算长按、什么时序算双击"—— 这类判据在真机上只能靠手指感觉。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 时序判据（全部可用参数覆盖，便于真机调参）
 * ══════════════════════════════════════════════════════════════════════════
 *   按下 ──┐
 *          │<── 按住 >= long_ms ──> 抬起 ⇒ **LONG**
 *          │
 *          └── 按住 < long_ms ──> 抬起 ⇒ 等 double_ms：
 *                                        ├─ 期间又按下（短按）⇒ **DOUBLE**
 *                                        └─ 超时              ⇒ **SINGLE**
 *
 * 🔴 **关键取舍：所有手势都在"抬起（或超时）"时才产生，不在"按下"时产生。**
 *    因为"按一下"到底是单击还是双击，**只有等双击窗口过去才知道**。
 *    若在按下时就立刻报 SINGLE，双击就会被报成"两次单击" —— 那是比不报更糟的
 *    误报（用户双击一次，规则跑两遍）。
 *
 * ⚠️ `COMBO`（组合键）**本模块不做**。它需要"某键按下期间另一个键也按下"的
 *    并发判定，与单手顺序按键是两套状态机；在没有明确需求前不猜语义。
 *    规则引擎里 `combo` 会因此匹配不上 —— 但它是**明确记录在案**的缺口，
 *    而不是"看起来支持、实际是死的"。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APP_KEY_COUNT 4

typedef enum {
  APP_KEY_GESTURE_NONE = 0,   /* 尚未构成一个完整手势 */
  APP_KEY_GESTURE_SINGLE,
  APP_KEY_GESTURE_LONG,
  APP_KEY_GESTURE_DOUBLE
} app_key_gesture_t;

typedef struct {
  uint16_t long_ms;      /* 按住多久算长按（默认 600） */
  uint16_t double_ms;    /* 第二次按下的等待窗口（默认 350） */
  uint16_t bounce_ms;    /* 抖动忽略：短于此的"按下"不计（默认 25，给去抖留余量） */
} app_key_timing_t;

/** 每个键的状态机（调用方持有；本项目 4 个键）。 */
typedef struct {
  uint8_t  down;              /* 当前是否按住 */
  uint32_t down_ms;           /* 本次按下的时刻 */
  uint8_t  waiting_double;    /* 已发生一次短按，正在等第二次 */
  uint32_t first_up_ms;       /* 上一次抬起的时刻 */
} app_key_state_t;

/** 默认时序。 */
app_key_timing_t app_key_timing_default(void);

/** 初始化状态（全零即可，但显式函数便于将来加字段）。 */
void app_key_state_init(app_key_state_t* st, int count);

/**
 * @brief 喂一个**边沿**，返回本次是否构成手势。
 *
 * @param st      该键的状态
 * @param pressed 1=按下边沿，0=抬起边沿
 * @param now_ms  单调递增毫秒
 * @param tm      时序参数（可为 nullptr ⇒ 用默认）
 * @return 手势；`APP_KEY_GESTURE_NONE` 表示本次不产生手势
 *
 * ⚠️ 抬起边沿若产生 LONG/DOUBLE/SINGLE，**就在这一次返回** ——
 *    调用方不需要再轮询"有没有待发手势"（除了 `app_key_poll` 的超时路径）。
 */
app_key_gesture_t app_key_feed(app_key_state_t* st, int pressed, uint32_t now_ms,
                               const app_key_timing_t* tm);

/**
 * @brief 周期调用：处理**没有后续边沿**的超时。
 *
 * 两个用途：
 *   1. 短按后等双击窗口超时 ⇒ 产生 SINGLE（否则单击永远不报）
 *   2. 按住超过 long_ms 且**一直不抬** ⇒ 产生 LONG
 *      （用户长按不放也该有反应，而不是必须抬起才触发）
 *
 * @return 同上
 */
app_key_gesture_t app_key_poll(app_key_state_t* st, uint32_t now_ms,
                               const app_key_timing_t* tm);

/** 手势名（日志/测试用）。 */
const char* app_key_gesture_name(app_key_gesture_t g);

#ifdef __cplusplus
}
#endif

#endif /* APP_KEY_GESTURE_H */
