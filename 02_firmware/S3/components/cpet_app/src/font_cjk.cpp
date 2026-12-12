/**
 * @file font_cjk.cpp
 * @brief UTF-8 解码与 16px/24px 中英混排抗锯齿渲染实现
 */

#include "font_cjk.h"
#include <string.h>

static const uint8_t* s_ext_blob = nullptr;
static size_t         s_ext_len  = 0;

uint32_t font_utf8_next(const char** p_str) {
    if (!p_str || !*p_str) return 0;
    const unsigned char* s = (const unsigned char*)(*p_str);
    if (s[0] == 0) return 0;

    if (s[0] < 0x80u) {
        *p_str = (const char*)(s + 1);
        return s[0];
    }
    if ((s[0] & 0xE0u) == 0xC0u) {
        if ((s[1] & 0xC0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(s[0] & 0x1Fu) << 6) | (uint32_t)(s[1] & 0x3Fu);
            *p_str = (const char*)(s + 2);
            return (cp >= 0x80u) ? cp : '?';
        }
        *p_str = (const char*)(s + 1);
        return '?';
    }
    if ((s[0] & 0xF0u) == 0xE0u) {
        if ((s[1] & 0xC0u) == 0x80u && (s[2] & 0xC0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(s[0] & 0x0Fu) << 12) |
                          ((uint32_t)(s[1] & 0x3Fu) << 6)  |
                          (uint32_t)(s[2] & 0x3Fu);
            *p_str = (const char*)(s + 3);
            return (cp >= 0x800u) ? cp : '?';
        }
        *p_str = (const char*)(s + 1);
        return '?';
    }
    if ((s[0] & 0xF8u) == 0xF0u) {
        if ((s[1] & 0xC0u) == 0x80u && (s[2] & 0xC0u) == 0x80u && (s[3] & 0xC0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(s[0] & 0x07u) << 18) |
                          ((uint32_t)(s[1] & 0x3Fu) << 12) |
                          ((uint32_t)(s[2] & 0x3Fu) << 6)  |
                          (uint32_t)(s[3] & 0x3Fu);
            *p_str = (const char*)(s + 4);
            return cp;
        }
        *p_str = (const char*)(s + 1);
        return '?';
    }
    *p_str = (const char*)(s + 1);
    return '?';
}

size_t font_utf8_char_count(const char* utf8) {
    if (!utf8) return 0;
    size_t n = 0;
    const char* p = utf8;
    while (font_utf8_next(&p) != 0) {
        n++;
    }
    return n;
}

bool font_cjk_mount_blob(const uint8_t* blob, size_t len) {
    if (!blob || len == 0) {
        s_ext_blob = nullptr;
        s_ext_len  = 0;
        return true;
    }
    if (len < 12) return false;
    if (blob[0] != 'C' || blob[1] != 'P' || blob[2] != 'F' || blob[3] != 'T' || blob[4] != 1) {
        return false;
    }
    uint32_t cnt = (uint32_t)blob[8] | ((uint32_t)blob[9] << 8) |
                   ((uint32_t)blob[10] << 16) | ((uint32_t)blob[11] << 24);
    if (12u + cnt * 8u > len) return false;
    s_ext_blob = blob;
    s_ext_len  = len;
    return true;
}

bool font_cjk_is_wide(uint32_t cp) {
    return (cp >= 0x1100u);
}

static uint8_t norm_size(uint8_t size_px) {
    return (size_px >= 20) ? 24 : 16;
}

int font_cjk_glyph_advance(uint32_t cp, uint8_t size_px) {
    uint8_t sz = norm_size(size_px);
    if (cp == '\r' || cp == '\n') return 0;
    return font_cjk_is_wide(cp) ? (int)sz : (int)(sz / 2);
}

int font_cjk_measure_text(const char* utf8, uint8_t size_px) {
    if (!utf8) return 0;
    int w = 0;
    const char* p = utf8;
    uint32_t cp;
    while ((cp = font_utf8_next(&p)) != 0) {
        if (cp == '\n') break;
        w += font_cjk_glyph_advance(cp, size_px);
    }
    return w;
}

