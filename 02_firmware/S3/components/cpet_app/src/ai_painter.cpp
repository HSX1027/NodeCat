/**
 * @file ai_painter.cpp
 * @brief 云端 AI 绘图请求组装、多源 JSON 图片 URL 抽取、三格式自适应缩放解码与画布卡片渲染实现（v0.16.0）
 */

#include "ai_painter.h"
#include "image_bmp.h"
#include "image_jpeg.h"
#include "image_png.h"
#include "font_cjk.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

size_t ai_painter_urlencode(const char* raw, char* out, size_t cap) {
    if (!out || cap == 0) return 0;
    out[0] = '\0';
    if (!raw) return 0;

    static const char kHex[] = "0123456789ABCDEF";
    size_t w = 0;
    for (size_t i = 0; raw[i] != '\0'; i++) {
        unsigned char c = (unsigned char)raw[i];
        bool safe = ((c >= 'A' && c <= 'Z') ||
                     (c >= 'a' && c <= 'z') ||
                     (c >= '0' && c <= '9') ||
                     c == '-' || c == '_' || c == '.' || c == '~');
        if (safe) {
            if (w + 1 >= cap) break;
            out[w++] = (char)c;
        } else {
            if (w + 3 >= cap) break;
            out[w++] = '%';
            out[w++] = kHex[(c >> 4) & 0x0F];
            out[w++] = kHex[c & 0x0F];
        }
    }
    out[w] = '\0';
    return w;
}

static void expand_url_template(const char* tpl,
                                const char* encoded_prompt,
                                int width,
                                int height,
                                uint32_t seed,
                                char* out,
                                size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!tpl) return;

    char w_str[16], h_str[16], s_str[20];
    snprintf(w_str, sizeof(w_str), "%d", width > 0 ? width : 360);
    snprintf(h_str, sizeof(h_str), "%d", height > 0 ? height : 360);
    snprintf(s_str, sizeof(s_str), "%u", (unsigned)seed);

    size_t r = 0, w = 0;
    while (tpl[r] != '\0' && w + 1 < cap) {
        if (strncmp(tpl + r, "{prompt}", 8) == 0 || strncmp(tpl + r, "{query}", 7) == 0) {
            size_t skip = (tpl[r + 1] == 'p') ? 8 : 7;
            size_t plen = encoded_prompt ? strlen(encoded_prompt) : 0;
            if (w + plen >= cap) plen = (cap - 1) - w;
            if (plen > 0) memcpy(out + w, encoded_prompt, plen);
            w += plen;
            r += skip;
        } else if (strncmp(tpl + r, "{w}", 3) == 0) {
            size_t len = strlen(w_str);
            if (w + len < cap) { memcpy(out + w, w_str, len); w += len; }
            r += 3;
        } else if (strncmp(tpl + r, "{h}", 3) == 0) {
            size_t len = strlen(h_str);
            if (w + len < cap) { memcpy(out + w, h_str, len); w += len; }
            r += 3;
        } else if (strncmp(tpl + r, "{seed}", 6) == 0) {
            size_t len = strlen(s_str);
            if (w + len < cap) { memcpy(out + w, s_str, len); w += len; }
            r += 6;
        } else {
            out[w++] = tpl[r++];
        }
    }
    out[w] = '\0';
}

bool ai_painter_build_request(const web_tool_registry_t* reg,
                              const web_cred_vault_t* vault,
                              const char* preferred_service,
                              const char* prompt,
                              int width,
                              int height,
                              uint32_t seed,
                              ai_painter_req_t* out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!reg || !prompt || prompt[0] == '\0') return false;

    const web_tool_def_t* tool = web_tool_select_painter(reg, vault, preferred_service,
                                                         &out->fell_back,
                                                         out->cat_hint, sizeof(out->cat_hint));
    if (!tool) return false;

    snprintf(out->service_id, sizeof(out->service_id), "%s", tool->service_id);
    out->kind = tool->kind;

    int w = (width > 0) ? width : 360;
    int h = (height > 0) ? height : 360;

    if (tool->kind == WEB_TOOL_KIND_PAINTER_GET || tool->kind == WEB_TOOL_KIND_REST_GET) {
        snprintf(out->method, sizeof(out->method), "GET");
        char enc_prompt[512];
        ai_painter_urlencode(prompt, enc_prompt, sizeof(enc_prompt));
        expand_url_template(tool->url_template, enc_prompt, w, h, seed,
                            out->url, sizeof(out->url));
        out->body_json[0] = '\0';
    } else {
        snprintf(out->method, sizeof(out->method), "POST");
        snprintf(out->url, sizeof(out->url), "%s", tool->url_template);

        JsonDocument bdoc;
        if (tool->default_model[0] != '\0') {
            bdoc["model"] = tool->default_model;
        }
        bdoc["prompt"] = prompt;
        if (tool->kind == WEB_TOOL_KIND_PAINTER_POST_JSON) {
            char size_str[32];
            snprintf(size_str, sizeof(size_str), "%dx%d", w, h);
            if (strcmp(tool->service_id, "siliconflow") == 0) {
                bdoc["image_size"] = size_str;
                bdoc["seed"]       = seed;
            } else {
                bdoc["size"] = size_str;
                bdoc["n"]    = 1;
            }
        }
        serializeJson(bdoc, out->body_json, sizeof(out->body_json));
    }

    web_tool_status_t hs = web_vault_inject_headers(vault, tool->service_id,
                                                    out->url,
                                                    out->headers_json,
                                                    sizeof(out->headers_json));
    if (hs != WEB_TOOL_OK) {
        return false;
    }

    out->ok = true;
    return true;
}

