/**
 * @file memory_store.h
 * @brief 三层记忆引擎（Tier 1 核心档案 core.json / Tier 2 情景日记 journal / Tier 3 近期 6 轮对话）
 *
 * 存储于 `/ailib/mind/`（16 MB `ai_lib` 分区），提供基于关键词重合度 + 时间衰减的
 * Top-3 记忆检索，并组装为注入对话请求的精简上下文块。
 */

#ifndef CPET_MEMORY_STORE_H
#define CPET_MEMORY_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MEM_MAX_CORE_FACTS    16
#define MEM_FACT_MAX_LEN      96
#define MEM_MAX_JOURNAL       32
#define MEM_JOURNAL_TEXT_MAX  128
#define MEM_RECENT_TURNS_MAX  6
#define MEM_TURN_TEXT_MAX     128

typedef struct {
    uint32_t timestamp_sec;
    char     text[MEM_JOURNAL_TEXT_MAX];
} mem_journal_entry_t;

typedef struct {
    bool is_user;
    char text[MEM_TURN_TEXT_MAX];
} mem_turn_t;

typedef struct {
    /* Tier 1: 关于“人”的核心长期事实 (/ailib/mind/core.json) */
    char     core_facts[MEM_MAX_CORE_FACTS][MEM_FACT_MAX_LEN];
    size_t   core_count;

    /* Tier 2: 情景日记环 (/ailib/mind/journal.json) */
    mem_journal_entry_t journal[MEM_MAX_JOURNAL];
    size_t              journal_count;
    size_t              journal_head;

    /* Tier 3: 近期工作记忆（最近 6 轮对话） */
    mem_turn_t recent[MEM_RECENT_TURNS_MAX];
    size_t     recent_count;
} memory_store_t;

void memory_store_init(memory_store_t* ms);

/**
 * @brief 添加一条关于“人”的核心事实（自动去重；满额时淘汰最早条目）。
 */
bool memory_store_add_core_fact(memory_store_t* ms, const char* fact);

/**
 * @brief 追加一条情景日记（带秒级时间戳，环形缓冲）。
 */
bool memory_store_add_journal(memory_store_t* ms, uint32_t timestamp_sec, const char* entry_text);

/**
 * @brief 追加一轮近期对话（滑动窗口保留最近 6 轮）。
 */
void memory_store_push_turn(memory_store_t* ms, bool is_user, const char* text);

/**
 * @brief 根据当前用户输入检索最相关的最多 `max_results` 条情景日记（UTF-8 字元重合度 + 近因加权）。
 * @return 命中的条数
 */
size_t memory_store_retrieve_journal(const memory_store_t* ms, const char* query,
                                     const char** out_entries, size_t max_results);

/**
 * @brief 组装注入到 LLM 对话请求中的记忆上下文块（核心事实 + Top-3 相关日记 + 最近对话摘要）。
 */
size_t memory_store_format_prompt_block(const memory_store_t* ms, const char* query,
                                        char* out, size_t cap);

/**
 * @brief 序列化与反序列化（供 `/ailib/mind/core.json` 持久化）。
 */
bool memory_store_to_json(const memory_store_t* ms, char* out, size_t cap);
bool memory_store_from_json(memory_store_t* ms, const char* json, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* CPET_MEMORY_STORE_H */
