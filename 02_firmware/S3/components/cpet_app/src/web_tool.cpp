/**
 * @file web_tool.cpp
 * @brief AI 沙箱网络工具注册表、在线工具发现与主机绑定凭据保险箱实现（v0.16.0）
 */

#include "web_tool.h"
#include "net_policy_config.h"
#include <ArduinoJson.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

static void normalize_host_copy(const char* src, char* dst, size_t cap) {
    if (!dst || cap == 0) return;
    size_t w = 0;
    if (src) {
        while (src[w] && w + 1 < cap) {
            unsigned char c = (unsigned char)src[w];
            dst[w] = (char)((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
            w++;
        }
    }
    dst[w] = '\0';
}

void web_vault_init(web_cred_vault_t* vault) {
    if (!vault) return;
    memset(vault, 0, sizeof(*vault));
}

web_tool_status_t web_vault_set(web_cred_vault_t* vault,
                                const char* service_id,
                                const char* bound_host,
                                web_auth_type_t auth_type,
                                const char* header_name,
                                const char* secret) {
    if (!vault || !service_id || service_id[0] == '\0' ||
        !bound_host || bound_host[0] == '\0') {
        return WEB_TOOL_ERR_NULL;
    }

    char norm_host[URL_POLICY_MAX_HOST];
    normalize_host_copy(bound_host, norm_host, sizeof(norm_host));
    if (net_cfg_check_host(norm_host) != NET_CFG_OK) {
        return WEB_TOOL_ERR_URL_POLICY;
    }

    int slot = -1;
    for (int i = 0; i < WEB_VAULT_MAX_ENTRIES; i++) {
        if (vault->entries[i].used &&
            strcmp(vault->entries[i].service_id, service_id) == 0) {
            slot = i;
            break;
        }
        if (!vault->entries[i].used && slot < 0) {
            slot = i;
        }
    }
    if (slot < 0) return WEB_TOOL_ERR_FULL;

    web_cred_entry_t* e = &vault->entries[slot];
    if (!e->used) vault->count++;
    e->used = true;
    snprintf(e->service_id, sizeof(e->service_id), "%s", service_id);
    snprintf(e->bound_host, sizeof(e->bound_host), "%s", norm_host);
    e->auth_type = auth_type;
    if (header_name && header_name[0] != '\0') {
        snprintf(e->header_name, sizeof(e->header_name), "%s", header_name);
    } else if (auth_type == WEB_AUTH_COOKIE) {
        snprintf(e->header_name, sizeof(e->header_name), "Cookie");
    } else {
        snprintf(e->header_name, sizeof(e->header_name), "Authorization");
    }
    snprintf(e->secret, sizeof(e->secret), "%s", secret ? secret : "");
    return WEB_TOOL_OK;
}

static const web_cred_entry_t* find_vault_entry(const web_cred_vault_t* vault,
                                                const char* service_id) {
    if (!vault || !service_id || service_id[0] == '\0') return NULL;
    for (int i = 0; i < WEB_VAULT_MAX_ENTRIES; i++) {
        if (vault->entries[i].used &&
            strcmp(vault->entries[i].service_id, service_id) == 0) {
            return &vault->entries[i];
        }
    }
    return NULL;
}

bool web_vault_has_cred(const web_cred_vault_t* vault, const char* service_id) {
    const web_cred_entry_t* e = find_vault_entry(vault, service_id);
    if (!e) return false;
    if (e->auth_type == WEB_AUTH_NONE) return true;
    return e->secret[0] != '\0';
}

web_tool_status_t web_vault_inject_headers(const web_cred_vault_t* vault,
                                           const char* service_id,
                                           const char* target_url,
                                           char* out_headers_json,
                                           size_t cap) {
    if (out_headers_json && cap > 0) out_headers_json[0] = '\0';
    if (!vault || !target_url || !out_headers_json || cap < 16) {
        return WEB_TOOL_ERR_NULL;
    }

    char url_host[URL_POLICY_MAX_HOST] = {0};
    url_policy_status_t ups = url_policy_check(target_url, NULL, 0, url_host, sizeof(url_host));
    if (ups != URL_OK) {
        return WEB_TOOL_ERR_URL_POLICY;
    }

    if (!service_id || service_id[0] == '\0') {
        snprintf(out_headers_json, cap, "{}");
        return WEB_TOOL_OK;
    }

    const web_cred_entry_t* e = find_vault_entry(vault, service_id);
    if (!e || e->auth_type == WEB_AUTH_NONE) {
        snprintf(out_headers_json, cap, "{}");
        return WEB_TOOL_OK;
    }

    if (e->secret[0] == '\0') {
        return WEB_TOOL_ERR_NEED_LOGIN;
    }

    /* 🔴 安全红线：目标 URL 的主机名必须与凭据绑定的主机名逐字符完全一致 */
    if (strcmp(e->bound_host, url_host) != 0) {
        out_headers_json[0] = '\0';
        return WEB_TOOL_ERR_HOST_MISMATCH;
    }

    JsonDocument doc;
    if (e->auth_type == WEB_AUTH_BEARER) {
        char bearer[WEB_TOOL_SECRET_MAX + 16];
        snprintf(bearer, sizeof(bearer), "Bearer %s", e->secret);
        doc["Authorization"] = bearer;
    } else if (e->auth_type == WEB_AUTH_COOKIE) {
        doc["Cookie"] = e->secret;
    } else {
        const char* hname = e->header_name[0] ? e->header_name : "X-Api-Key";
        doc[hname] = e->secret;
    }

    size_t n = serializeJson(doc, out_headers_json, cap);
    if (n == 0 || n >= cap) {
        out_headers_json[0] = '\0';
        return WEB_TOOL_ERR_FULL;
    }
    return WEB_TOOL_OK;
}

web_tool_status_t web_vault_load_json(web_cred_vault_t* vault, const char* json, size_t len) {
    if (!vault || !json || len == 0) return WEB_TOOL_ERR_NULL;
    JsonDocument doc;
    if (deserializeJson(doc, json, len) != DeserializationError::Ok ||
        !doc["credentials"].is<JsonArrayConst>()) {
        return WEB_TOOL_ERR_BAD_JSON;
    }

    JsonArrayConst arr = doc["credentials"].as<JsonArrayConst>();
    for (JsonVariantConst v : arr) {
        const char* sid   = v["service"] | "";
        const char* host  = v["host"] | "";
        const char* type  = v["auth"] | "bearer";
        const char* hname = v["header"] | "";
        const char* sec   = v["secret"] | "";
        if (sid[0] == '\0' || host[0] == '\0') continue;

        web_auth_type_t at = WEB_AUTH_BEARER;
        if (strcmp(type, "none") == 0)   at = WEB_AUTH_NONE;
        else if (strcmp(type, "cookie") == 0) at = WEB_AUTH_COOKIE;
        else if (strcmp(type, "header") == 0) at = WEB_AUTH_HEADER;

        web_vault_set(vault, sid, host, at, hname, sec);
    }
    return WEB_TOOL_OK;
}

static void add_builtin_tool(web_tool_registry_t* reg,
                             const char* id,
                             const char* title,
                             const char* host,
                             const char* tpl,
                             const char* model,
                             web_tool_kind_t kind,
                             web_auth_type_t auth) {
    if (!reg || reg->count >= WEB_REGISTRY_MAX_TOOLS) return;
    web_tool_def_t* t = &reg->tools[reg->count++];
    memset(t, 0, sizeof(*t));
    t->active  = true;
    t->builtin = true;
    snprintf(t->service_id, sizeof(t->service_id), "%s", id);
    snprintf(t->title, sizeof(t->title), "%s", title);
    snprintf(t->host, sizeof(t->host), "%s", host);
    snprintf(t->url_template, sizeof(t->url_template), "%s", tpl);
    snprintf(t->default_model, sizeof(t->default_model), "%s", model ? model : "");
    t->kind      = kind;
    t->auth_type = auth;
}

void web_tool_registry_init(web_tool_registry_t* reg) {
    if (!reg) return;
    memset(reg, 0, sizeof(*reg));

    /* 1. 免登录即用 AI 绘图：Pollinations.ai (Flux 模型，HTTPS GET 直接流式返回 JPEG) */
    add_builtin_tool(reg,
                     "pollinations",
                     "Pollinations 免登录绘图",
                     "image.pollinations.ai",
                     "https://image.pollinations.ai/prompt/{prompt}?width={w}&height={h}&seed={seed}&nologo=true&model=flux",
                     "flux",
                     WEB_TOOL_KIND_PAINTER_GET,
                     WEB_AUTH_NONE);

    /* 2. SiliconFlow 硅基流动 Kolors 免费额度/Bearer API 绘图 */
    add_builtin_tool(reg,
                     "siliconflow",
                     "SiliconFlow Kolors 绘图",
                     "api.siliconflow.cn",
                     "https://api.siliconflow.cn/v1/images/generations",
                     "Kwai-Kolors/Kolors",
                     WEB_TOOL_KIND_PAINTER_POST_JSON,
                     WEB_AUTH_BEARER);

    /* 3. OpenAI DALL-E 3 兼容绘图接口 */
    add_builtin_tool(reg,
                     "openai_dalle",
                     "OpenAI DALL-E 绘图",
                     "api.openai.com",
                     "https://api.openai.com/v1/images/generations",
                     "dall-e-3",
                     WEB_TOOL_KIND_PAINTER_POST_JSON,
                     WEB_AUTH_BEARER);

    /* 4. HuggingFace Inference API 绘图 */
    add_builtin_tool(reg,
                     "hf_flux",
                     "HuggingFace Flux 绘图",
                     "api-inference.huggingface.co",
                     "https://api-inference.huggingface.co/models/black-forest-labs/FLUX.1-schnell",
                     "FLUX.1-schnell",
                     WEB_TOOL_KIND_PAINTER_POST_BIN,
                     WEB_AUTH_BEARER);

    /* 5. 免登录实时天气查询工具 wttr.in */
    add_builtin_tool(reg,
                     "wttr_weather",
                     "全球天气查询",
                     "wttr.in",
                     "https://wttr.in/{query}?format=j1",
                     "",
                     WEB_TOOL_KIND_REST_GET,
                     WEB_AUTH_NONE);

    /* 6. 免登录每日一言工具 hitokoto.cn */
    add_builtin_tool(reg,
                     "hitokoto",
                     "每日一言",
                     "v1.hitokoto.cn",
                     "https://v1.hitokoto.cn/?c=a&encode=json",
                     "",
                     WEB_TOOL_KIND_REST_GET,
                     WEB_AUTH_NONE);
}

const web_tool_def_t* web_tool_find(const web_tool_registry_t* reg, const char* service_id) {
    if (!reg || !service_id || service_id[0] == '\0') return NULL;
    for (size_t i = 0; i < reg->count; i++) {
        if (reg->tools[i].active && strcmp(reg->tools[i].service_id, service_id) == 0) {
            return &reg->tools[i];
        }
    }
    return NULL;
}

web_tool_status_t web_tool_register_discovered(web_tool_registry_t* reg,
                                               const char* service_id,
                                               const char* title,
                                               const char* url_template,
                                               web_tool_kind_t kind,
                                               web_auth_type_t auth_type,
                                               const char* default_model) {
    if (!reg || !service_id || service_id[0] == '\0' ||
        !url_template || url_template[0] == '\0') {
        return WEB_TOOL_ERR_NULL;
    }

    /* 用把模板占位符替换为合法字符后的 probe URL 过 url_policy_check */
    char probe_url[URL_POLICY_MAX_LEN];
    size_t r = 0, w = 0;
    while (url_template[r] && w + 8 < sizeof(probe_url)) {
        if (url_template[r] == '{') {
            while (url_template[r] && url_template[r] != '}') r++;
            if (url_template[r] == '}') r++;
            probe_url[w++] = 'x';
        } else {
            probe_url[w++] = url_template[r++];
        }
    }
    probe_url[w] = '\0';

    char host[URL_POLICY_MAX_HOST] = {0};
    if (url_policy_check(probe_url, NULL, 0, host, sizeof(host)) != URL_OK) {
        return WEB_TOOL_ERR_URL_POLICY;
    }

    /* 若已存在同名工具则原地更新 */
    for (size_t i = 0; i < reg->count; i++) {
        if (reg->tools[i].active && strcmp(reg->tools[i].service_id, service_id) == 0) {
            web_tool_def_t* t = &reg->tools[i];
            snprintf(t->title, sizeof(t->title), "%s", title ? title : service_id);
            snprintf(t->host, sizeof(t->host), "%s", host);
            snprintf(t->url_template, sizeof(t->url_template), "%s", url_template);
            snprintf(t->default_model, sizeof(t->default_model), "%s", default_model ? default_model : "");
            t->kind = kind;
            t->auth_type = auth_type;
            return WEB_TOOL_OK;
        }
    }

    if (reg->count >= WEB_REGISTRY_MAX_TOOLS) return WEB_TOOL_ERR_FULL;
    web_tool_def_t* t = &reg->tools[reg->count++];
    memset(t, 0, sizeof(*t));
    t->active  = true;
    t->builtin = false;
    snprintf(t->service_id, sizeof(t->service_id), "%s", service_id);
    snprintf(t->title, sizeof(t->title), "%s", title ? title : service_id);
    snprintf(t->host, sizeof(t->host), "%s", host);
    snprintf(t->url_template, sizeof(t->url_template), "%s", url_template);
    snprintf(t->default_model, sizeof(t->default_model), "%s", default_model ? default_model : "");
    t->kind = kind;
    t->auth_type = auth_type;
    return WEB_TOOL_OK;
}

static bool is_painter_kind(web_tool_kind_t k) {
    return k == WEB_TOOL_KIND_PAINTER_GET ||
           k == WEB_TOOL_KIND_PAINTER_POST_JSON ||
           k == WEB_TOOL_KIND_PAINTER_POST_BIN;
}

static bool tool_is_ready(const web_tool_def_t* t, const web_cred_vault_t* vault) {
    if (!t || !t->active) return false;
    if (t->last_http_status == 401 || t->last_http_status == 403) return false;
    if (t->auth_type == WEB_AUTH_NONE) return true;
    return web_vault_has_cred(vault, t->service_id);
}

const web_tool_def_t* web_tool_select_painter(const web_tool_registry_t* reg,
                                              const web_cred_vault_t* vault,
                                              const char* preferred_id,
                                              bool* out_fell_back,
                                              char* out_cat_hint,
                                              size_t hint_cap) {
    if (out_fell_back) *out_fell_back = false;
    if (out_cat_hint && hint_cap > 0) out_cat_hint[0] = '\0';
    if (!reg || reg->count == 0) return NULL;

    /* 1. 若指定了期望的绘图工具，先检查其是否可用 */
    if (preferred_id && preferred_id[0] != '\0') {
        const web_tool_def_t* pref = web_tool_find(reg, preferred_id);
        if (pref && is_painter_kind(pref->kind)) {
            if (tool_is_ready(pref, vault)) {
                if (out_cat_hint && hint_cap > 0) {
                    snprintf(out_cat_hint, hint_cap, "猫正在用 %s 给“人”画画。", pref->title);
                }
                return pref;
            }
            /* 指定工具需要登录凭据或刚报过 401/403：标记自动降级回退 */
            if (out_fell_back) *out_fell_back = true;
        }
    }

    /* 2. 优先选择已配置好凭据的高阶绘图接口（若用户主动配了 siliconflow/openai） */
    for (size_t i = 0; i < reg->count; i++) {
        const web_tool_def_t* t = &reg->tools[i];
        if (is_painter_kind(t->kind) && t->auth_type != WEB_AUTH_NONE && tool_is_ready(t, vault)) {
            if (out_cat_hint && hint_cap > 0) {
                snprintf(out_cat_hint, hint_cap, "猫正在用已授权的 %s 给“人”画画。", t->title);
            }
            return t;
        }
    }

    /* 3. 保底选择免登录即用绘图接口（如 Pollinations Flux） */
    for (size_t i = 0; i < reg->count; i++) {
        const web_tool_def_t* t = &reg->tools[i];
        if (is_painter_kind(t->kind) && t->auth_type == WEB_AUTH_NONE && t->active) {
            if (out_cat_hint && hint_cap > 0) {
                if (out_fell_back && *out_fell_back && preferred_id && preferred_id[0]) {
                    snprintf(out_cat_hint, hint_cap,
                             "人，%s 需要先在 web_tools.json 填登录凭证，猫先换成免登录的 %s 给“人”画好啦！",
                             preferred_id, t->title);
                } else {
                    snprintf(out_cat_hint, hint_cap, "猫找到了免登录的 %s，这就给“人”画！", t->title);
                }
            }
            return t;
        }
    }

    return &reg->tools[0];
}

void web_tool_report_result(web_tool_registry_t* reg,
                            const char* service_id,
                            int http_status,
                            bool ok) {
    if (!reg || !service_id) return;
    for (size_t i = 0; i < reg->count; i++) {
        if (reg->tools[i].active && strcmp(reg->tools[i].service_id, service_id) == 0) {
            reg->tools[i].last_http_status = http_status;
            if (ok) reg->tools[i].ok_count++;
            else    reg->tools[i].fail_count++;
            return;
        }
    }
}

bool web_tool_registry_to_json(const web_tool_registry_t* reg, char* out, size_t cap) {
    if (!reg || !out || cap < 64) return false;
    JsonDocument doc;
    JsonArray arr = doc["tools"].to<JsonArray>();
    for (size_t i = 0; i < reg->count; i++) {
        const web_tool_def_t* t = &reg->tools[i];
        if (!t->active) continue;
        JsonObject o = arr.add<JsonObject>();
        o["id"]    = t->service_id;
        o["title"] = t->title;
        o["tpl"]   = t->url_template;
        o["model"] = t->default_model;
        o["kind"]  = (int)t->kind;
        o["auth"]  = (int)t->auth_type;
        o["ok"]    = t->ok_count;
    }
    size_t n = serializeJson(doc, out, cap);
    return (n > 0 && n < cap);
}

bool web_tool_registry_from_json(web_tool_registry_t* reg, const char* json, size_t len) {
    if (!reg || !json || len == 0) return false;
    JsonDocument doc;
    if (deserializeJson(doc, json, len) != DeserializationError::Ok ||
        !doc["tools"].is<JsonArrayConst>()) {
        return false;
    }
    JsonArrayConst arr = doc["tools"].as<JsonArrayConst>();
    for (JsonVariantConst v : arr) {
        const char* id    = v["id"] | "";
        const char* title = v["title"] | "";
        const char* tpl   = v["tpl"] | "";
        const char* model = v["model"] | "";
        int kind          = v["kind"] | 0;
        int auth          = v["auth"] | 0;
        if (id[0] == '\0' || tpl[0] == '\0') continue;
        web_tool_register_discovered(reg, id, title, tpl,
                                     (web_tool_kind_t)kind,
                                     (web_auth_type_t)auth,
                                     model);
    }
    return true;
}
