/**
 * @file mcp_tool_policy.h
 * @brief MCP 工具权限分级与编译期/运行期统一鉴权（吸收 xiaozhi-esp32 AddTool / AddUserOnlyTool 机制）
 *
 * 三级权限模型：
 *   1. TOOL_TIER_AI_AUTO      —— AI 可自主调用（只读传感器/时间/天气/状态、画布、安全表情与文本反馈等）
 *   2. TOOL_TIER_USER_CONFIRM —— 需用户显式确认令牌才可放行（卸载技能、高功耗长震动、敏感外发、带凭据接口、切换OTA等）
 *   3. TOOL_TIER_USER_ONLY    —— 仅限用户本地交互触发，AI 不可自触发（删全部技能、改Wi-Fi/蓝牙配对、改PIN/隐私、USB MSC、重启等）
 *
 * 安全原则：
 *   - 静态白名单查表（Fail-Closed）：未知工具默认拒绝（MCP_DENY_UNKNOWN_TOOL），绝不静默放行；
 *   - 令牌精确绑定：确认令牌必须绑定精确工具名（拒绝空串或 `*` 通配），校验 user_confirmed 与过期时间；
 *   - 双端锁死：编译期（hw_linter_check_dsl / build_pipeline）与运行期（app_invoke / SandboxVM / MCP 分发器）共用本模块。
 */

#ifndef CPET_MCP_TOOL_POLICY_H
#define CPET_MCP_TOOL_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 单次 AI 自动触发震动的物理时长安全上限（ms，超出需用户确认或受限于高危策略） */
#define MCP_VIBRATE_AI_AUTO_MAX_MS 2000

/** AI 权限模式（与 config_store_t::ai_perm_mode 对齐） */
#define MCP_AI_PERM_MINIMAL  0u /**< 极简：仅允许只读感知/时间/位置/电量/记忆查询 */
#define MCP_AI_PERM_STANDARD 1u /**< 标准：AI_AUTO 放行，USER_CONFIRM 需确认，USER_ONLY 禁止 */
#define MCP_AI_PERM_CREATIVE 2u /**< 创造：AI_AUTO + USER_CONFIRM 全部对 AI 开放，USER_ONLY 依然禁止 */

typedef enum {
    TOOL_TIER_AI_AUTO      = 0,
    TOOL_TIER_USER_CONFIRM = 1,
    TOOL_TIER_USER_ONLY    = 2
} mcp_tool_tier_t;

typedef enum {
    MCP_CALLER_AI         = 0, /**< AI 生成产物 / 对话信封 / 沙箱 VM 自主调用 */
    MCP_CALLER_USER_LOCAL = 1  /**< 用户本地物理按键/触控设置页/REPL 本地操作 */
} mcp_caller_t;

typedef enum {
    MCP_AUTH_OK               = 0,
    MCP_DENY_BAD_ARG          = 1,
    MCP_DENY_UNKNOWN_TOOL     = 2,
    MCP_DENY_USER_ONLY        = 3,
    MCP_DENY_CONFIRM_REQUIRED = 4,
    MCP_DENY_CONFIRM_MISMATCH = 5,
    MCP_DENY_CONFIRM_EXPIRED  = 6,
    MCP_DENY_ARG_POLICY       = 7
} mcp_policy_code_t;

typedef struct {
    bool        user_confirmed; /**< 必须为 true，标志经过用户显式确认 */
    const char* tool_name;      /**< 令牌绑定的精确工具名（禁止通配符） */
    const char* token;          /**< 非空确认令牌 */
    uint32_t    issued_ms;      /**< 签发时间（ms） */
    uint32_t    expires_ms;     /**< 过期时间（0 表示不限绝对时钟；否则要求 now_ms <= expires_ms） */
} mcp_user_auth_t;

typedef struct {
    bool              allowed;
    mcp_tool_tier_t   tier;
    mcp_policy_code_t code;
    char              reason[160];
} mcp_policy_verdict_t;

typedef struct {
    const char*     name;
    mcp_tool_tier_t tier;
    const char*     summary;
} mcp_tool_entry_t;

/** 查表获取工具注册项；未注册返回 NULL */
const mcp_tool_entry_t* mcp_tool_lookup(const char* tool_name);

/** 枚举静态权限表总数与条目 */
size_t mcp_tool_table_count(void);
const mcp_tool_entry_t* mcp_tool_table_entry(size_t idx);

/** 权限等级可读名称（"AI_AUTO" / "USER_CONFIRM" / "USER_ONLY"） */
const char* mcp_tool_tier_name(mcp_tool_tier_t tier);

/** 统一鉴权入口（带可选整型参数，如震动时长 ms；无额外参数时传 0） */
bool mcp_tool_authorize_with_args(const char* tool_name,
                                  mcp_caller_t caller,
                                  const mcp_user_auth_t* auth,
                                  uint32_t now_ms,
                                  int32_t arg_param,
                                  mcp_policy_verdict_t* out);

/** 统一鉴权入口（标准调用，等价于 ai_perm_mode = MCP_AI_PERM_STANDARD） */
bool mcp_tool_authorize(const char* tool_name,
                        mcp_caller_t caller,
                        const mcp_user_auth_t* auth,
                        uint32_t now_ms,
                        mcp_policy_verdict_t* out);

/**
 * @brief 按 AI 权限模式鉴权（带可选确认令牌、参数与详细裁决输出）。
 */
bool mcp_tool_authorize_mode(const char* tool_name,
                             mcp_caller_t caller,
                             uint8_t ai_perm_mode,
                             const mcp_user_auth_t* auth,
                             uint32_t now_ms,
                             int32_t arg_param,
                             mcp_policy_verdict_t* out);

/**
 * @brief 按 AI 权限模式快速校验工具是否放行（无显式用户确认令牌）。
 */
bool mcp_tool_check_mode(const char* tool_name,
                         mcp_caller_t caller,
                         uint8_t ai_perm_mode);

/**
 * @brief 编译期静态扫描 DSL/Rule JSON 中的工具与权限边界。
 * @param json_text  DSL 或 Rule 的 JSON 文本
 * @param auth       可选的用户显式确认令牌（用于 USER_CONFIRM 类工具编译期放行；传 NULL 表示纯 AI 自动生成）
 * @param now_ms     当前时间戳（用于令牌有效期判定）
 * @param err_out    拒绝原因输出缓冲
 * @param err_cap    err_out 容量
 * @return true = 合规放行；false = 拒绝并写入明确原因
 */
bool mcp_tool_check_dsl_json_mode(const char* json_text,
                                  uint8_t ai_perm_mode,
                                  const mcp_user_auth_t* auth,
                                  uint32_t now_ms,
                                  char* err_out,
                                  size_t err_cap);

bool mcp_tool_check_dsl_json(const char* json_text,
                             const mcp_user_auth_t* auth,
                             uint32_t now_ms,
                             char* err_out,
                             size_t err_cap);

/**
 * @brief 运行期 app_invoke(app, action) 与 MCP 权限表联动校验。
 */
bool mcp_tool_check_app_invoke_mode(const char* app,
                                    const char* action,
                                    mcp_caller_t caller,
                                    uint8_t ai_perm_mode,
                                    const mcp_user_auth_t* auth,
                                    uint32_t now_ms,
                                    mcp_policy_verdict_t* out);

bool mcp_tool_check_app_invoke(const char* app,
                               const char* action,
                               mcp_caller_t caller,
                               const mcp_user_auth_t* auth,
                               uint32_t now_ms,
                               mcp_policy_verdict_t* out);

#ifdef __cplusplus
}
#endif

#endif /* CPET_MCP_TOOL_POLICY_H */
