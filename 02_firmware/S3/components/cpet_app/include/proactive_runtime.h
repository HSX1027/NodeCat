#ifndef PROACTIVE_RUNTIME_H
#define PROACTIVE_RUNTIME_H

/**
 * @file proactive_runtime.h
 * @brief **把 `proactive_engine` 真正跑起来**：周期采集输入 → 评估 → 派发提案。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要它（这是本项目第 14 次同类缺陷）
 * ══════════════════════════════════════════════════════════════════════════
 * `proactive_engine` 到 v0.8.41 为止：**实现完整、67 项宿主用例全绿**，
 * 而**设备侧零消费者** —— 全工程只有它自己的头文件与实现引用它。
 *
 * 也就是说：**"宠物会主动互动"这件事从来没有运行过。**
 * 用户要求的是"AI 必须要有主动互动的意识，而不是只回答问题响应需求"，
 * 而这恰恰是最容易"看起来做完了"的部分 —— 引擎、触发器、仲裁闸门、
 * 用例都在，缺的只是**那个每个周期调用它的地方**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 职责边界（刻意划清）
 * ══════════════════════════════════════════════════════════════════════════
 * 本模块**只做三件事**：
 *   ① 把零散的输入（电平/基线、传感器变化、电量、充电、在场、静置、时刻）
 *      收成 `proactive_input_t`；
 *   ② 调用 `proactive_evaluate()`；
 *   ③ 把结论**派发**给调用方注入的回调。
 *
 * 它**不做**：
 *   · 不认识 I2S / 传感器 / 电池 —— 那些由调用方取好传进来；
 *   · 不产生副作用（说话/显示/发图都由回调实现）——
 *     所以它**完全可以在宿主机上断言**；
 *   · 不自己维护时钟 —— 与 `proactive_engine` 同一条理由：
 *     "没有自己的时钟"才能在用例里逐条控制时间。
 *
 * ⚠️ **"在场"从哪来**：`user_present` 由调用方维护（触摸/按键/声音/最近互动），
 *    本模块只在**提案成功之后**把它记成"刚互动过"（这样紧接着不会又提案）。
 */

#include <stdint.h>
#include "proactive_engine.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 提出一个主动行为时的回调。**由调用方实现真正的副作用。**
 *
 * @param action   要做什么（`PRO_ACT_DAYDREAM` / `PRO_ACT_SELF_TALK` / `PRO_ACT_REACH_OUT`）
 * @param trigger  为什么（音频/心跳/静置/传感器/…）
 * @param user     调用方上下文
 * @return 1 = 已受理；0 = 这次做不了（例如没有显示通路）
 *
 * ⚠️ 返回 0 **不会**回滚引擎状态：引擎已经记账（`last_fire_ms`/`fired_today`）。
 *    理由：否则"做不了"会变成"每个周期都重试同一件事"，把配额烧光在
 *    一件永远做不成的事上。**失败也要占用一次机会**，这才诚实。
 */
typedef int (*proactive_sink_fn)(proactive_action_t action, proactive_trigger_t trigger,
                                 void* user);

/** 每次 tick 要喂进来的输入。调用方负责取好这些值。 */
typedef struct {
  uint32_t now_ms;            /**< 单调毫秒 */
  uint32_t local_minute;      /**< 一天中的第几分钟 0..1439（静音时段/整点判断用）*/
  uint32_t idle_ms;           /**< 距上次用户互动多久 */
  int32_t  sensor_delta;      /**< 本周期传感器变化绝对值（任一维度取最大）*/
  int32_t  audio_level;       /**< 当前音频能量（与基线同量纲）*/
  int32_t  audio_baseline;    /**< 环境音频基线 */
  uint8_t  baseline_ready;    /**< 1 = 基线可信（暖机完成）。**不可信时音频触发应被压掉** */
  int32_t  battery_pct;       /**< 0..100 */
  uint8_t  charging;          /**< 1 = 充电中 */
  uint8_t  user_present;      /**< 1 = 感知到用户在场 */
  uint8_t  in_conversation;   /**< 1 = 正在对话（此时**绝不**插话）*/
} proactive_runtime_input_t;

/** 控制器状态。调用方持有（设备侧做成 static，避免占栈）。 */
typedef struct {
  proactive_state_t  eng;        /**< 引擎状态 */
  proactive_config_t cfg;        /**< 参数（可调后 `proactive_runtime_configure`）*/
  proactive_sink_fn  sink;       /**< 提案回调（可空 = 只评估不派发）*/
  void*              sink_user;

  uint32_t ticks;                /**< 累计 tick 次数（观测）*/
  uint32_t proposals;            /**< 累计真正提出的次数（观测）*/
  uint32_t declined;             /**< 回调拒收的次数（观测）*/
  uint32_t gated_baseline;       /**< 因基线未可信而被压掉的次数（观测）*/
} proactive_runtime_t;

/** 初始化（用默认参数）。 */
void proactive_runtime_init(proactive_runtime_t* rt, uint32_t now_ms);

/** 改参数（真机调参用）。会**保留**引擎的记账状态。 */
void proactive_runtime_configure(proactive_runtime_t* rt, const proactive_config_t* cfg);

/** 装上提案回调。 */
void proactive_runtime_set_sink(proactive_runtime_t* rt, proactive_sink_fn fn, void* user);

/**
 * @brief 跑一次。**每个主循环周期调用一次。**
 *
 * @return 1 = 这次提出了一个主动行为（且回调已执行）；0 = 没有（原因在 `out->reason`）
 *
 * 本函数在 `proactive_evaluate` 之外**额外加一道闸门**：
 *
 * 🔴 **基线未可信时压掉音频触发**。
 *    理由不是洁癖：暖机期基线还在爬，`level - baseline` 会**虚假地很大**，
 *    于是刚开机就会"听见动静"并主动说话 —— 而那正是用户最容易被吓到的时刻。
 *    `audio_level_baseline_ready()` 存在的意义就是这个，不接上等于白做。
 *
 *    ⚠️ 但**只压音频这一条**：心跳/静置/传感器与基线无关，
 *       一并压掉会让"开机后一段时间完全没有主动性"（那是另一个 bug）。
 */
int proactive_runtime_tick(proactive_runtime_t* rt,
                           const proactive_runtime_input_t* in,
                           proactive_decision_t* out);

/** 用户刚理过它 —— 把下一次主动行为顺延（转发给引擎）。 */
void proactive_runtime_note_interaction(proactive_runtime_t* rt, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* PROACTIVE_RUNTIME_H */
