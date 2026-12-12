#ifndef APP_LIFECYCLE_H
#define APP_LIFECYCLE_H

/**
 * @file app_lifecycle.h
 * @brief 应用运行期的**决策逻辑**（纯函数，零 I/O，可宿主机穷举测试）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么把这些判据抽出来
 * ══════════════════════════════════════════════════════════════════════════
 * 它们原本长在 `ProgramStore::tick()` 里，而那个文件依赖 ESP-IDF 的
 * LittleFS + esp_timer ⇒ **在宿主机上编译不了** ⇒ 于是本工程最容易被搞错的
 * 几条判据（死循环识别、配额、结束原因分类）**一条都没有测试**。
 *
 * 抽成纯函数之后，`test_app_lifecycle.cpp` 可以逐条断言：
 *   · "每次都让出的长驻程序"必须被判为**继续**（不能被当成死循环）
 *   · "跑满整片但模拟时间没动"必须被判为**死循环**
 *   · 配额到量必须判为**配额停止**，而**不是**崩溃
 *
 * 最后一条是这里最关键的不变量：把"跑超时"当崩溃，会让一个行为完全正常的
 * 长驻程序被反复回滚 + 拉黑 —— 正是 MIG(ML-0265) 修掉的那类错误。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 一次切片之后，调度方该做什么。 */
typedef enum {
  APP_STEP_CONTINUE = 0,   /* 让出，下个 tick 继续 */
  APP_STEP_FINISHED,       /* 程序自己走到 out/halt */
  APP_STEP_CRASHED,        /* 沙盒报故障（调用方会回滚 + 记 crashed） */
  APP_STEP_QUOTA           /* 超出配额：**正常结束**，不是崩溃 */
} app_step_action_t;

/** 运行配额。0 表示该维度不限制。 */
typedef struct {
  uint32_t max_elapsed_ms;   /* 模拟时间上限（程序自己声明的等待累计） */
  uint32_t max_ticks;        /* 调度片数上限 */
  uint16_t stall_ticks_limit;/* 连续多少片"模拟时间零推进"判为死循环 */
} app_limits_t;

/** 决定本次切片之后该怎么办。
 *
 * @param sandbox_faulted  沙盒本次是否报故障
 * @param sandbox_done     沙盒本次是否正常结束
 * @param elapsed_ms       累计模拟时间（WAIT 之和）
 * @param prev_elapsed_ms  上一片的累计模拟时间（用于判断"有没有推进"）
 * @param stall_ticks      连续零推进的片数（**不含本次**；由本函数返回更新值）
 * @param ticks            已推进片数（含本次）
 * @param limits           配额
 * @param stall_out        输出：更新后的连续零推进片数
 * @return 调度方该做什么
 *
 * 判据顺序是有意的，且每一步都有理由：
 *   1. **沙盒故障优先**：它是最确定的信息，配额判断不该覆盖真正的错误。
 *   2. **正常结束次之**：`out`/`halt` 到了就是到了。
 *   3. **死循环**：不主动让出（模拟时间零推进）连续超过阈值。
 *      必须在配额**之前**判 —— 否则一个紧循环会先被判成"配额到量 = 正常结束"，
 *      于是死循环被记成正常收尾，用户看不出程序有问题。
 *   4. **配额最后**：它只在"程序还在正常推进"时才有意义。
 */
app_step_action_t app_decide_step(int sandbox_faulted, int sandbox_done,
                                  uint32_t elapsed_ms, uint32_t prev_elapsed_ms,
                                  uint16_t stall_ticks, uint32_t ticks,
                                  const app_limits_t* limits,
                                  uint16_t* stall_out);

/** 应用结束时的分类（与固件的 ProgramStore::StopReason 对齐，但本层不认识它）。 */
typedef enum {
  APP_END_NONE = 0,
  APP_END_DONE,
  APP_END_CRASHED,
  APP_END_QUOTA,
  APP_END_ABORTED,
  APP_END_LOAD_FAILED
} app_end_t;

const char* app_end_name(app_end_t e);

/** 这次结束是否应当触发**回滚 + 记 crashed**。
 *
 * 单独成函数是因为这是整个生命周期里后果最重的一条判据：
 * 判错一次，用户的一个正常程序就被拉黑。只有 `APP_END_CRASHED` 该回滚。 */
int app_end_should_rollback(app_end_t e);

#ifdef __cplusplus
}
#endif

#endif /* APP_LIFECYCLE_H */
