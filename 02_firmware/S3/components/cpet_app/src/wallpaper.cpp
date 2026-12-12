/**
 * @file wallpaper.cpp
 * @brief 动态壁纸引擎实现（纯定点/查表渲染 + .cwp 解析加载，零内部 DRAM 大静态数组）
 */

#include "wallpaper.h"
#include <string.h>

static_assert(sizeof(cwp_header_t) == WP_CWP_HEADER_BYTES, "cwp_header_t must be 24 bytes");

/* 64 项定点数 sin 表（范围 -127..+127） */
static const int8_t kSin64[64] = {
       0,   12,   25,   37,   49,   60,   71,   81,
      90,   98,  106,  112,  117,  122,  125,  126,
     127,  126,  125,  122,  117,  112,  106,   98,
      90,   81,   71,   60,   49,   37,   25,   12,
       0,  -12,  -25,  -37,  -49,  -60,  -71,  -81,
     -90,  -98, -106, -112, -117, -122, -125, -126,
    -127, -126, -125, -122, -117, -112, -106,  -98,
     -90,  -81,  -71,  -60,  -49,  -37,  -25,  -12
};

static inline int8_t fast_sin(uint32_t idx) { return kSin64[idx & 63u]; }
static inline int8_t fast_cos(uint32_t idx) { return kSin64[(idx + 16u) & 63u]; }

static inline uint16_t rgb565_scaled(uint8_t r, uint8_t g, uint8_t b, uint8_t alpha) {
    if (alpha < 255u) {
        r = (uint8_t)(((uint32_t)r * alpha) >> 8);
        g = (uint8_t)(((uint32_t)g * alpha) >> 8);
        b = (uint8_t)(((uint32_t)b * alpha) >> 8);
    }
    return UI_RGB565(r, g, b);
}

