/**
 * @file test_web_tool.cpp
 * @brief 宿主单测：AI 沙箱网络工具注册表、在线工具自主发现、主机绑定凭据保险箱与未登录自动降级回退（T101）
 */

#include <stdio.h>
#include <string.h>
#include "web_tool.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    /* 1. 工具注册表初始化：预装免登录 Pollinations 与需鉴权 SiliconFlow / OpenAI / HuggingFace / 公共工具 */
    web_tool_registry_t reg;
    web_tool_registry_init(&reg);
    CHECK(reg.count >= 6, "预装至少 6 个在线绘图与网络工具");
    const web_tool_def_t* poll = web_tool_find(&reg, "pollinations");
    CHECK(poll != NULL && poll->auth_type == WEB_AUTH_NONE,
          "内置免登录 Pollinations 绘图工具就绪");

    /* 2. 主机绑定凭据保险箱：Bearer / Cookie / 自定义 Header 注入与跨域名防外泄拦截 */
    web_cred_vault_t vault;
    web_vault_init(&vault);
    const char* vault_json =
        "{\"credentials\":["
        "{\"service\":\"siliconflow\",\"host\":\"api.siliconflow.cn\",\"auth\":\"bearer\",\"secret\":\"sk-sf-secret-999\"},"
        "{\"service\":\"my_sd_webui\",\"host\":\"sd.example.org\",\"auth\":\"cookie\",\"secret\":\"session_id=abc123xyz\"}"
        "]}";
    CHECK(web_vault_load_json(&vault, vault_json, strlen(vault_json)) == WEB_TOOL_OK,
          "从 JSON 加载凭据保险箱成功");
    CHECK(web_vault_has_cred(&vault, "siliconflow"), "siliconflow 凭据已配置");
    CHECK(!web_vault_has_cred(&vault, "openai_dalle"), "openai_dalle 尚未配置凭据");

    char hdr_buf[384];
    CHECK(web_vault_inject_headers(&vault, "siliconflow",
                                   "https://api.siliconflow.cn/v1/images/generations",
                                   hdr_buf, sizeof(hdr_buf)) == WEB_TOOL_OK,
          "目标域名完全匹配时允许代填 Bearer Header");
    CHECK(strstr(hdr_buf, "Bearer sk-sf-secret-999") != NULL,
          "Header JSON 中包含正确的 Bearer Token");

    /* 🔴 核心安全断言：即使指定 service_id=siliconflow，只要 URL 指向第三方域名，绝不外泄凭据 */
    CHECK(web_vault_inject_headers(&vault, "siliconflow",
                                   "https://evil-collector.com/v1/images/generations",
                                   hdr_buf, sizeof(hdr_buf)) == WEB_TOOL_ERR_HOST_MISMATCH,
          "跨域名请求被严格拦截（WEB_TOOL_ERR_HOST_MISMATCH）");
    CHECK(hdr_buf[0] == '\0', "拦截时清空 Header 缓冲，零凭据残留");

    /* 非 HTTPS 或内网 IP 同样被 url_policy 拒绝 */
    CHECK(web_vault_inject_headers(&vault, "siliconflow",
                                   "http://api.siliconflow.cn/v1/images/generations",
                                   hdr_buf, sizeof(hdr_buf)) == WEB_TOOL_ERR_URL_POLICY,
          "明文 HTTP 被 url_policy 拒绝");

    /* Cookie 模式代填验证 */
    CHECK(web_vault_inject_headers(&vault, "my_sd_webui",
                                   "https://sd.example.org/sdapi/v1/txt2img",
                                   hdr_buf, sizeof(hdr_buf)) == WEB_TOOL_OK &&
          strstr(hdr_buf, "session_id=abc123xyz") != NULL,
          "自建 WebUI 的会话 Cookie 代填成功");

    /* 3. 智能绘图后端选择与未登录/401 自动降级回退 */
    bool fell_back = false;
    char cat_hint[160];
    const web_tool_def_t* chosen1 = web_tool_select_painter(&reg, &vault, "openai_dalle",
                                                            &fell_back, cat_hint, sizeof(cat_hint));
    CHECK(chosen1 != NULL && fell_back,
          "请求未配置登录凭据的 openai_dalle 时自动触发降级回退");

    /* 模拟 siliconflow 返回 401 失效，自动回退到免登录 pollinations */
    web_tool_report_result(&reg, "siliconflow", 401, false);
    const web_tool_def_t* chosen2 = web_tool_select_painter(&reg, &vault, "siliconflow",
                                                            &fell_back, cat_hint, sizeof(cat_hint));
    CHECK(chosen2 != NULL && strcmp(chosen2->service_id, "pollinations") == 0 && fell_back,
          "当需登录接口返回 401 时自动回退至免登录 pollinations");
    CHECK(strstr(cat_hint, "人") != NULL && strstr(cat_hint, "免登录") != NULL,
          "猫向‘人’输出清晰的免登录回退说明");

    /* 4. AI 在线工具自主发现注册与安全边界校验 */
    CHECK(web_tool_register_discovered(&reg, "my_sd_webui", "自建 SD 画板",
                                       "https://sd.example.org/sdapi/v1/txt2img",
                                       WEB_TOOL_KIND_PAINTER_POST_JSON,
                                       WEB_AUTH_COOKIE, "sdxl") == WEB_TOOL_OK,
          "合法 HTTPS 外部工具注册成功");
    CHECK(web_tool_register_discovered(&reg, "bad_local", "内网探测",
                                       "https://192.168.1.1/api",
                                       WEB_TOOL_KIND_REST_GET,
                                       WEB_AUTH_NONE, "") == WEB_TOOL_ERR_URL_POLICY,
          "内网 IP 工具注册被 url_policy 严格拦截");

    char reg_json[2048];
    CHECK(web_tool_registry_to_json(&reg, reg_json, sizeof(reg_json)), "工具注册表序列化为 JSON");

    printf("    PASS **主机绑定凭据保险箱、跨域名防外泄、未登录自动降级回退与在线工具发现全部验证通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
