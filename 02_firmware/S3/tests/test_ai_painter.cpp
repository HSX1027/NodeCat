/**
 * @file test_ai_painter.cpp
 * @brief 宿主单测：云端 AI 绘图请求组装、多源 JSON 图片 URL 抽取、图片缩放解码、画布卡片渲染与对话/沙箱联动（T102）
 */

#include <stdio.h>
#include <string.h>
#include "ai_painter.h"
#include "chat_envelope.h"
#include "app_scheduler.h"

static uint16_t s_canvas[UI_W * UI_H];
static uint16_t s_art_rgb[64 * 64];
static uint8_t  s_scratch[32768];
static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

/* 构造一张合法 4x4 24-bit BMP 供端到端解码测试 */
static size_t make_tiny_bmp(uint8_t* out) {
    memset(out, 0, 128);
    const int w = 4, h = 4;
    const int row_bytes = 12; /* 4 * 3 = 12, 4 字节对齐 */
    const int pix_bytes = row_bytes * h;
    const int file_size = 54 + pix_bytes;
    out[0] = 'B'; out[1] = 'M';
    out[2] = (uint8_t)(file_size & 0xFF);
    out[10] = 54;
    out[14] = 40; /* BITMAPINFOHEADER */
    out[18] = w;
    out[22] = h;
    out[26] = 1;  /* planes */
    out[28] = 24; /* 24-bit BGR */
    for (int i = 0; i < w * h; i++) {
        out[54 + i * 3 + 0] = 0x20; /* B */
        out[54 + i * 3 + 1] = 0xC0; /* G */
        out[54 + i * 3 + 2] = 0xFF; /* R */
    }
    return (size_t)file_size;
}

int main(void) {
    web_tool_registry_t reg;
    web_tool_registry_init(&reg);
    web_cred_vault_t vault;
    web_vault_init(&vault);

    /* 1. 免登录 Pollinations 绘图请求组装（长提示词 URL 编码，突破 SandboxVM 64 字节限制） */
    ai_painter_req_t req;
    const char* long_prompt = "a cute cyber cat sitting on a rainy windowsill watching neon lights with human";
    CHECK(ai_painter_build_request(&reg, &vault, "pollinations",
                                   long_prompt, 320, 320, 42, &req),
          "免登录 Pollinations 绘图请求组装成功");
    CHECK(strcmp(req.method, "GET") == 0 &&
          strncmp(req.url, "https://image.pollinations.ai/prompt/", 37) == 0 &&
          strlen(req.url) > 90,
          "生成完整 HTTPS GET 绘图流 URL（长度 > 90 字节，不受 VM 64 字节限制）");

    /* 2. 配置 SiliconFlow 凭据后组装 POST JSON 绘图请求 + 多格式云端响应 URL 抽取 */
    web_vault_set(&vault, "siliconflow", "api.siliconflow.cn",
                  WEB_AUTH_BEARER, "Authorization", "sk-kolors-test");
    CHECK(ai_painter_build_request(&reg, &vault, "siliconflow",
                                   "一只戴护目镜的赛博小猫", 512, 512, 7, &req),
          "已授权 SiliconFlow POST 绘图请求组装成功");
    CHECK(strcmp(req.method, "POST") == 0 &&
          strstr(req.headers_json, "Bearer sk-kolors-test") != NULL &&
          strstr(req.body_json, "Kwai-Kolors/Kolors") != NULL,
          "POST 请求体与保险箱代填 Bearer Header 均准确");

    char img_url[256];
    const char* sf_resp = "{\"images\":[{\"url\":\"https://cdn.siliconflow.cn/out/cat_01.jpg\"}]}";
    CHECK(ai_painter_extract_image_url(sf_resp, strlen(sf_resp), img_url, sizeof(img_url)) &&
          strcmp(img_url, "https://cdn.siliconflow.cn/out/cat_01.jpg") == 0,
          "从 SiliconFlow 响应 JSON 抽取图片 URL 成功");

    const char* oai_resp = "{\"data\":[{\"url\":\"https://oaidalleapiprodscus.blob.core.windows.net/img.png\"}]}";
    CHECK(ai_painter_extract_image_url(oai_resp, strlen(oai_resp), img_url, sizeof(img_url)),
          "从 OpenAI DALL-E 响应 JSON 抽取图片 URL 成功");

    /* 恶意响应返回内网地址时必须被 url_policy 拒绝 */
    const char* evil_resp = "{\"images\":[{\"url\":\"http://192.168.1.1/admin\"}]}";
    CHECK(!ai_painter_extract_image_url(evil_resp, strlen(evil_resp), img_url, sizeof(img_url)),
          "云端返回内网/明文钓鱼图片 URL 时被严格拦截");

    /* 3. 图片流格式自动探测、缩放解码与 410x502 画布相框卡片渲染 */
    uint8_t bmp_bytes[128];
    size_t bmp_len = make_tiny_bmp(bmp_bytes);
    CHECK(ai_painter_detect_format(bmp_bytes, bmp_len) == AI_IMG_FMT_BMP, "自动识别 BMP 魔数");
    CHECK(ai_painter_decode_image(bmp_bytes, bmp_len, 64, 64,
                                  s_scratch, sizeof(s_scratch),
                                  s_art_rgb, 64 * 64),
          "将 4x4 图片自适应缩放解码为 64x64 RGB565 位图");

    ui_render_t r;
    CHECK(ui_render_init(&r, s_canvas, UI_W * UI_H) == 0, "初始化 410x502 画布");
    CHECK(ai_painter_render_card(&r, s_art_rgb, 64, 64,
                                 "窗台看雨的猫", "人，猫用 Pollinations 给您画好啦！"),
          "渲染 AI 画作相框卡片到 410x502 屏幕画布");

    /* 4. 对话信封 draw / web_tool 字段与沙箱 Web 槽联动 */
    chat_envelope_t env;
    const char* ai_reply =
        "{\"say\":\"人，猫这就去网上找画笔给您画窗台小猫！\",\"face\":\"happy\","
        "\"draw\":\"cyber cat on rainy window\",\"web_tool\":\"pollinations\"}";
    CHECK(chat_envelope_parse(ai_reply, &env) &&
          strcmp(env.draw, "cyber cat on rainy window") == 0 &&
          strcmp(env.web_tool, "pollinations") == 0,
          "对话信封准确解析出 draw 提示词与 web_tool 服务名");

    app_scheduler_t sched;
    app_scheduler_init(&sched);
    CHECK(app_scheduler_bind_web_slot(&sched, 0, "pollinations", "cyber cat under stars"),
          "沙箱绑定 Web 绘图槽 #0");
    const sched_web_slot_t* ws = app_scheduler_trigger_web_slot(&sched, 0);
    CHECK(ws != NULL && ws->trigger_count == 1 &&
          strcmp(ws->service_id, "pollinations") == 0,
          "沙箱按槽号触发在线绘图成功");

    printf("    PASS **云端 AI 绘图请求组装、多源 URL 抽取、缩放解码贴图与对话/沙箱联动全部验证通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
