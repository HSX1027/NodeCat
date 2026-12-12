#ifndef CPET_WALLPAPER_H
#define CPET_WALLPAPER_H

/**
 * @file wallpaper.h
 * @brief 动态壁纸引擎（内置 4 套深底 AMOLED 程序化动效 + TF 卡 .cwp 自定义壁纸包）
 *
 * 内存红线：
 *   - 零内部 DRAM 大静态数组；
 *   - 自定义 .cwp 帧缓冲由调用方提供（设备侧放 PSRAM），硬上限 3 MB；
 *   - 缺失/损坏/超限时优雅回退到 WP_STARFIELD，绝不崩溃。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui_render.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WP_CWP_HEADER_BYTES   24u
#define WP_CWP_VERSION        1u
#define WP_CWP_FMT_RGB565_LE  1u   /* 与 cyberpet_wallpaper_studio.html 对齐（同时兼容 0） */
#define WP_CWP_FMT_RGB565     WP_CWP_FMT_RGB565_LE
#define WP_CUSTOM_MAX_BYTES   (3u * 1024u * 1024u)

typedef enum {
    WP_STARFIELD  = 0,  /* 深空多层视差星海 */
    WP_AURORA     = 1,  /* 暗夜呼吸极光波纹 */
    WP_CYBER_GRID = 2,  /* 赛博霓虹透视滚动网格 */
    WP_PET_BREATH = 3,  /* 电子宠物呼吸光环粒子 */
    WP_CUSTOM     = 4,  /* TF 卡 .cwp 自定义壁纸 */
    WP_COUNT      = 5
} wallpaper_id_t;

/** 24 字节紧凑 .cwp 二进制头（与 03_tools/cyberpet_wallpaper_studio.html 100% 字节级一致） */
typedef struct {
    char     magic[4];     /* [0..3]  "CWP1" */
    uint8_t  version;      /* [4]     1 */
    uint8_t  pixel_fmt;    /* [5]     1 = RGB565_LE（兼容 0） */
    uint8_t  fps;          /* [6]     1..60 */
    uint8_t  flags;        /* [7]     bit0 = loop */
    uint16_t width;        /* [8..9]  1..UI_W (LE) */
    uint16_t height;       /* [10..11] 1..UI_H (LE) */
    uint16_t offset_x;     /* [12..13] 0xFFFF 表示自动水平居中 (LE) */
    uint16_t offset_y;     /* [14..15] 0xFFFF 表示自动垂直居中 (LE) */
    uint16_t frame_count;  /* [16..17] >=1 (LE) */
    uint8_t  reserved[6];  /* [18..23] 保留 0 */
} cwp_header_t;

/** 已加载到外部缓冲（PSRAM/宿主堆）的 .cwp 动画实例 */
typedef struct {
    bool         valid;
    cwp_header_t hdr;
    uint16_t*    frames;       /* 指向外部帧缓冲，大小 = width*height*frame_count*2 */
    size_t       frame_pixels; /* 单帧像素数 width*height */
    size_t       total_bytes;  /* 总像素字节数 */
} cwp_anim_t;

/** 抽象顺序读回调：返回实际读取字节数（0 表示 EOF，负值表示错误） */
typedef int (*cwp_read_fn)(void* user, uint8_t* dst, size_t len);

/** 壁纸中文名（供设置页显示） */
const char* wallpaper_name(uint8_t id);

/** 解析并校验 24 字节 .cwp 头（小端） */
bool wallpaper_cwp_parse_header(const uint8_t* data, size_t len, cwp_header_t* out);

/** 从内存缓冲加载 .cwp 帧序列到 dst_buf（强制检查 <= 3MB 与 dst_cap_bytes） */
bool wallpaper_cwp_load_buffer(cwp_anim_t* anim,
                               const uint8_t* data, size_t len,
                               uint16_t* dst_buf, size_t dst_cap_bytes);

/** 从抽象流（如 TF 卡 FILE*）加载 .cwp 帧序列到 dst_buf */
bool wallpaper_cwp_load_stream(cwp_anim_t* anim,
                               cwp_read_fn read_cb, void* user,
                               uint16_t* dst_buf, size_t dst_cap_bytes);

/** 清空自定义壁纸实例（不释放外部缓冲） */
void wallpaper_cwp_reset(cwp_anim_t* anim);

/**
 * @brief 渲染一帧动态壁纸到画布（410x502 RGB565）。
 *
 * @param r          UI 渲染器
 * @param id         壁纸 ID（0..4；若为 WP_CUSTOM 且 custom 无效，则自动回退 WP_STARFIELD）
 * @param custom     可选自定义壁纸实例（可为 NULL）
 * @param now_ms     当前毫秒时间戳（60Hz 驱动）
 * @param fade_alpha 渐现亮度系数 0..255（255 = 全亮，用于 AOD→壁纸 220ms 过渡）
 */
void wallpaper_render(ui_render_t* r, uint8_t id, const cwp_anim_t* custom,
                      uint32_t now_ms, uint8_t fade_alpha);

#ifdef __cplusplus
}
#endif

#endif /* CPET_WALLPAPER_H */
