/**
 * @file daydream.h
 * @brief 后台白日梦反刍引擎（Daydream Engine）
 *
 * 当设备闲置达到阈值（默认 ≥30 分钟）、处于非静音时段、电量充裕（≥25% 或充电中）、
 * 且未超每日白日梦配额时，静默回顾近期情景记忆与传感器变化，生成：
 *   1. 一条猫视角白日梦日记 (`diary`)
 *   2. 提炼入 `core.json` 的关于“人”的长期事实 (`core_fact`)
 *   3. 等“人”回来时主动发起的话题 (`topic`)
 */

#ifndef CPET_DAYDREAM_H
#define CPET_DAYDREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "config_store.h"
#include "memory_store.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DAYDREAM_MIN_IDLE_MS   (30u * 60u * 1000u)
#define DAYDREAM_COOLDOWN_MS   (45u * 60u * 1000u)
#define DAYDREAM_MIN_BATT_PCT  25

typedef struct {
    uint32_t last_run_ms;
    uint16_t day_index;
    uint8_t  daily_count;
    bool     has_pending_topic;
    char     pending_topic[128];
    char     last_diary[160];
} daydream_state_t;

typedef struct {
    uint32_t now_ms;
    uint32_t idle_ms;
    uint16_t local_minute;  /**< 0..1439 */
    uint16_t day_index;     /**< 天序号，跨天重置 daily_count */
    int      battery_pct;   /**< 0..100 */
    bool     charging;
    bool     in_conversation;
} daydream_env_t;

void daydream_init(daydream_state_t* st);

/**
 * @brief 判断当前机械条件是否应该发起一次白日梦反刍。
 */
bool daydream_should_run(daydream_state_t* st, const cpet_config_t* cfg, const daydream_env_t* env);

/**
 * @brief 组装发送给 LLM 的白日梦反刍用户输入（近期对话 + 传感器摘要）。
 */
size_t daydream_build_user_prompt(const cpet_config_t* cfg, const memory_store_t* ms,
                                  const char* sensor_summary, char* out, size_t cap);

/**
 * @brief 解析白日梦 JSON 响应，写入 `memory_store` 并缓存 `pending_topic` 供“人”回来时主动搭话。
 */
bool daydream_apply_reply(daydream_state_t* st, memory_store_t* ms,
                          uint32_t now_ms, uint32_t timestamp_sec,
                          const char* raw_json);

/**
 * @brief 当感知到“人”回到设备前时，取出白日梦准备好的主动搭话台词（消费一次即清空）。
 */
bool daydream_pop_proactive_topic(daydream_state_t* st, char* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* CPET_DAYDREAM_H */