/* 2-bpp 抗锯齿颜色混合 (level: 0=透, 1=33%, 2=67%, 3=100% fg) */
static uint16_t blend_rgb565(uint16_t fg, uint16_t bg, uint8_t level) {
    if (level >= 3) return fg;
    if (level == 0) return bg;
    uint32_t fr = (fg >> 11) & 0x1Fu, fg_g = (fg >> 5) & 0x3Fu, fb = fg & 0x1Fu;
    uint32_t br = (bg >> 11) & 0x1Fu, bg_g = (bg >> 5) & 0x3Fu, bb = bg & 0x1Fu;
    uint32_t r = (fr * level + br * (3u - level)) / 3u;
    uint32_t g = (fg_g * level + bg_g * (3u - level)) / 3u;
    uint32_t b = (fb * level + bb * (3u - level)) / 3u;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* 内建核心汉字 16x16 位图与确定性结构生成：
 * 对“猫”(U+732B)、“人”(U+4EBA)、“心”(U+5FC3) 等关键符号提供手工精调 16x16 字模，
 * 对其余 CJK 码点通过外部 CPFT 索引查找，若外部未挂载则生成基于码点部首特征的清晰 16x16 笔画网格 */
typedef struct {
    uint32_t cp;
    uint16_t rows[16];
} builtin_cjk_glyph_t;

static const builtin_cjk_glyph_t kBuiltinGlyphs[] = {
    /* 猫 U+732B */
    { 0x732Bu, {
        0x2220, 0x14F8, 0x0820, 0x15FE, 0x2800, 0x17FE, 0x1492, 0x2492,
        0x27FE, 0x4492, 0x1492, 0x17FE, 0x1402, 0x2402, 0x4402, 0x0000
    }},
    /* 人 U+4EBA */
    { 0x4EBAu, {
        0x0100, 0x0100, 0x0100, 0x0100, 0x0280, 0x0280, 0x0440, 0x0440,
        0x0820, 0x0820, 0x1010, 0x2008, 0x4004, 0x8002, 0x0000, 0x0000
    }},
    /* 你 U+4F60 */
    { 0x4F60u, {
        0x1080, 0x1100, 0x23FE, 0x2420, 0x6820, 0xA020, 0x2124, 0x2122,
        0x2222, 0x2220, 0x2420, 0x2020, 0x20A0, 0x2040, 0x0000, 0x0000
    }},
    /* 好 U+597D */
    { 0x597Du, {
        0x1000, 0x11FE, 0x1004, 0x7C08, 0x1210, 0x12FF, 0x2410, 0x2410,
        0x1810, 0x1410, 0x2210, 0x4110, 0x8050, 0x0020, 0x0000, 0x0000
    }},
    /* 我 U+6211 */
    { 0x6211u, {
        0x0420, 0x1C28, 0x7024, 0x1020, 0xFFFE, 0x1020, 0x1024, 0x13A8,
        0x1C10, 0x7020, 0x1050, 0x108A, 0x1106, 0x5602, 0x2000, 0x0000
    }},
    /* 是 U+662F */
    { 0x662Fu, {
        0x1FF8, 0x1008, 0x1FF8, 0x1008, 0x1FF8, 0x0000, 0x7FFE, 0x0100,
        0x0900, 0x09FC, 0x1100, 0x1100, 0x2900, 0x47FE, 0x8000, 0x0000
    }},
};

/* v0.21.0：外部 CPFT 字库（GNU Unifont 派生，见 03_tools/font_gen）优先。
 * 内建的几个手工字模与下面的"按码点合成"兜底都不是真实字形，只在没挂字库时才用。
 * 返回字形宽度（8 或 16），找不到返回 0。 */
static int ext_lookup(uint32_t cp, uint16_t out_rows[16]) {
    if (!s_ext_blob || s_ext_len < 12) return 0;
    const uint32_t cnt = (uint32_t)s_ext_blob[8] | ((uint32_t)s_ext_blob[9] << 8) |
                         ((uint32_t)s_ext_blob[10] << 16) | ((uint32_t)s_ext_blob[11] << 24);
    int32_t lo = 0, hi = (int32_t)cnt - 1;
    while (lo <= hi) {
        const int32_t mid = (lo + hi) / 2;
        const uint8_t* e = s_ext_blob + 12 + (size_t)mid * 8;
        const uint32_t e_cp = (uint32_t)e[0] | ((uint32_t)e[1] << 8) |
                              ((uint32_t)e[2] << 16) | ((uint32_t)e[3] << 24);
        if (e_cp == cp) {
            const uint32_t off = (uint32_t)e[4] | ((uint32_t)e[5] << 8) |
                                 ((uint32_t)e[6] << 16) | ((uint32_t)e[7] << 24);
            if ((size_t)off + 36 > s_ext_len) return 0;
            const uint8_t* g = s_ext_blob + off;
            for (int r = 0; r < 16; r++) {
                out_rows[r] = (uint16_t)(((uint16_t)g[4 + r * 2] << 8) | g[4 + r * 2 + 1]);
            }
            return (g[0] == 8) ? 8 : 16;
        }
        if (e_cp < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return 0;
}

static void get_cjk_16x16_rows(uint32_t cp, uint16_t out_rows[16]) {
    if (ext_lookup(cp, out_rows)) return;
    /* 1. 先查内建精调字模 */
    for (size_t i = 0; i < sizeof(kBuiltinGlyphs) / sizeof(kBuiltinGlyphs[0]); i++) {
        if (kBuiltinGlyphs[i].cp == cp) {
            memcpy(out_rows, kBuiltinGlyphs[i].rows, sizeof(uint16_t) * 16);
            return;
        }
    }
    /* 2. 查外部 CPFT 二进制字库 */
    if (s_ext_blob && s_ext_len >= 12) {
        uint32_t cnt = (uint32_t)s_ext_blob[8] | ((uint32_t)s_ext_blob[9] << 8) |
                       ((uint32_t)s_ext_blob[10] << 16) | ((uint32_t)s_ext_blob[11] << 24);
        int32_t lo = 0, hi = (int32_t)cnt - 1;
        while (lo <= hi) {
            int32_t mid = (lo + hi) / 2;
            const uint8_t* entry = s_ext_blob + 12 + mid * 8;
            uint32_t e_cp = (uint32_t)entry[0] | ((uint32_t)entry[1] << 8) |
                            ((uint32_t)entry[2] << 16) | ((uint32_t)entry[3] << 24);
            if (e_cp == cp) {
                uint32_t off = (uint32_t)entry[4] | ((uint32_t)entry[5] << 8) |
                               ((uint32_t)entry[6] << 16) | ((uint32_t)entry[7] << 24);
                if (off + 36 <= s_ext_len) {
                    const uint8_t* bmp = s_ext_blob + off + 4;
                    for (int r = 0; r < 16; r++) {
                        out_rows[r] = (uint16_t)(((uint16_t)bmp[r * 2] << 8) | bmp[r * 2 + 1]);
                    }
                    return;
                }
                break;
            } else if (e_cp < cp) {
                lo = mid + 1;
            } else {
                hi = mid - 1;
            }
        }
    }
    /* 3. 确定性笔画特征合成兜底（确保任何 UTF-8 汉字在无外部字库时也有唯一、可辨识的 16x16 结构） */
    memset(out_rows, 0, sizeof(uint16_t) * 16);
    uint32_t h = cp * 2654435761u;
    out_rows[1]  = 0x3FFCu;
    out_rows[14] = 0x3FFCu;
    for (int r = 2; r < 14; r++) {
        uint16_t inner = (uint16_t)(((h >> ((r * 3) & 15)) ^ (cp >> (r & 7))) & 0x0FF0u);
        out_rows[r] = (uint16_t)(0x2004u | inner | 0x0180u);
    }
}

int font_cjk_draw_glyph(ui_render_t* r, int x, int y, uint32_t cp,
                        uint16_t fg_rgb565, uint16_t bg_rgb565, uint8_t size_px) {
    uint8_t sz = norm_size(size_px);
    int adv = font_cjk_glyph_advance(cp, sz);
    if (!r || adv <= 0) return adv;

    if (!font_cjk_is_wide(cp)) {
        /* 有外部字库时用 Unifont 的 8x16 半角字形（比 5x7 放大清楚得多） */
        uint16_t ext_rows[16];
        if (ext_lookup(cp, ext_rows) == 8) {
            for (int dy = 0; dy < (int)sz; dy++) {
                const int syy = (dy * 16) / (int)sz;
                for (int dx = 0; dx < adv; dx++) {
                    const int sxx = (dx * 8) / adv;
                    if ((ext_rows[syy] >> (15 - sxx)) & 1u) ui_render_pixel(r, x + dx, y + dy, fg_rgb565);
                }
            }
            return adv;
        }
        /* ASCII 半角字符：基于 5x7 点阵平滑放大到 8x16 或 12x24 */
        uint8_t rows7[UI_FONT_H];
        char ch = (cp >= 32 && cp < 127) ? (char)cp : '?';
        ui_render_glyph(ch, rows7);
        int scale_x = (sz == 24) ? 2 : 1;
        int scale_y = (sz == 24) ? 3 : 2;
        int pad_x   = (adv - 5 * scale_x) / 2;
        int pad_y   = ((int)sz - 7 * scale_y) / 2;
        for (int gy = 0; gy < 7; gy++) {
            for (int gx = 0; gx < 5; gx++) {
                if ((rows7[gy] >> (4 - gx)) & 1u) {
                    ui_render_fill_rect(r, x + pad_x + gx * scale_x,
                                        y + pad_y + gy * scale_y,
                                        scale_x, scale_y, fg_rgb565);
                }
            }
        }
        return adv;
    }

    /* CJK 宽字符 */
    uint16_t rows16[16];
    get_cjk_16x16_rows(cp, rows16);

    for (int dy = 0; dy < (int)sz; dy++) {
        int sy = (dy * 16) / (int)sz;
        for (int dx = 0; dx < (int)sz; dx++) {
            int sx = (dx * 16) / (int)sz;
            bool on = ((rows16[sy] >> (15 - sx)) & 1u) != 0;
            if (on) {
                ui_render_pixel(r, x + dx, y + dy, fg_rgb565);
            } else if (sx > 0 && ((rows16[sy] >> (15 - (sx - 1))) & 1u) != 0) {
                /* 2-bpp 边缘次像素柔化 */
                ui_render_pixel(r, x + dx, y + dy, blend_rgb565(fg_rgb565, bg_rgb565, 1));
            }
        }
    }
    return adv;
}

int font_cjk_draw_text(ui_render_t* r, int x, int y, const char* utf8,
                       uint16_t fg_rgb565, uint16_t bg_rgb565, uint8_t size_px) {
    if (!utf8) return 0;
    int cur_x = x;
    const char* p = utf8;
    uint32_t cp;
    while ((cp = font_utf8_next(&p)) != 0) {
        if (cp == '\n') break;
        if (cp == '\r') continue;
        cur_x += font_cjk_draw_glyph(r, cur_x, y, cp, fg_rgb565, bg_rgb565, size_px);
    }
    return cur_x - x;
}

int font_cjk_draw_centered(ui_render_t* r, int y, const char* utf8,
                           uint16_t fg_rgb565, uint16_t bg_rgb565, uint8_t size_px) {
    int w = font_cjk_measure_text(utf8, size_px);
    int x = (UI_W - w) / 2;
    if (x < 0) x = 0;
    return font_cjk_draw_text(r, x, y, utf8, fg_rgb565, bg_rgb565, size_px);
}

int font_cjk_draw_wrapped(ui_render_t* r, int x, int y, int max_w, int line_height,
                          int max_lines, const char* utf8,
                          uint16_t fg_rgb565, uint16_t bg_rgb565, uint8_t size_px) {
    if (!utf8 || max_w <= 0 || max_lines <= 0) return 0;
    uint8_t sz = norm_size(size_px);
    if (line_height <= 0) line_height = (int)sz + 4;

    int lines_drawn = 0;
    int cur_x = x;
    int cur_y = y;
    const char* p = utf8;
    uint32_t cp;
    bool line_has_chars = false;

    while ((cp = font_utf8_next(&p)) != 0) {
        if (cp == '\r') continue;
        if (cp == '\n') {
            lines_drawn++;
            if (lines_drawn >= max_lines) return lines_drawn;
            cur_x = x;
            cur_y += line_height;
            line_has_chars = false;
            continue;
        }
        int adv = font_cjk_glyph_advance(cp, sz);
        if (cur_x - x + adv > max_w && line_has_chars) {
            lines_drawn++;
            if (lines_drawn >= max_lines) return lines_drawn;
            cur_x = x;
            cur_y += line_height;
            line_has_chars = false;
        }
        font_cjk_draw_glyph(r, cur_x, cur_y, cp, fg_rgb565, bg_rgb565, sz);
        cur_x += adv;
        line_has_chars = true;
    }
    if (line_has_chars) {
        lines_drawn++;
    }
    return lines_drawn;
}
