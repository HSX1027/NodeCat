/**
 * @file app_lifecycle.cpp
 * @brief 应用运行期决策逻辑（纯函数实现）。
 */
#include "app_lifecycle.h"

const char* app_end_name(app_end_t e) {
  switch (e) {
    case APP_END_NONE:        return "none";
    case APP_END_DONE:        return "done";
    case APP_END_CRASHED:     return "crashed";
    case APP_END_QUOTA:       return "quota";
    case APP_END_ABORTED:     return "aborted";
    case APP_END_LOAD_FAILED: return "load_failed";
    default:                  return "?";
  }
}

int app_end_should_rollback(app_end_t e) {
  /* 只有真崩溃才回滚。配额到量、用户停止、装载失败都不该动版本环 ——
   * 尤其配额：那是一个行为正常的长驻程序跑到了它被允许的上限。 */
  return (e == APP_END_CRASHED) ? 1 : 0;
}

app_step_action_t app_decide_step(int sandbox_faulted, int sandbox_done,
                                  uint32_t elapsed_ms, uint32_t prev_elapsed_ms,
                                  uint16_t stall_ticks, uint32_t ticks,
                                  const app_limits_t* limits,
                                  uint16_t* stall_out) {
  app_limits_t def = {0, 0, 8};
  const app_limits_t* L = limits ? limits : &def;

  /* ① 真故障优先 —— 先记下推进状态，再返回故障，让调用方的 stall 计数保持连续。 */
  if (sandbox_faulted) {
    if (stall_out) {
      *stall_out = (elapsed_ms == prev_elapsed_ms) ? (uint16_t)(stall_ticks + 1) : 0;
    }
    return APP_STEP_CRASHED;
  }

  /* ② 程序自己结束 */
  if (sandbox_done) {
    if (stall_out) *stall_out = 0;
    return APP_STEP_FINISHED;
  }

  /* ③ 推进状态：模拟时间涨了就是"还在动"，零推进则累计 */
  uint16_t stall = 0;
  if (elapsed_ms == prev_elapsed_ms) {
    stall = (uint16_t)(stall_ticks + 1);
  }
  if (stall_out) *stall_out = stall;

  /* ④ 死循环：不主动让出。必须在配额之前判（见头文件说明）。 */
  if (L->stall_ticks_limit != 0 && stall >= L->stall_ticks_limit) {
    return APP_STEP_CRASHED;
  }

  /* ⑤ 配额：正常结束，不是崩溃。 */
  if (L->max_elapsed_ms != 0 && elapsed_ms >= L->max_elapsed_ms) return APP_STEP_QUOTA;
  if (L->max_ticks != 0 && ticks >= L->max_ticks) return APP_STEP_QUOTA;

  return APP_STEP_CONTINUE;
}