bool ai_painter_extract_image_url(const char* resp_json,
                                  size_t len,
                                  char* out_image_url,
                                  size_t cap) {
    if (!out_image_url || cap == 0) return false;
    out_image_url[0] = '\0';
    if (!resp_json || len == 0) return false;

    JsonDocument doc;
    if (deserializeJson(doc, resp_json, len) != DeserializationError::Ok) {
        return false;
    }

    const char* cand = NULL;
    if (doc["images"].is<JsonArrayConst>() && doc["images"].size() > 0) {
        JsonVariantConst first = doc["images"][0];
        if (first.is<JsonObjectConst>()) {
            cand = first["url"] | (const char*)NULL;
        } else if (first.is<const char*>()) {
            cand = first.as<const char*>();
        }
    }
    if (!cand && doc["data"].is<JsonArrayConst>() && doc["data"].size() > 0) {
        cand = doc["data"][0]["url"] | (const char*)NULL;
    }
    if (!cand && doc["output"].is<JsonArrayConst>() && doc["output"].size() > 0) {
        cand = doc["output"][0] | (const char*)NULL;
    }
    if (!cand && doc["url"].is<const char*>()) {
        cand = doc["url"].as<const char*>();
    }
    if (!cand || cand[0] == '\0') return false;

    /* 抽出的图片 CDN 地址同样必须通过 url_policy 安全校验（防 SSRF 跳板） */
    char host[URL_POLICY_MAX_HOST] = {0};
    if (url_policy_check(cand, NULL, 0, host, sizeof(host)) != URL_OK) {
        return false;
    }

    snprintf(out_image_url, cap, "%s", cand);
    return true;
}

ai_img_format_t ai_painter_detect_format(const uint8_t* data, size_t len) {
    if (!data || len < 4) return AI_IMG_FMT_UNKNOWN;
    if (data[0] == 0xFF && data[1] == 0xD8) return AI_IMG_FMT_JPEG;
    if (len >= 8 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') {
        return AI_IMG_FMT_PNG;
    }
    if (data[0] == 'B' && data[1] == 'M') return AI_IMG_FMT_BMP;
    return AI_IMG_FMT_UNKNOWN;
}

bool ai_painter_decode_image(const uint8_t* data, size_t len,
                             int dst_w, int dst_h,
                             uint8_t* scratch, size_t scratch_cap,
                             uint16_t* out_rgb565, size_t out_pixel_cap) {
    if (!data || len < 16 || dst_w <= 0 || dst_h <= 0 || !out_rgb565) return false;
    if (out_pixel_cap < (size_t)(dst_w * dst_h)) return false;

    ai_img_format_t fmt = ai_painter_detect_format(data, len);
    if (fmt == AI_IMG_FMT_BMP) {
        img_bmp_info_t binfo;
        return img_bmp_decode_scaled(data, len, dst_w, dst_h,
                                     out_rgb565, out_pixel_cap, &binfo) == IMG_BMP_OK;
    }
    if (fmt == AI_IMG_FMT_JPEG) {
        if (!scratch || scratch_cap == 0) return false;
        img_jpeg_info_t jinfo;
        return img_jpeg_decode_scaled(data, len, dst_w, dst_h,
                                      scratch, scratch_cap,
                                      out_rgb565, out_pixel_cap, &jinfo) == IMG_JPEG_OK;
    }
    if (fmt == AI_IMG_FMT_PNG) {
        if (!scratch || scratch_cap == 0) return false;
        img_png_info_t pinfo;
        return img_png_decode_scaled(data, len, dst_w, dst_h,
                                     scratch, scratch_cap,
                                     out_rgb565, out_pixel_cap, &pinfo) == IMG_PNG_OK;
    }
    return false;
}

bool ai_painter_render_card(ui_render_t* r,
                            const uint16_t* art_rgb565,
                            int art_w, int art_h,
                            const char* prompt_title,
                            const char* cat_caption) {
    if (!r || !art_rgb565 || art_w <= 0 || art_h <= 0) return false;

    /* 1. 绘制画廊深色背景与顶部标题条 */
    ui_render_fill_rect(r, 12, 40, UI_W - 24, UI_H - 56, 0x1082);
    ui_render_fill_rect(r, 16, 44, UI_W - 32, 28, 0x2124);
    font_cjk_draw_text(r, 24, 50,
                       (prompt_title && prompt_title[0]) ? prompt_title : "猫的云端画板",
                       0xFFE0, 0x2124, 16);

    /* 2. 居中贴上 AI 画作位图 */
    int box_x = (UI_W - art_w) / 2;
    int box_y = 80;
    if (box_x < 16) box_x = 16;
    ui_render_fill_rect(r, box_x - 2, box_y - 2, art_w + 4, art_h + 4, 0xFFFF);
    int written = ui_render_bitmap(r, art_rgb565, art_w, art_h, (size_t)art_w,
                                   box_x, box_y, art_w, art_h, UI_TRANSPARENT_NONE);
    if (written <= 0) return false;

    /* 3. 底部猫味评语栏 */
    int cap_y = box_y + art_h + 12;
    if (cap_y + 24 < UI_H) {
        font_cjk_draw_wrapped(r, 24, cap_y, UI_W - 48, 20, 2,
                              (cat_caption && cat_caption[0]) ? cat_caption : "人，快看猫刚画好的画！",
                              0x07FF, 0x1082, 16);
    }
    return true;
}
