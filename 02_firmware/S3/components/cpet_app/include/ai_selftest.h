#ifndef AI_SELFTEST_H
#define AI_SELFTEST_H

/**
 * @file ai_selftest.h
 * @brief **AI 自编程链路的设备自检**（纯逻辑，可宿主机逐条断言）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要它
 * ══════════════════════════════════════════════════════════════════════════
 * 到 v0.8.13 为止，这条链路的每一环都有宿主测试（入口校验 63 项、沙盒 67 项、
 * 契约 87 项、生命周期 30+42 项…），但**没有任何一条在真机上跑过一次**。
 * 而宿主测试**证明不了**这几件事：
 *   · 真机上 JSON 文档的**堆够不够**（ArduinoJson 的分配策略与宿主不同）
 *   · 真机编译器产出的字节码**能不能跑完**（栈深/预算/字符串表）
 *   · PSRAM/LittleFS 是否就绪
 * 更关键的是：**一个失效的校验器会让整套测试静默通过** ——
 * 如果 `validate()` 对坏输入也返回成功，那么"AI 产物都会被校验"这句话就是假的，
 * 而现有测试未必覆盖那个具体形状。
 *
 * 所以本模块做两件现有测试做不到的事：
 *   ① **正向**：一段已知 DSL 必须编译、必须跑出**预期结果**；
 *   ② **反向**：已知**坏**输入必须被**拒绝**。
 *      ②比①重要 —— ①只证明"能跑"，②才证明"能挡"。
 *
 * 依赖注入（不include sandbox/io_engine 任何头），于是：
 *   · 设备侧用真实实现跑；
 *   · 宿主侧用真实实现跑（同一份代码，两处同一套断言）。
 *
 * ⚠️ 本模块**没有副作用**：不写 flash、不改规则集、不装程序。
 *    存储相关的往返（install→load→remove）由调用方按需另做。
 */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AI_SELFTEST_CASE_NAME 48
#define AI_SELFTEST_MAX_CASES 12

/** 每次调用 `compile` 时给它的错误缓冲容量。**含结尾 0**。 */
#define AI_SELFTEST_ERR_MAX 96

/**
 * 拼"编译失败: <err>"时用的局部缓冲。
 *
 * 🔴 为什么要按两端上限**算**出来，而不是随手写 80：
 *    `err` 最坏 `AI_SELFTEST_ERR_MAX - 1` 字节，前缀"编译失败: "是 15 字节
 *    （UTF-8 下每个汉字 3 字节），加结尾 0 —— 写小了就会**静默截断**，
 *    而截掉的正是编译器错误的尾部，也就是真正的原因。
 *    实测：原来的 `char d[80]` 让 `-Wformat-truncation` 在真实 IDF 构建里
 *    把整个固件**编译不过**（`-Werror=all`）。
 */
#define AI_SELFTEST_COMPILE_MSG_MAX (15 + AI_SELFTEST_ERR_MAX)

typedef enum {
  AI_SELFTEST_PASS = 0,
  AI_SELFTEST_FAIL,
  AI_SELFTEST_SKIP      /* 该步依赖未注入（例如没有编译器钩子） */
} ai_selftest_status_t;

typedef struct {
  char                name[AI_SELFTEST_CASE_NAME];
  ai_selftest_status_t status;
  char                detail[80];      /* 失败原因 / 实测值；放不下时以 " ..." 结尾 */
} ai_selftest_case_t;

/** 一次自检的完整结果。 */
typedef struct {
  ai_selftest_case_t cases[AI_SELFTEST_MAX_CASES];
  int  count;
  int  passed;
  int  failed;
  int  skipped;
} ai_selftest_report_t;

/* ── 依赖注入：调用方提供真实实现 ────────────────────────────────────────── */

/** 编译一段 DSL JSON。@return 1 成功 / 0 失败。err 可为空。 */
typedef int (*ai_selftest_compile_fn)(const char* json, void* prog_out, char* err, size_t err_cap);

/** 跑一段已编译的程序。@return 1 表示**运行成功**（无 fault）。
 *  @param result_out 接收程序的输出值（`out` 的值）。 */
typedef int (*ai_selftest_run_fn)(const void* prog, int32_t* result_out);

/** 入口校验（build_payload::validate 的等价薄封装）。
 *  @return 1 表示**接受**该输入。 */
typedef int (*ai_selftest_validate_fn)(const char* payload);

typedef struct {
  ai_selftest_compile_fn  compile;
  ai_selftest_run_fn      run;
  ai_selftest_validate_fn validate;      /* 可为空 ⇒ 相关用例记 SKIP */
  void*                   prog_buf;      /* 调用方提供的 Program 缓冲 */
  size_t                  prog_buf_size;
} ai_selftest_deps_t;

/**
 * @brief 跑一遍自检。
 * @return 1 = 全部通过（无 FAIL；SKIP 不算失败）；0 = 有 FAIL
 */
int ai_selftest_run(const ai_selftest_deps_t* deps, ai_selftest_report_t* out);

/** 把报告渲染成可读文本（一行一项）。@return 写入的字节数 */
int ai_selftest_render(const ai_selftest_report_t* rep, char* buf, size_t cap);

const char* ai_selftest_status_name(ai_selftest_status_t s);

#ifdef __cplusplus
}
#endif

#endif /* AI_SELFTEST_H */
