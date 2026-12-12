#ifndef PRESENCE_H
#define PRESENCE_H

/**
 * @file presence.h
 * @brief **在场与对话状态**：把"用户在旁边吗""它正在跟人说话吗"变成**可断言的状态机**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要它（v0.8.42 留下的两个常量）
 * ══════════════════════════════════════════════════════════════════════════
 * v0.8.42 让 `proactive_engine` 第一次在设备上跑起来，但接线时
 * `user_present` 与 `in_conversation` 只能是**常量**（当时写的是 `1` 与 `0`）。
 *
 * 这两个常量各自意味着一条**安全约束失效**：
 *
 * | 常量 | 失效的约束 | 用户会看到 |
 * |---|---|---|
 * | `user_present = 1` | "不在场时只允许白日梦（不打扰）" | 家里没人时它对着空气说话 |
 * | `in_conversation = 0` | **"正在对话时绝不插话"** | 你正跟它说话，它突然自己发起一个新话题 |
 *
 * 第二条尤其糟：引擎里 `in_conversation` 是**最硬的否决**（闸门 0），
 * 而常量 0 等于把那道闸门**拆掉了**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 设计：**事件进、状态出**，没有自己的时钟
 * ══════════════════════════════════════════════════════════════════════════
 * 与 `proactive_engine` 同一条原则：本模块不读时钟、不碰硬件，
 * 只接受"发生了什么"（触摸/按键/说话/它回答了）与"现在几点"，
 * 输出两个布尔量。**因此它完全可以在宿主机上逐条断言。**
 *
 * ⚠️ 三条容易写错的地方，都在实现里注明了：
 *   ① 触摸**按住期间**必须算在场（`note_touch(true)`..`false`），
 *      否则"按住不放"会在 hold 到期后变成"不在场"；
 *   ② **时间倒退**（重启/时钟源变化）不能靠 `now - last` 判断，会下溢成巨大值；
 *   ③ 对话的**退出**必须由"最后一次活动"决定，而不是"进入时刻"——
 *      否则一次长对话会在进入后固定时间到点就"自动闭嘴"。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  /* ── 在场 ── */
  uint32_t last_interaction_ms;   /**< 最后一次"感知到用户"的时刻（也是 idle 的基准）*/
  uint32_t present_hold_ms;       /**< 一次互动之后算"在场"多久 */
  uint32_t touch_down_ms;         /**< 触摸按下的时刻；0 = 没按住 */
  uint8_t  touch_down;            /**< 1 = 此刻正被按住 */
  uint8_t  present;               /**< 输出：用户在场 */

  /* ── 对话 ── */
  uint32_t last_activity_ms;      /**< 对话内最后一次活动（用户说 或 它回答）*/
  uint32_t conv_grace_ms;         /**< 多久没活动就算对话结束 */
  uint8_t  in_conversation;       /**< 输出：正在对话中 */

  uint32_t interactions;          /**< 累计互动次数（观测）*/
  uint32_t conv_enters;           /**< 累计进入对话次数（观测）*/
  uint32_t conv_exits;            /**< 累计退出对话次数（观测）*/
} presence_t;

/** 默认参数：在场保持 30s、触摸按下至少算 1s、对话静默 12s 后结束。 */
void presence_init(presence_t* p, uint32_t now_ms);

/** 覆盖默认参数（真机调参）。 */
void presence_configure(presence_t* p, uint32_t present_hold_ms,
                        uint32_t touch_hold_ms, uint32_t conv_grace_ms);

/** 一般互动：按键、说话、任何"用户理了它一下"。 */
void presence_note_interaction(presence_t* p, uint32_t now_ms);

/**
 * @brief 触摸按下/抬起。
 *
 * ⚠️ `down = 1` 时会在**按住期间**持续记为在场（由 `presence_tick` 兑现），
 *    所以调用方不必自己反复 note —— 但**必须**在抬起时传 `down = 0`。
 */
void presence_note_touch(presence_t* p, uint32_t now_ms, int down);

/** 用户发起了对话（例如提交了一句话）。进入对话并刷新活动时刻。 */
void presence_note_user_spoke(presence_t* p, uint32_t now_ms);

/** 它回了一句。**刷新活动时刻**（这是"长对话不会中途自动闭嘴"的关键）。 */
void presence_note_assistant_replied(presence_t* p, uint32_t now_ms);

/** 明确结束对话（例如用户按了结束/切走）。 */
void presence_note_conversation_end(presence_t* p);

/**
 * @brief 推进状态。**每个主循环周期调一次。**
 *
 * @return bit0 = `present`，bit1 = `in_conversation`（便于一次比较）
 */
int presence_tick(presence_t* p, uint32_t now_ms);

/** 距上次互动的毫秒数（给 `proactive_input_t.idle_ms` 用）。 */
uint32_t presence_idle_ms(const presence_t* p, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* PRESENCE_H */
