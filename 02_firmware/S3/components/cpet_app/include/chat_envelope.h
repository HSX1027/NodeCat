/**
 * @file chat_envelope.h
 * @brief 结构化对话 JSON 信封解析与猫人格头组装（v0.18.0 支持多短句连发、自定义称呼约定与主动休息）
 *
 * 契约 JSON:
 *   {
 *     "say":        "主回复文本(若用 msgs 连发，这里填第一句或合并摘要)",
 *     "msgs":       ["短句1", "短句2(可选，1~4条)"],
 *     "face":       "happy|sad|tired|angry|sleep|idle",
 *     "mem":        "值得记入长期记忆的关于对方的事实(无则空串)",
 *     "topic":      "下次主动聊的话题线索(无则空串)",
 *     "build":      "若明确要求写/造一个新技能则填需求摘要(否则空串)",
 *     "draw":       "若想画画送给对方则填画面描述提示词(否则空串)",
 *     "web_tool":   "首选在线工具标识(否则空串)",
 *     "rename":     "若在本轮明确给猫起了新名字则填新名字(否则空串)",
 *     "owner_call": "若在本轮明确约定了猫对用户的称呼则填新称呼(否则空串)",
 *     "rest_min":   0,
 *     "end":        false
 *   }
 *
 * 若模型未返回合法 JSON，则无缝回退到 `chat_expression_parse` 解析 `[face] 纯文本`。
 */

#ifndef CPET_CHAT_ENVELOPE_H
#define CPET_CHAT_ENVELOPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hardware_hal.h"
#include "config_store.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CHAT_ENVELOPE_MAX_MSGS 4
#define CHAT_ENVELOPE_MSG_LEN  128
#define CHAT_ENVELOPE_UI_LEN   768

typedef struct {
    bool    is_json;           /**< true = 从 JSON 信封解析；false = 纯文本回退 */
    bool    has_face;          /**< true = 显式指定了有效表情 */
    Face    face;              /**< 表情枚举（默认 FACE_IDLE） */
    char    say[192];          /**< 对用户说的主文本（与 msgs[0] 兼容） */
    uint8_t msg_count;         /**< v0.18.0：分条短句数量 1..4 */
    char    msgs[CHAT_ENVELOPE_MAX_MSGS][CHAT_ENVELOPE_MSG_LEN]; /**< v0.18.0：灵动多条短句连发 */
    char    mem[128];          /**< 新提炼的关于用户的记忆事实 */
    char    topic[128];        /**< 下次主动搭话的话题线索 */
    char    build[160];        /**< 触发沙箱自编程的需求描述 */
    char    draw[160];         /**< v0.16.0：触发云端 AI 画画的画面提示词 */
    char    web_tool[64];      /**< v0.16.0：触发的网上工具标识或首选绘图服务 ID */
    char    rename[32];        /**< 用户给猫起的新名字 */
    char    owner_call[24];    /**< v0.18.0：用户约定猫对自己的称呼 */
    uint8_t rest_min;          /**< v0.18.0：猫请求/应约安静休息的分钟数（0..30） */
    bool    end_conversation;  /**< true = 猫判断对话自然告一段落 */
    char    ui[CHAT_ENVELOPE_UI_LEN]; /**< v0.21.0：界面修改。JSON 对象原文（如 {"accent":"#FF8FB1"}）或命令 revert / revert:N / reset / preset:名字；空 = 不改 */
    char    tool_call[384];           /**< 可选：MCP 硬件控制工具 JSON（如 {"tool":"haptic_pattern","pattern":"heartbeat"}） */
    cpet_poke_fx_patch_t poke_fx;     /**< 阶段 2：点对点拍一拍自定义反馈局部更新（has_poke_fx=false 表示不改） */
} chat_envelope_t;

/**
 * @brief 解析模型返回的对话内容（优先 JSON 信封，失败时回退 `[face] 文本`）。
 */
bool chat_envelope_parse(const char* raw_reply, chat_envelope_t* out);

/**
 * @brief 将解析出的信封应用到系统配置（如 `rename` / `owner_call` 非空时更新配置）。
 * @return true 若触发了配置更新
 */
bool chat_envelope_apply_config(const chat_envelope_t* env, cpet_config_t* cfg);

/**
 * @brief 生成注入到对话请求中的动态猫身份提示行（含当前猫自称与对用户的称呼）。
 */
size_t chat_envelope_build_persona_prefix(const cpet_config_t* cfg, char* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* CPET_CHAT_ENVELOPE_H */
