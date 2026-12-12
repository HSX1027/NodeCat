/**
 * @file web_tool.h
 * @brief AI 沙箱网络工具注册表、在线工具发现与主机绑定凭据保险箱（v0.16.0）
 *
 * 解决三大核心问题：
 *   1. **免登录即用 + 需登录降级回退**：内置免鉴权绘图（Pollinations Flux）与公共工具，
 *      同时支持需鉴权服务（SiliconFlow Kolors / OpenAI / HuggingFace / 自建 WebUI Cookie）；
 *      当需登录服务未配凭据或返回 401/403 时，自动回退至免登录服务并给出猫味提示。
 *   2. **凭据代填与防外泄红线（Host-Bound Credential Vault）**：
 *      API Key / Bearer Token / Session Cookie 仅存于保险箱（TF 卡 / NVS），绝不进入 AI 提示词
 *      或 DSL 字节码；仅当目标 URL 通过 `url_policy_check` 且主机名与保险箱条目**逐字符精确匹配**时，
 *      才由 S3 底层代填鉴权 Header。
 *   3. **突破 SandboxVM 64 字节字符串限制**：长 URL（最高 768 字节）与工具模板在注册表中管理，
 *      沙箱与对话信封仅通过 `service_id` 与参数触发。
 */

#ifndef CPET_WEB_TOOL_H
#define CPET_WEB_TOOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "url_policy.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WEB_TOOL_ID_MAX         24
#define WEB_TOOL_NAME_MAX       32
#define WEB_TOOL_URL_TPL_MAX    256
#define WEB_TOOL_MODEL_MAX      48
#define WEB_TOOL_HEADER_KEY_MAX 32
#define WEB_TOOL_SECRET_MAX     160
#define WEB_VAULT_MAX_ENTRIES   8
#define WEB_REGISTRY_MAX_TOOLS  10

typedef enum {
    WEB_AUTH_NONE   = 0,  /**< 免登录公开接口 */
    WEB_AUTH_BEARER = 1,  /**< Authorization: Bearer <secret> */
    WEB_AUTH_HEADER = 2,  /**< 自定义 Header（如 X-Api-Key: <secret>） */
    WEB_AUTH_COOKIE = 3,  /**< 浏览器会话 Cookie: <secret> */
} web_auth_type_t;

typedef enum {
    WEB_TOOL_KIND_PAINTER_GET       = 0, /**< GET 直接流式返回图片字节（如 Pollinations） */
    WEB_TOOL_KIND_PAINTER_POST_JSON = 1, /**< POST JSON 返回含图片 URL 的 JSON（如 SiliconFlow/OpenAI） */
    WEB_TOOL_KIND_PAINTER_POST_BIN  = 2, /**< POST JSON 直接返回图片流（如 HuggingFace Inference） */
    WEB_TOOL_KIND_REST_GET          = 3, /**< 通用 GET 文本/JSON 工具（天气/一言/百科等） */
    WEB_TOOL_KIND_REST_POST         = 4, /**< 通用 POST Webhook/MCP 工具 */
} web_tool_kind_t;

typedef enum {
    WEB_TOOL_OK = 0,
    WEB_TOOL_ERR_NULL,
    WEB_TOOL_ERR_URL_POLICY,     /**< 被 url_policy 拦截（非 HTTPS / 内网 / IP 等） */
    WEB_TOOL_ERR_NOT_FOUND,      /**< 未找到指定 service_id */
    WEB_TOOL_ERR_NEED_LOGIN,     /**< 该服务需要凭据但保险箱中尚未配置 */
    WEB_TOOL_ERR_HOST_MISMATCH,  /**< 目标 URL 主机名与凭据绑定的主机名不一致（拒绝外泄凭据） */
    WEB_TOOL_ERR_FULL,           /**< 注册表或保险箱已满 */
    WEB_TOOL_ERR_BAD_JSON,       /**< 配置文件 JSON 解析失败 */
} web_tool_status_t;

typedef struct {
    bool            used;
    char            service_id[WEB_TOOL_ID_MAX];
    char            bound_host[URL_POLICY_MAX_HOST]; /**< 严格绑定的小写域名 */
    web_auth_type_t auth_type;
    char            header_name[WEB_TOOL_HEADER_KEY_MAX];
    char            secret[WEB_TOOL_SECRET_MAX];
} web_cred_entry_t;

typedef struct {
    web_cred_entry_t entries[WEB_VAULT_MAX_ENTRIES];
    size_t           count;
} web_cred_vault_t;

