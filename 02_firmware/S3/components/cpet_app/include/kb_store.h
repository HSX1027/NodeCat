/**
 * @file kb_store.h
 * @brief 本地沙箱自编程知识库与 BM25 检索引擎（驻留 16 MB `/ailib/kb/`）
 *
 * 包含：
 *   1. Golden DSL 范例库（番茄钟、计步器、温湿度监测、陀螺仪飞鼠、久坐喝水提醒等，所有范例均可通过真编译器校验）
 *   2. 可复用宏模块 (`use` 模块库) 与高频易错避坑法则 (`pitfalls`)
 *   3. BM25 词频-逆文档频率相关性检索 (`kb_store_retrieve_bm25`)
 *   4. 自愈错题本 (`postmortems`)：每当多轮自愈成功修复一次编译/运行错误，将其沉淀入库
 */

#ifndef CPET_KB_STORE_H
#define CPET_KB_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KB_MAX_EXAMPLES     8
#define KB_MAX_POSTMORTEMS  16

typedef struct {
    const char* id;
    const char* title;
    const char* keywords;
    const char* dsl_json;
} kb_example_t;

typedef struct {
    char error_sig[64];
    char fix_hint[128];
} kb_postmortem_t;

typedef struct {
    kb_postmortem_t postmortems[KB_MAX_POSTMORTEMS];
    size_t          postmortem_count;
} kb_store_t;

void kb_store_init(kb_store_t* kb);

/**
 * @brief 获取内建 Golden DSL 范例总数与指定下标范例。
 */
size_t              kb_store_builtin_count(void);
const kb_example_t* kb_store_builtin_get(size_t idx);

/**
 * @brief 基于 BM25 对用户需求 `query` 检索最匹配的最多 `max_out` 条 Golden 范例。
 * @return 命中的范例数
 */
size_t kb_store_retrieve_bm25(const char* query,
                              const kb_example_t** out_examples,
                              size_t max_out);

/**
 * @brief 记录一条自愈成功的编译/运行错题经验（去重，环形淘汰）。
 */
bool kb_store_record_postmortem(kb_store_t* kb, const char* error_sig, const char* fix_hint);

/**
 * @brief 组装注入到 AI 自编程请求中的本地知识库增强上下文（Top-2 范例 + 避坑法则 + 相关错题）。
 */
size_t kb_store_format_prompt_context(const kb_store_t* kb, const char* query,
                                      char* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* CPET_KB_STORE_H */
