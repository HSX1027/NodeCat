#ifndef APP_INVOKE_H
#define APP_INVOKE_H

/**
 * @file app_invoke.h
 * @brief **T3（AI 自编程产物）调用 T2（内建应用）的受控通道**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要它，以及四条约束的来历
 * ══════════════════════════════════════════════════════════════════════════
 * 现状：沙盒只能看到 T1 的动词，于是"AI 写的小游戏在中场放一首歌"做不到。
 * 这不是技术限制，是**权限设计**。用户定的方案是：
 *
 *   > **可以，但需显式授权 + 白名单**；粒度是**动作**而不是应用；
 *   > **不返回内部状态**；**不得直接改 T2 的状态**。
 *
 * 这四条各自防住一类具体事故，所以逐条落到实现里：
 *
 * | 约束 | 防住什么 |
 * |---|---|
 * | **白名单**（`(app, action)` 精确匹配） | AI 调用没打算开放的东西 |
 * | **粒度是动作**（登记 `("music","play")`，**不**登记 `("music","*")`） | "把整个 UI 暴露给 AI" |
 * | **不返回内部状态**（只有 成功/失败+原因，**没有 getter**） | AI 去读并"猜"用户正在用的播放器状态 |
 * | **只能请求、不能篡改**（本模块只产出一次调用意图） | AI 把用户正在用的播放器改掉 |
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 它与 capability_gate 的分工
 * ══════════════════════════════════════════════════════════════════════════
 *   `capability_gate` —— 能力**能不能做**（硬件资源现在可用吗）
 *   `app_invoke`     —— 这次调用**被允许吗**，以及**它需要哪个能力**
 *
 * 本模块**不直接碰仲裁器**：它只把"这次调用需要哪个 capability"算出来，
 * 由调用方拿去过 `capability_gate`。这样两个模块不互相依赖，
 * 也就能各自独立地在宿主机上断言。
 *
 * ⚠️ 本模块**不执行**任何应用动作 —— 它是一个**判定**模块。
 *    执行归 `hal_bridge`（真机行为，需板子验证）。
 */

#include <stdint.h>
#include "capability_gate.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 调用的拒绝/受理原因。**枚举而不是自由文本** ——
 * 便于断言与统计，也避免下游把内部细节写进给用户看的消息里。 */
typedef enum {
  APP_INVOKE_OK = 0,
  APP_INVOKE_DENIED_NOT_WHITELISTED,  /**< 这个 (app, action) 不在白名单里 */
  APP_INVOKE_DENIED_NO_SUCH_APP,      /**< 没有这个内建应用 */
  APP_INVOKE_DENIED_BAD_ARG,          /**< 参数为空/非法 */
  APP_INVOKE_DENIED_NOT_FOR_AI        /**< 该动作存在，但**明确不给 AI 用** */
} app_invoke_code_t;

typedef struct {
  int ok;                     /**< 1 = 受理（调用方接着去过资源准入） */
  app_invoke_code_t code;     /**< 具体原因 */
  capability_t need;          /**< 这次调用需要哪个能力（`CAP_NONE` = 不需要资源） */
  const char* reason;         /**< 给用户/日志的一句话 */
} app_invoke_verdict_t;

/** 已登记的内建应用数量与名字（供 UI/日志枚举，**不含任何状态**）。 */
int app_invoke_app_count(void);
const char* app_invoke_app_name(int index);

/** 某个应用导出的动作数量与名字（同样**不含状态**）。 */
int app_invoke_action_count(const char* app);
const char* app_invoke_action_name(const char* app, int index);

/**
 * @brief 判定一次 `(app, action)` 调用是否被允许。
 *
 * @param app     目标内建应用名（如 "music"）
 * @param action  动作名（如 "play"）
 * @param out     结论
 * @return 1 = 受理；0 = 拒绝（`out->code` / `out->reason` 说明原因）
 *
 * ⚠️ **本函数不改任何状态、不碰硬件**。它只回答"允许吗、需要什么能力"。
 */
int app_invoke_check(const char* app, const char* action, app_invoke_verdict_t* out);

/**
 * @brief 受理并过资源准入：内部串起 `app_invoke_check` → `capability_acquire`。
 *
 * @return 1 = 可以执行（且资源已归 `OWNER_AI_PROGRAM`）；0 = 拒绝
 */
int app_invoke_admit(resource_arbiter_t* arb, const char* app, const char* action,
                     app_invoke_verdict_t* out);

/** 执行完毕后释放资源（不需要资源的调用返回 0，属正常）。 */
int app_invoke_release(resource_arbiter_t* arb, const char* app, const char* action);

#ifdef __cplusplus
}
#endif

#endif /* APP_INVOKE_H */