static inline uint16_t scale_rgb565(uint16_t c, uint8_t alpha) {
    if (alpha >= 250u || c == 0u) return c;
    uint32_t r = ((c >> 11) & 0x1Fu) * alpha >> 8;
    uint32_t g = ((c >> 5) & 0x3Fu) * alpha >> 8;
    uint32_t b = (c & 0x1Fu) * alpha >> 8;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static inline uint16_t get_u16_le(const uint8_t* p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t get_u32_le(const uint8_t* p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline void put_px(uint16_t* canvas, int x, int y, uint16_t color) {
    if (x >= 0 && x < UI_W && y >= 0 && y < UI_H) {
        canvas[(size_t)y * UI_W + (size_t)x] = color;
    }
}

static void mark_full_dirty(ui_render_t* r) {
    r->dirty_x0 = 0;
    r->dirty_y0 = 0;
    r->dirty_x1 = UI_W - 1;
    r->dirty_y1 = UI_H - 1;
}

const char* wallpaper_name(uint8_t id) {
    switch (id) {
        case WP_STARFIELD:  return "深空星海";
        case WP_AURORA:     return "暗夜极光";
        case WP_CYBER_GRID: return "赛博网格";
        case WP_PET_BREATH: return "呼吸光环";
        case WP_CUSTOM:     return "TF卡自定义";
        default:            return "深空星海";
    }
}

/* ── .cwp 解析与加载 ─────────────────────────────────────────────────────── */

bool wallpaper_cwp_parse_header(const uint8_t* data, size_t len, cwp_header_t* out) {
    if (!data || len < WP_CWP_HEADER_BYTES || !out) return false;
    if (memcmp(data, "CWP1", 4) != 0) return false;

    cwp_header_t h;
    memset(&h, 0, sizeof(h));
    memcpy(h.magic, data, 4);
    h.version     = data[4];
    h.pixel_fmt   = data[5];
    h.fps         = data[6];
    h.flags       = data[7];
    h.width       = get_u16_le(data + 8);
    h.height      = get_u16_le(data + 10);
    h.offset_x    = get_u16_le(data + 12);
    h.offset_y    = get_u16_le(data + 14);
    h.frame_count = get_u16_le(data + 16);
    memcpy(h.reserved, data + 18, 6);

    if (h.version != WP_CWP_VERSION) return false;
    if (h.pixel_fmt != WP_CWP_FMT_RGB565_LE && h.pixel_fmt != 0u) return false;
    if (h.width == 0 || h.width > UI_W) return false;
    if (h.height == 0 || h.height > UI_H) return false;
    if (h.frame_count == 0) return false;
    if (h.fps == 0 || h.fps > 60) return false;

    const uint64_t total_px = (uint64_t)h.width * (uint64_t)h.height * (uint64_t)h.frame_count;
    const uint64_t total_bytes = total_px * 2ull;
    if (total_bytes == 0 || total_bytes > WP_CUSTOM_MAX_BYTES) return false;

    *out = h;
    return true;
}

void wallpaper_cwp_reset(cwp_anim_t* anim) {
    if (!anim) return;
    memset(anim, 0, sizeof(*anim));
}

bool wallpaper_cwp_load_buffer(cwp_anim_t* anim,
                               const uint8_t* data, size_t len,
                               uint16_t* dst_buf, size_t dst_cap_bytes) {
    if (!anim) return false;
    wallpaper_cwp_reset(anim);
    if (!data || !dst_buf) return false;

    cwp_header_t h;
    if (!wallpaper_cwp_parse_header(data, len, &h)) return false;

    const size_t frame_px = (size_t)h.width * (size_t)h.height;
    const size_t total_bytes = frame_px * (size_t)h.frame_count * 2u;
    if (total_bytes > dst_cap_bytes || total_bytes > WP_CUSTOM_MAX_BYTES) return false;
    if (len < WP_CWP_HEADER_BYTES + total_bytes) return false;

    const uint8_t* src = data + WP_CWP_HEADER_BYTES;
    const size_t total_px = frame_px * (size_t)h.frame_count;
    for (size_t i = 0; i < total_px; ++i) {
        dst_buf[i] = get_u16_le(src + i * 2u);
    }

    anim->valid        = true;
    anim->hdr          = h;
    anim->frames       = dst_buf;
    anim->frame_pixels = frame_px;
    anim->total_bytes  = total_bytes;
    return true;
}

static bool read_exact(cwp_read_fn cb, void* user, uint8_t* dst, size_t need) {
    size_t got = 0;
    while (got < need) {
        int n = cb(user, dst + got, need - got);
        if (n <= 0) return false;
        got += (size_t)n;
    }
    return true;
}

bool wallpaper_cwp_load_stream(cwp_anim_t* anim,
                               cwp_read_fn read_cb, void* user,
                               uint16_t* dst_buf, size_t dst_cap_bytes) {
    if (!anim) return false;
    wallpaper_cwp_reset(anim);
    if (!read_cb || !dst_buf) return false;

    uint8_t hdr_raw[WP_CWP_HEADER_BYTES];
    if (!read_exact(read_cb, user, hdr_raw, sizeof(hdr_raw))) return false;

    cwp_header_t h;
    if (!wallpaper_cwp_parse_header(hdr_raw, sizeof(hdr_raw), &h)) return false;

    const size_t frame_px = (size_t)h.width * (size_t)h.height;
    const size_t total_bytes = frame_px * (size_t)h.frame_count * 2u;
    if (total_bytes > dst_cap_bytes || total_bytes > WP_CUSTOM_MAX_BYTES) return false;

    uint8_t* dst_bytes = (uint8_t*)dst_buf;
    if (!read_exact(read_cb, user, dst_bytes, total_bytes)) return false;

    /* 小端字节转主机 uint16_t（在 ESP32/x86 小端上为原地无损规范化） */
    const size_t total_px = frame_px * (size_t)h.frame_count;
    for (size_t i = 0; i < total_px; ++i) {
        const uint8_t lo = dst_bytes[i * 2u];
        const uint8_t hi = dst_bytes[i * 2u + 1u];
        dst_buf[i] = (uint16_t)((uint16_t)lo | ((uint16_t)hi << 8));
    }

    anim->valid        = true;
    anim->hdr          = h;
    anim->frames       = dst_buf;
    anim->frame_pixels = frame_px;
    anim->total_bytes  = total_bytes;
    return true;
}

/* ── 4 套深底 AMOLED 程序化动态壁纸（纯定点/查表，<2ms/帧） ─────────────── */

static void render_starfield(ui_render_t* r, uint32_t now_ms, uint8_t alpha) {
    uint16_t* c = r->canvas;
    /* 深空暗蓝黑底（极省电） */
    const uint16_t bg_top = rgb565_scaled(2, 4, 14, alpha);
    const uint16_t bg_bot = rgb565_scaled(0, 0, 4, alpha);
    for (int y = 0; y < UI_H; ++y) {
        const uint16_t row_col = (y < UI_H / 2) ? bg_top : bg_bot;
        uint16_t* row = c + (size_t)y * UI_W;
        for (int x = 0; x < UI_W; ++x) row[x] = row_col;
    }

    /* 3 层视差星海（共 96 颗星，确定性哈希无状态数组） */
    for (uint32_t i = 0; i < 96u; ++i) {
        const uint32_t layer = i % 3u; /* 0=远慢 1=中 2=近快 */
        const uint32_t h1 = (i * 2654435761u) ^ 0x5A17C3u;
        const uint32_t h2 = (i * 2246822519u) ^ 0x19B4E7u;
        const uint32_t speed = (layer == 0) ? 12u : ((layer == 1) ? 26u : 46u);
        const int x = (int)((h1 + (now_ms * (layer + 1u)) / 60u) % UI_W);
        const int y = (int)((h2 + (now_ms * speed) / 1000u) % UI_H);

        const int twinkle = (int)fast_sin((now_ms / 45u) + i * 7u);
        const uint8_t base = (uint8_t)(layer == 0 ? 110 : (layer == 1 ? 175 : 230));
        int lum = (int)base + (twinkle / 3);
        if (lum < 40) lum = 40;
        if (lum > 255) lum = 255;

        const uint16_t col = rgb565_scaled((uint8_t)(lum * 3 / 4), (uint8_t)(lum * 7 / 8),
                                           (uint8_t)lum, alpha);
        put_px(c, x, y, col);
        if (layer == 2) {
            const uint16_t dim = rgb565_scaled((uint8_t)(lum / 3), (uint8_t)(lum / 2),
                                               (uint8_t)(lum * 2 / 3), alpha);
            put_px(c, x + 1, y, col);
            put_px(c, x, y + 1, col);
            put_px(c, x + 1, y + 1, dim);
        }
    }
    mark_full_dirty(r);
}

static void render_aurora(ui_render_t* r, uint32_t now_ms, uint8_t alpha) {
    uint16_t* c = r->canvas;
    memset(c, 0, (size_t)UI_W * UI_H * sizeof(uint16_t));

    const uint32_t t1 = now_ms / 55u;
    const uint32_t t2 = now_ms / 85u;

    /* 仅绘制中段极光带（y=90..430），上下保持 AMOLED 纯黑省电 */
    for (int y = 96; y < 430; y += 2) {
        const int wy = (y - 250);
        const int env = 128 - (wy * wy) / 260;
        if (env <= 0) continue;
        const int s_y = fast_sin((uint32_t)(y / 5) + t1);
        uint16_t* row0 = c + (size_t)y * UI_W;
        uint16_t* row1 = c + (size_t)(y + 1) * UI_W;
        for (int x = 0; x < UI_W; x += 2) {
            const int w1 = fast_sin((uint32_t)(x / 7) + t1 + (uint32_t)(s_y / 8));
            const int w2 = fast_cos((uint32_t)(x / 11) - t2 + (uint32_t)(y / 9));
            int v = ((w1 + w2 + 254) * env) >> 9; /* 0..127 */
            if (v < 16) continue;
            if (v > 127) v = 127;
            const uint8_t cr = (uint8_t)((v * (w2 > 0 ? 90 : 28)) >> 7);
            const uint8_t cg = (uint8_t)((v * 220) >> 7);
            const uint8_t cb = (uint8_t)((v * 185) >> 7);
            const uint16_t col = rgb565_scaled(cr, cg, cb, alpha);
            row0[x] = col;
            row0[x + 1] = col;
            row1[x] = col;
            row1[x + 1] = col;
        }
    }
    mark_full_dirty(r);
}

static void render_cyber_grid(ui_render_t* r, uint32_t now_ms, uint8_t alpha) {
    uint16_t* c = r->canvas;
    memset(c, 0, (size_t)UI_W * UI_H * sizeof(uint16_t));

    const int horizon = 230;
    const uint16_t neon_cyan = rgb565_scaled(0, 215, 255, alpha);
    const uint16_t neon_mag  = rgb565_scaled(220, 40, 210, alpha);
    const uint16_t glow_line = rgb565_scaled(60, 180, 240, alpha);

    /* 地平线霓虹光带 */
    for (int dy = -2; dy <= 2; ++dy) {
        const uint16_t col = (dy == 0) ? neon_mag : rgb565_scaled(90, 20, 110, alpha);
        uint16_t* row = c + (size_t)(horizon + dy) * UI_W;
        for (int x = 0; x < UI_W; ++x) row[x] = col;
    }

    /* 透视滚动横线（向下加速滚动） */
    const uint32_t phase = (now_ms / 18u) & 31u;
    for (int i = 0; i < 12; ++i) {
        const int k = i * 32 + (int)phase;
        const int y = horizon + 4 + (k * k) / 520;
        if (y >= UI_H) break;
        const uint16_t col = (y > horizon + 100) ? neon_cyan : glow_line;
        uint16_t* row = c + (size_t)y * UI_W;
        for (int x = 0; x < UI_W; ++x) row[x] = col;
    }

    /* 透视放射纵线（从地平线中点发散） */
    const int cx = UI_W / 2;
    for (int lane = -6; lane <= 6; ++lane) {
        const int x_bot = cx + lane * 68;
        for (int y = horizon + 1; y < UI_H; ++y) {
            const int dy = y - horizon;
            const int x = cx + ((x_bot - cx) * dy) / (UI_H - horizon);
            if (x >= 0 && x < UI_W) {
                c[(size_t)y * UI_W + (size_t)x] = neon_cyan;
            }
        }
    }

    /* 上半部赛博星尘 */
    for (uint32_t i = 0; i < 36u; ++i) {
        const int x = (int)(((i * 977u) + 37u) % UI_W);
        const int y = (int)(((i * 521u) + 19u) % (horizon - 16));
        const uint8_t b = (uint8_t)(120 + (fast_sin(now_ms / 60u + i * 5u) / 2));
        put_px(c, x, y, rgb565_scaled(b, (uint8_t)(b / 2), 240, alpha));
    }
    mark_full_dirty(r);
}

static void render_pet_breath(ui_render_t* r, uint32_t now_ms, uint8_t alpha) {
    uint16_t* c = r->canvas;
    memset(c, 0, (size_t)UI_W * UI_H * sizeof(uint16_t));

    const int cx = UI_W / 2;
    const int cy = 268;
    const int breath = fast_sin(now_ms / 48u); /* -127..127 */
    const int r_base = 82 + (breath * 18) / 127;

    /* 3 层同心呼吸光环（64 点折线/点环，纯定点极快） */
    for (int ring = 0; ring < 3; ++ring) {
        const int rad = r_base + ring * 26;
        const uint8_t intensity = (uint8_t)(230 - ring * 65);
        const uint16_t col = rgb565_scaled((uint8_t)(intensity / 3), intensity,
                                           (uint8_t)(intensity * 9 / 10), alpha);
        for (uint32_t a = 0; a < 64u; ++a) {
            const int px = cx + (fast_cos(a) * rad) / 127;
            const int py = cy + (fast_sin(a) * rad) / 127;
            put_px(c, px, py, col);
            put_px(c, px + 1, py, col);
            put_px(c, px, py + 1, col);
        }
    }

    /* 16 颗轨道脉冲粒子 */
    for (uint32_t i = 0; i < 16u; ++i) {
        const uint32_t ang = (now_ms / 50u + i * 4u) & 63u;
        const int rad = r_base + 14 + (int)((i & 3u) * 20u);
        const int px = cx + (fast_cos(ang) * rad) / 127;
        const int py = cy + (fast_sin(ang) * rad) / 127;
        const uint16_t col = (i & 1u)
            ? rgb565_scaled(120, 255, 220, alpha)
            : rgb565_scaled(255, 160, 230, alpha);
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                put_px(c, px + dx, py + dy, col);
            }
        }
    }
    mark_full_dirty(r);
}

static void render_custom_cwp(ui_render_t* r, const cwp_anim_t* anim,
                              uint32_t now_ms, uint8_t alpha) {
    uint16_t* c = r->canvas;
    const cwp_header_t* h = &anim->hdr;
    const int ox = (h->offset_x == 0xFFFFu) ? ((UI_W - (int)h->width) / 2) : (int)h->offset_x;
    const int oy = (h->offset_y == 0xFFFFu) ? ((UI_H - (int)h->height) / 2) : (int)h->offset_y;

    if (h->width < UI_W || h->height < UI_H || ox != 0 || oy != 0) {
        memset(c, 0, (size_t)UI_W * UI_H * sizeof(uint16_t));
    }

    const uint32_t frame_idx = (uint32_t)(((uint64_t)now_ms * h->fps / 1000ull) % h->frame_count);
    const uint16_t* src = anim->frames + (size_t)frame_idx * anim->frame_pixels;

    for (int y = 0; y < (int)h->height; ++y) {
        const int dy = oy + y;
        if (dy < 0 || dy >= UI_H) continue;
        uint16_t* dst_row = c + (size_t)dy * UI_W;
        const uint16_t* src_row = src + (size_t)y * h->width;
        for (int x = 0; x < (int)h->width; ++x) {
            const int dx = ox + x;
            if (dx < 0 || dx >= UI_W) continue;
            dst_row[dx] = (alpha >= 250u) ? src_row[x] : scale_rgb565(src_row[x], alpha);
        }
    }
    mark_full_dirty(r);
}

void wallpaper_render(ui_render_t* r, uint8_t id, const cwp_anim_t* custom,
                      uint32_t now_ms, uint8_t fade_alpha) {
    if (!r || !r->canvas) return;
    if (fade_alpha == 0u) {
        memset(r->canvas, 0, (size_t)UI_W * UI_H * sizeof(uint16_t));
        mark_full_dirty(r);
        return;
    }

    if (id == WP_CUSTOM) {
        if (custom && custom->valid && custom->frames) {
            render_custom_cwp(r, custom, now_ms, fade_alpha);
            return;
        }
        /* 缺失/损坏时优雅回退到 WP_STARFIELD */
        render_starfield(r, now_ms, fade_alpha);
        return;
    }

    switch (id) {
        case WP_AURORA:     render_aurora(r, now_ms, fade_alpha); break;
        case WP_CYBER_GRID: render_cyber_grid(r, now_ms, fade_alpha); break;
        case WP_PET_BREATH: render_pet_breath(r, now_ms, fade_alpha); break;
        case WP_STARFIELD:
        default:            render_starfield(r, now_ms, fade_alpha); break;
    }
}