typedef struct {
    bool            active;
    bool            builtin;
    char            service_id[WEB_TOOL_ID_MAX];
    char            title[WEB_TOOL_NAME_MAX];
    char            host[URL_POLICY_MAX_HOST];
    char            url_template[WEB_TOOL_URL_TPL_MAX];
    char            default_model[WEB_TOOL_MODEL_MAX];
    web_tool_kind_t kind;
    web_auth_type_t auth_type;
    uint16_t        ok_count;
    uint16_t        fail_count;
    int             last_http_status;
} web_tool_def_t;

typedef struct {
    web_tool_def_t tools[WEB_REGISTRY_MAX_TOOLS];
    size_t         count;
} web_tool_registry_t;

/** 初始化凭据保险箱 */
void web_vault_init(web_cred_vault_t* vault);

/** 添加或更新一条主机绑定的服务凭据（自动归一化 bound_host 并校验合法域名） */
web_tool_status_t web_vault_set(web_cred_vault_t* vault,
                                const char* service_id,
                                const char* bound_host,
                                web_auth_type_t auth_type,
                                const char* header_name,
                                const char* secret);

/** 判断某个 service_id 是否已在保险箱中配有有效凭据 */
bool web_vault_has_cred(const web_cred_vault_t* vault, const char* service_id);

/**
 * @brief 为目标 URL 安全代填鉴权 Header JSON。
 *
 * 安全铁律：
 *   1. 先调用 `url_policy_check` 验证 `target_url` 合法（HTTPS、非内网、非 IP）并提取 `url_host`；
 *   2. 若 `service_id` 需要凭据，核对保险箱中该 `service_id` 的 `bound_host` 是否与 `url_host` **完全相等**；
 *   3. 若主机名不匹配，立即返回 `WEB_TOOL_ERR_HOST_MISMATCH` 且清空 `out_headers_json`，绝不把凭据发给第三方域名。
 */
web_tool_status_t web_vault_inject_headers(const web_cred_vault_t* vault,
                                           const char* service_id,
                                           const char* target_url,
                                           char* out_headers_json,
                                           size_t cap);

/** 从 JSON 文本加载凭据保险箱（如 `/sdcard/settings/web_tools.json`） */
web_tool_status_t web_vault_load_json(web_cred_vault_t* vault, const char* json, size_t len);

/** 初始化网络工具注册表（预装免登录 Pollinations 绘图、SiliconFlow、OpenAI、天气、一言等） */
void web_tool_registry_init(web_tool_registry_t* reg);

/** 按 service_id 查找工具定义 */
const web_tool_def_t* web_tool_find(const web_tool_registry_t* reg, const char* service_id);

/**
 * @brief AI 自主发现/扩展新的网上工具并加入注册表（必须通过 `url_policy` 校验）。
 */
web_tool_status_t web_tool_register_discovered(web_tool_registry_t* reg,
                                               const char* service_id,
                                               const char* title,
                                               const char* url_template,
                                               web_tool_kind_t kind,
                                               web_auth_type_t auth_type,
                                               const char* default_model);

/**
 * @brief 为 AI 绘图任务智能选择可用后端（含未登录/401 自动降级回退到免登录接口）。
 *
 * @param reg                 工具注册表
 * @param vault               凭据保险箱
 * @param preferred_id        期望使用的服务 ID（可为 NULL 或空串表示自动选最优）
 * @param out_fell_back       输出：是否因缺少登录凭据/故障而触发了自动降级回退
 * @param out_cat_hint        输出：给“人”的猫味说明（如提示某接口需配 Key 已自动切到免登录绘图）
 * @param hint_cap            `out_cat_hint` 容量
 * @return 选中的可用绘图工具定义（至少保底返回免登录 `pollinations`）
 */
const web_tool_def_t* web_tool_select_painter(const web_tool_registry_t* reg,
                                              const web_cred_vault_t* vault,
                                              const char* preferred_id,
                                              bool* out_fell_back,
                                              char* out_cat_hint,
                                              size_t hint_cap);

/** 记录一次网络工具调用结果（用于动态健康度与 401/403 自动避让） */
void web_tool_report_result(web_tool_registry_t* reg,
                            const char* service_id,
                            int http_status,
                            bool ok);

/** 序列化/反序列化工具注册表（持久化到 `/ailib/web_tools/registry.json`） */
bool web_tool_registry_to_json(const web_tool_registry_t* reg, char* out, size_t cap);
bool web_tool_registry_from_json(web_tool_registry_t* reg, const char* json, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* CPET_WEB_TOOL_H */
