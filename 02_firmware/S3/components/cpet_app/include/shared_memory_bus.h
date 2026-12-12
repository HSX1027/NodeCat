#ifndef CPET_SHARED_MEMORY_BUS_H
#define CPET_SHARED_MEMORY_BUS_H

/**
 * @file shared_memory_bus.h
 * @brief 全 AI 统一共享记忆总线（陪伴对话 <-> VibeCoding IDE 双向上下文同步）
 *
 * 职责：
 *   1. 为陪伴对话 AI 注入桌面已安装的自造 AI 应用清单（[INSTALLED_AI_APPS]），
 *      复用 memory_store_format_prompt_block() 输出核心记忆与情景回忆；
 *   2. 为 VibeCoding IDE 注入陪伴对话积累的用户习惯/偏好（[SHARED_USER_HABITS]）
 *      及当前正在创建/二次编辑的目标应用上下文（[EDITING_TARGET]）；
 *   3. 将 VibeCoding 的应用创建/编辑/回滚/删除事件自动写入 memory_store_t 日记，
 *      使陪伴对话下一轮立即可感知桌面应用变更。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "memory_store.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SHARED_MEM_APP_ID_MAX   32
#define SHARED_MEM_APP_NAME_MAX 48
#define SHARED_MEM_SUMMARY_MAX  96

/** 桌面上已安装 AI 应用的轻量摘要描述 */
typedef struct {
    char     app_id[SHARED_MEM_APP_ID_MAX];
    char     name[SHARED_MEM_APP_NAME_MAX];
    uint32_t version;
    char     summary[SHARED_MEM_SUMMARY_MAX];
} shared_mem_app_summary_t;

/** 应用生命周期事件类型 */
typedef enum {
    APP_EVT_CREATED     = 0,
    APP_EVT_EDITED      = 1,
    APP_EVT_ROLLED_BACK = 2,
    APP_EVT_DELETED     = 3
} shared_mem_app_event_t;

/**
 * @brief 构建陪伴对话 AI 的共享记忆上下文（核心记忆 + 情景日记 + 近期对话 + 已安装 AI 应用清单）。
 *
 * @param mem       三层记忆引擎实例（可为 NULL，此时仅输出应用清单）
 * @param apps      已安装应用摘要数组（可为 NULL）
 * @param app_count 应用数量
 * @param out       输出缓冲区
 * @param out_cap   输出缓冲区字节容量
 * @return 实际写入字节数（不含末尾 NUL）
 */
size_t shared_mem_build_companion_prompt(const memory_store_t* mem,
                                         const shared_mem_app_summary_t* apps,
                                         size_t app_count,
                                         char* out,
                                         size_t out_cap);

/**
 * @brief 构建 VibeCoding IDE 的共享上下文（用户习惯偏好 + 当前编辑目标应用）。
 *
 * @param mem             三层记忆引擎实例（可为 NULL）
 * @param target_app_id   目标应用 ID（新建时可为 NULL 或空串）
 * @param target_app_name 目标应用名称（可为 NULL 或空串）
 * @param current_version 当前版本号（新建为 0，二次编辑 >= 1）
 * @param out             输出缓冲区
 * @param out_cap         输出缓冲区字节容量
 * @return 实际写入字节数（不含末尾 NUL）
 */
size_t shared_mem_build_vibecoding_prompt(const memory_store_t* mem,
                                          const char* target_app_id,
                                          const char* target_app_name,
                                          uint32_t current_version,
                                          char* out,
                                          size_t out_cap);

/**
 * @brief 记录应用变更事件到记忆引擎日记（journal），确保陪伴对话立即可见。
 *
 * @param mem      三层记忆引擎实例（非空）
 * @param evt      事件类型（CREATED / EDITED / ROLLED_BACK / DELETED）
 * @param app_id   应用 ID
 * @param app_name 应用名称（可为空，为空时回退使用 app_id）
 * @param version  相关版本号
 * @param detail   可选补充说明（如功能摘要或回滚原因，可为 NULL）
 * @return true 写入成功；false 参数非法或摘要为空
 */
bool shared_mem_record_app_event(memory_store_t* mem,
                                 shared_mem_app_event_t evt,
                                 const char* app_id,
                                 const char* app_name,
                                 uint32_t version,
                                 const char* detail);

#ifdef __cplusplus
}
#endif

#endif /* CPET_SHARED_MEMORY_BUS_H */
