/**
 * @file ai_painter.h
 * @brief 云端 AI 绘图请求组装、多源 JSON 图片 URL 抽取、三格式自适应缩放解码与画布卡片渲染（v0.16.0）
 *
 * 支持三类在线 AI 绘图流：
 *   1. 免登录直连流（`WEB_TOOL_KIND_PAINTER_GET`，如 Pollinations Flux）：
 *      URL-encode 提示词后直接通过 HTTPS GET 流式拉取图片字节；
 *   2. 需鉴权 REST JSON -> 二次流式下载（`WEB_TOOL_KIND_PAINTER_POST_JSON`，如 SiliconFlow Kolors / OpenAI DALL-E）：
 *      先由保险箱安全代填 Bearer/Header 发起 POST，从返回 JSON 中抽取 `images[0].url` / `data[0].url` / `output[0]`，
 *      经 `url_policy_check` 校验后再走流式下载；
 *   3. 需鉴权二进制流（`WEB_TOOL_KIND_PAINTER_POST_BIN`，如 HuggingFace Inference API）。
 *
 * 解码与显示：
 *   自动探测魔数（JPEG `FF D8` / PNG `89 50 4E 47` / BMP `42 4D`），直接按目标展示框缩放到 RGB565 并贴上 410×502 画布。
 */

#ifndef CPET_AI_PAINTER_H
#define CPET_AI_PAINTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "web_tool.h"
#include "ui_render.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AI_PAINTER_PROMPT_MAX  256
#define AI_PAINTER_BODY_MAX    512
#define AI_PAINTER_HEADERS_MAX 384

typedef enum {
    AI_IMG_FMT_UNKNOWN = 0,
    AI_IMG_FMT_BMP     = 1,
    AI_IMG_FMT_JPEG    = 2,
    AI_IMG_FMT_PNG     = 3,
} ai_img_format_t;

typedef struct {
    bool            ok;
    bool            fell_back;                        /**< 是否因缺少登录凭据而自动回退到免登录绘图 */
    char            service_id[WEB_TOOL_ID_MAX];      /**< 实际选中的绘图服务 ID */
    web_tool_kind_t kind;                             /**< 请求模式（GET 直出 / POST JSON 等） */
    char            method[8];                        /**< "GET" 或 "POST" */
    char            url[URL_POLICY_MAX_LEN];          /**< 完整请求 URL（经 url_policy 校验） */
    char            headers_json[AI_PAINTER_HEADERS_MAX]; /**< 保险箱代填的 Header JSON */
    char            body_json[AI_PAINTER_BODY_MAX];   /**< POST JSON 请求体（GET 时为空） */
    char            cat_hint[160];                    /**< 猫对“人”说的状态提示 */
} ai_painter_req_t;

/**
 * @brief RFC 3986 URL 编码（保留字母数字与 `-_.~`，其余字节编码为 `%XX`）。
 */
size_t ai_painter_urlencode(const char* raw, char* out, size_t cap);

/**
 * @brief 根据用户的画画描述、工具注册表与凭据保险箱，组装一次完整的云端绘图请求。
 *
 * 若 `preferred_service` 需要登录但未配置凭据，会自动回退到免登录 `pollinations` 并在 `out->fell_back` 与 `out->cat_hint` 中说明。
 */
bool ai_painter_build_request(const web_tool_registry_t* reg,
                              const web_cred_vault_t* vault,
                              const char* preferred_service,
                              const char* prompt,
                              int width,
                              int height,
                              uint32_t seed,
                              ai_painter_req_t* out);

/**
 * @brief 从云端绘图 POST 响应 JSON 中抽取生成的图片 URL，并强制通过 `url_policy_check` 校验。
 *
 * 兼容主流云端绘图返回结构：
 *   - SiliconFlow: `{"images":[{"url":"https://..."}]}`
 *   - OpenAI / 兼容网关: `{"data":[{"url":"https://..."}]}`
 *   - Replicate / 通用: `{"output":["https://..."]}` 或 `{"url":"https://..."}`
 */
bool ai_painter_extract_image_url(const char* resp_json,
                                  size_t len,
                                  char* out_image_url,
                                  size_t cap);

/** 探测图片字节流的容器格式（BMP / JPEG / PNG） */
ai_img_format_t ai_painter_detect_format(const uint8_t* data, size_t len);

/**
 * @brief 自适应解码任意受支持格式（BMP / 基线 JPEG / 基线 PNG）并缩放到 `dst_w * dst_h` RGB565 像素缓冲。
 *
 * @param data          图片原始字节流
 * @param len           字节流长度
 * @param dst_w,dst_h   目标宽高（像素）
 * @param scratch       供 JPEG/PNG 解码使用的中间工作缓冲（位于 PSRAM）
 * @param scratch_cap   工作缓冲字节容量
 * @param out_rgb565    输出 RGB565 像素缓冲（至少 `dst_w * dst_h` 个 `uint16_t`）
 * @param out_pixel_cap 输出像素缓冲容量（以像素计）
 * @return true 解码成功
 */
bool ai_painter_decode_image(const uint8_t* data, size_t len,
                             int dst_w, int dst_h,
                             uint8_t* scratch, size_t scratch_cap,
                             uint16_t* out_rgb565, size_t out_pixel_cap);

/**
 * @brief 在 410×502 画布上渲染“猫给‘人’画的画”作品相框卡片（含标题栏、RGB565 画作与底部说明）。
 */
bool ai_painter_render_card(ui_render_t* r,
                            const uint16_t* art_rgb565,
                            int art_w, int art_h,
                            const char* prompt_title,
                            const char* cat_caption);

#ifdef __cplusplus
}
#endif

#endif /* CPET_AI_PAINTER_H */
