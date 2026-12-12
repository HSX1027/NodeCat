/**
 * @file test_wallpaper.cpp
 * @brief 宿主单测：4 套内置动态壁纸渲染 + .cwp 24B 头部解析/流加载/3MB 上限守卫/损坏优雅回退
 */

#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
#include "wallpaper.h"
#include "ui_render.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { ++g_pass; } \
    else { ++g_fail; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static void put16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static std::vector<uint8_t> make_cwp(uint16_t w, uint16_t h, uint16_t frames, uint16_t fps,
                                     uint16_t ox, uint16_t oy, const std::vector<uint16_t>& frame_colors) {
    std::vector<uint8_t> buf(WP_CWP_HEADER_BYTES + (size_t)w * h * frames * 2u, 0);
    memcpy(buf.data(), "CWP1", 4);
    buf[4] = WP_CWP_VERSION;
    buf[5] = WP_CWP_FMT_RGB565_LE;
    buf[6] = (uint8_t)fps;
    buf[7] = 1; /* loop */
    put16(buf.data() + 8, w);
    put16(buf.data() + 10, h);
    put16(buf.data() + 12, ox);
    put16(buf.data() + 14, oy);
    put16(buf.data() + 16, frames);
    size_t pos = WP_CWP_HEADER_BYTES;
    for (uint16_t f = 0; f < frames; ++f) {
        const uint16_t col = frame_colors[f % frame_colors.size()];
        for (size_t i = 0; i < (size_t)w * h; ++i) {
            put16(buf.data() + pos, col);
            pos += 2;
        }
    }
    return buf;
}

struct MemStream {
    const uint8_t* data;
    size_t len;
    size_t off;
};

static int mem_read(void* user, uint8_t* dst, size_t len) {
    MemStream* ms = (MemStream*)user;
    if (ms->off >= ms->len) return 0;
    size_t n = ms->len - ms->off;
    if (n > len) n = len;
    if (n > 17) n = 17; /* 故意分小片测试 read_exact */
    memcpy(dst, ms->data + ms->off, n);
    ms->off += n;
    return (int)n;
}

static size_t count_nonzero(const std::vector<uint16_t>& c) {
    size_t n = 0;
    for (uint16_t v : c) if (v != 0) ++n;
    return n;
}

int main(void) {
    printf("=== test_wallpaper 单元测试 ===\n");

    std::vector<uint16_t> canvas(UI_W * UI_H, 0);
    ui_render_t r;
    CHECK(ui_render_init(&r, canvas.data(), canvas.size()) == 0, "画布初始化成功");

    /* 1. 内置 4 套程序化壁纸均可渲染出非空像素且随时间变化 */
    for (uint8_t id = 0; id < 4; ++id) {
        std::vector<uint16_t> snap0(UI_W * UI_H, 0);
        wallpaper_render(&r, id, nullptr, 100, 255);
        CHECK(count_nonzero(canvas) > 50, "内置壁纸渲染出有效星尘/极光/网格/光环像素");
        snap0 = canvas;

        wallpaper_render(&r, id, nullptr, 860, 255);
        CHECK(canvas != snap0, "内置壁纸随 now_ms 产生动态变化");
    }

    /* 2. fade_alpha = 0 渲染纯黑 */
    {
        wallpaper_render(&r, WP_STARFIELD, nullptr, 100, 0);
        CHECK(count_nonzero(canvas) == 0, "fade_alpha=0 输出纯黑");
    }

    /* 3. .cwp 头解析合法与非法拦截（含 3MB 硬上限） */
    {
        auto raw = make_cwp(16, 16, 2, 10, 0xFFFF, 0xFFFF, {0xF800, 0x07E0});
        cwp_header_t h;
        CHECK(wallpaper_cwp_parse_header(raw.data(), raw.size(), &h), "合法 CWP 头解析成功");
        CHECK(h.width == 16 && h.height == 16 && h.frame_count == 2 && h.fps == 10, "头字段准确");

        /* 超 3MB 硬上限拦截：410 * 502 * 2 * 10 = 4,116,400 > 3MB */
        std::vector<uint8_t> big(WP_CWP_HEADER_BYTES, 0);
        memcpy(big.data(), "CWP1", 4);
        big[4] = 1; big[5] = 1; big[6] = 20; big[7] = 1;
        put16(big.data() + 8, 410);
        put16(big.data() + 10, 502);
        put16(big.data() + 16, 10);
        CHECK(!wallpaper_cwp_parse_header(big.data(), big.size(), &h), "超 3MB 上限的 CWP 拒绝");

        /* 坏 magic 拒绝 */
        auto bad = raw;
        bad[0] = 'X';
        CHECK(!wallpaper_cwp_parse_header(bad.data(), bad.size(), &h), "坏 magic 拒绝");
    }

    /* 4. 流式加载 .cwp + 按 fps 切换帧 + 居中黑底 blit */
    {
        auto raw = make_cwp(10, 10, 2, 10, 0xFFFF, 0xFFFF, {0xF800, 0x001F});
        std::vector<uint16_t> dst(10 * 10 * 2, 0);
        cwp_anim_t anim;
        MemStream ms = {raw.data(), raw.size(), 0};
        CHECK(wallpaper_cwp_load_stream(&anim, mem_read, &ms, dst.data(), dst.size() * 2u),
              "分片流式加载 .cwp 成功");
        CHECK(anim.valid && anim.frame_pixels == 100, "anim 状态有效");

        /* t=0ms -> 第 0 帧 (0xF800) */
        wallpaper_render(&r, WP_CUSTOM, &anim, 0, 255);
        const int cx = UI_W / 2, cy = UI_H / 2;
        CHECK(canvas[(size_t)cy * UI_W + (size_t)cx] == 0xF800, "居中像素为第 0 帧红色");
        CHECK(canvas[0] == 0x0000, "居中区域外为纯黑底");

        /* t=100ms (10fps) -> 第 1 帧 (0x001F) */
        wallpaper_render(&r, WP_CUSTOM, &anim, 100, 255);
        CHECK(canvas[(size_t)cy * UI_W + (size_t)cx] == 0x001F, "t=100ms 切到第 1 帧蓝色");
    }

    /* 5. WP_CUSTOM 缺失/损坏时优雅回退到 WP_STARFIELD 绝不崩溃 */
    {
        cwp_anim_t invalid_anim;
        wallpaper_cwp_reset(&invalid_anim);
        wallpaper_render(&r, WP_CUSTOM, &invalid_anim, 200, 255);
        CHECK(count_nonzero(canvas) > 50, "无效 custom_wp 自动回退 WP_STARFIELD 正常绘制");
        wallpaper_render(&r, WP_CUSTOM, nullptr, 200, 255);
        CHECK(count_nonzero(canvas) > 50, "NULL custom_wp 自动回退 WP_STARFIELD 正常绘制");
    }

    printf("========================================\n");
    printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
    printf("========================================\n");
    return g_fail == 0 ? 0 : 1;
}
