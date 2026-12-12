#ifndef INITIATIVE_H
#define INITIATIVE_H

/**
 * @file initiative.h
 * @brief **把"想主动做点什么"变成一次具体的 AI 请求**（纯逻辑，可宿主断言）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 缺口：主动性跑起来了，但它**说不出话**
 * ══════════════════════════════════════════════════════════════════════════
 * v0.8.42 让 `proactive_engine` 第一次在设备上运行，v0.8.43 补上在场/对话状态。
 * 但提案的落地动作**只打了一行日志** —— `PRO_ACT_SELF_TALK` /
 * `PRO_ACT_DAYDREAM` / `PRO_ACT_REACH_OUT` 之后没有任何东西发生。
 *
 * 用户的要求是"AI 必须要有主动互动的意识"，而"有意识"最终要落到
 * **它真的说出一句话**。缺的那一环是：
 *
 *   提案（做什么 + 因为什么） → **构造请求** → AI 回应 → 落地（说/显示）
 *
 * 本模块补的是中间那一环的**前半段**：把提案变成一次**确定、可复现**的请求。
 * 它是纯逻辑（无网络、无分配、无时钟），所以可以在宿主机上逐条断言。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 三条设计取舍
 * ══════════════════════════════════════════════════════════════════════════
 * ① **三种动作都走 `chat`，不申请程序。**
 *    白日梦/自言自语/找用户聊都是**说话**，不是写程序。让它们走 DSL 会产生
 *    一堆只有一句话的小程序落盘，既占空间又让"我的程序列表"变成噪声。
 *    ⇒ `system_type` 恒为 `chat`，**这是有意的**，不是没想清楚。
 *
 * ② **请求里必须带上"为什么"**（动作 + 触发来源）。
 *    否则模型收到的只是"你随便说点什么" —— 它会给出泛泛的话。
 *    带上原因（静置太久 / 听见动静 / 心跳到点）它才可能说出**贴合情境**的话。
 *
 * ③ **不把内部状态当成指令塞进去，只作为语气参考**（心情/电量）。
 *    与"不返回内部状态给 AI"那条约束一致：这些值是**基座**告诉它的背景，
 *    不是它可以改的东西，也不能让它以为可以查询。
 */

#include <stdint.h>
#include <stddef.h>
#include "proactive_engine.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 构造请求时用到的、由调用方取好的状态。 */
typedef struct {
  const char* mood_name;    /**< 心情的人类可读名（可空） */
  const char* tone;         /**< 语气提示（可空） */
  int32_t     battery_pct;  /**< 0..100 */
  uint8_t     charging;     /**< 1 = 充电中 */
  uint32_t    local_minute; /**< 一天中的第几分钟（可空语义：仅当 < 1440 时用于时段描述） */
} initiative_ctx_t;

/** 构造出来的请求。 */
typedef struct {
  const char* system_type;  /**< 恒为 "chat"（见头文件取舍①）*/
  char        message[256]; /**< 给模型看的一句话（含"因为什么"）*/
  proactive_action_t action;
  proactive_trigger_t trigger;
} initiative_req_t;

/** 时段名（"清晨"/"上午"/…/"深夜"）。导出以便单独断言。 */
const char* initiative_period_name(uint32_t local_minute);

/**
 * @brief 把一次提案变成请求。
 *
 * @return 1 = 构造成功；0 = 参数非法（`req` 为空，或 `action == PRO_ACT_NONE`）
 *
 * ⚠️ `action == PRO_ACT_NONE` 是**拒绝**而不是"构造一条空请求"：
 *    没有提案时不该产生任何请求，让调用方在这里就发现是空转。
 */
int initiative_build(proactive_action_t action, proactive_trigger_t trigger,
                     const initiative_ctx_t* ctx, initiative_req_t* req);

#ifdef __cplusplus
}
#endif

#endif /* INITIATIVE_H */
