/**
 * @file wallpaper_image.c
 * @brief JPG / BMP 自定义壁纸解码（aspect-fill 居中裁切至 RGB565_LE）与双目标壁纸配置
 *
 * 内存与安全设计：
 *   - 零内部 DRAM 大静态数组；
 *   - 输出 RGB565_LE 缓冲由调用方提供（真机放 PSRAM）；
 *   - ESP32-S3 目标优先复用 ROM TJpgDec（rom/tjpgd.h），非 ESP / 宿主 GCC 环境
 *     使用内置静态纯 C baseline JPEG 解码器（约 6 KB 临时工作池，用完即释）；
 *   - BMP 支持 24bpp / 32bpp 无压缩 BI_RGB（正序/倒序扫描行均支持），支持内存与文件流式读取。
 */

#include "wallpaper_image.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(ESP_PLATFORM) && defined(CONFIG_IDF_TARGET_ESP32S3) && defined(__has_include)
#  if __has_include("rom/tjpgd.h")
#    define WP_USE_ROM_TJPGD 1
#    include "rom/tjpgd.h"
#  else
#    define WP_USE_ROM_TJPGD 0
#  endif
#else
#  define WP_USE_ROM_TJPGD 0
#endif

#define WP_JPEG_WORK_BYTES 6144u

/* ── 通用小端读与色彩量化 ───────────────────────────────────────────────── */

static uint16_t rd_u16_le(const uint8_t* p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32_le(const uint8_t* p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int32_t rd_i32_le(const uint8_t* p) {
    return (int32_t)rd_u32_le(p);
}

static inline uint16_t wp_rgb565_round(uint8_t r, uint8_t g, uint8_t b) {
    const uint16_t r5 = (uint16_t)(((uint32_t)r * 31u + 127u) / 255u);
    const uint16_t g6 = (uint16_t)(((uint32_t)g * 63u + 127u) / 255u);
    const uint16_t b5 = (uint16_t)(((uint32_t)b * 31u + 127u) / 255u);
    return (uint16_t)((r5 << 11) | (g6 << 5) | b5);
}

/* ── 锁屏 / 桌面双目标壁纸配置 ──────────────────────────────────────────── */

void wallpaper_prefs_init_default(wallpaper_prefs_t* prefs) {
    if (!prefs) return;
    memset(prefs, 0, sizeof(*prefs));
    prefs->lock_builtin_id    = WP_STARFIELD;
    prefs->desktop_builtin_id = WP_STARFIELD;
}

static void apply_one_slot(uint8_t* out_id, char out_path[WP_CUSTOM_PATH_MAX],
                           uint8_t builtin_id, const char* custom_path) {
    *out_id = (builtin_id < (uint8_t)WP_COUNT) ? builtin_id : (uint8_t)WP_STARFIELD;
    if (custom_path && custom_path[0] != '\0') {
        snprintf(out_path, WP_CUSTOM_PATH_MAX, "%s", custom_path);
    } else {
        out_path[0] = '\0';
    }
}

bool wallpaper_prefs_apply(wallpaper_prefs_t* prefs,
                           wallpaper_target_t target,
                           uint8_t builtin_id,
                           const char* custom_path) {
    if (!prefs) return false;
    if (target != WP_TARGET_LOCK &&
        target != WP_TARGET_DESKTOP &&
        target != WP_TARGET_BOTH) {
        return false;
    }

    if ((target & WP_TARGET_LOCK) != 0) {
        apply_one_slot(&prefs->lock_builtin_id, prefs->lock_custom_path,
                       builtin_id, custom_path);
    }
    if ((target & WP_TARGET_DESKTOP) != 0) {
        apply_one_slot(&prefs->desktop_builtin_id, prefs->desktop_custom_path,
                       builtin_id, custom_path);
    }
    return true;
}

/* ── 格式魔数识别与 aspect-fill 居中裁切计算 ──────────────────────────────── */

wallpaper_img_fmt_t wallpaper_image_detect_format(const uint8_t* data, size_t len) {
    if (!data || len < 2u) return WP_IMG_FMT_UNKNOWN;
    if (data[0] == 'B' && data[1] == 'M') return WP_IMG_FMT_BMP;
    if (data[0] == 0xFFu && data[1] == 0xD8u) return WP_IMG_FMT_JPEG;
    return WP_IMG_FMT_UNKNOWN;
}

bool wallpaper_image_calc_aspect_fill_crop(int src_w, int src_h,
                                           int dst_w, int dst_h,
                                           int* out_crop_x, int* out_crop_y,
                                           int* out_crop_w, int* out_crop_h) {
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return false;

    int cx = 0, cy = 0, cw = src_w, ch = src_h;
    if ((int64_t)src_w * (int64_t)dst_h >= (int64_t)dst_w * (int64_t)src_h) {
        /* 源图相对更宽：高度占满，水平居中裁切 */
        ch = src_h;
        cw = (int)(((int64_t)src_h * (int64_t)dst_w + (int64_t)dst_h / 2) / (int64_t)dst_h);
        if (cw < 1) cw = 1;
        if (cw > src_w) cw = src_w;
        cx = (src_w - cw) / 2;
        cy = 0;
    } else {
        /* 源图相对更高：宽度占满，垂直居中裁切 */
        cw = src_w;
        ch = (int)(((int64_t)src_w * (int64_t)dst_h + (int64_t)dst_w / 2) / (int64_t)dst_w);
        if (ch < 1) ch = 1;
        if (ch > src_h) ch = src_h;
        cx = 0;
        cy = (src_h - ch) / 2;
    }

    if (out_crop_x) *out_crop_x = cx;
    if (out_crop_y) *out_crop_y = cy;
    if (out_crop_w) *out_crop_w = cw;
    if (out_crop_h) *out_crop_h = ch;
    return true;
}

static bool validate_dst_params(int dst_w, int dst_h,
                                uint16_t* dst_rgb565, size_t dst_cap_pixels) {
    if (!dst_rgb565) return false;
    if (dst_w <= 0 || dst_h <= 0 ||
        dst_w > WP_IMG_MAX_SRC_DIM || dst_h > WP_IMG_MAX_SRC_DIM) {
        return false;
    }
    const uint64_t need = (uint64_t)dst_w * (uint64_t)dst_h;
    if (need == 0u || need > (uint64_t)dst_cap_pixels) return false;
    return true;
}

/* ── BMP 解码器（24bpp / 32bpp 无压缩 BI_RGB，支持正序与倒序扫描行） ─────── */

typedef struct {
    int      width;
    int      height;
    int      top_down;
    uint16_t bit_depth;
    uint32_t data_off;
    size_t   row_bytes;
} wp_bmp_hdr_t;

static bool parse_bmp_header(const uint8_t* hdr, size_t hdr_len,
                             uint64_t total_len, wp_bmp_hdr_t* out) {
    if (!hdr || !out || hdr_len < 54u || total_len < 54u) return false;
    if (hdr[0] != 'B' || hdr[1] != 'M') return false;

    const uint32_t data_off = rd_u32_le(hdr + 10);
    const uint32_t dib_size = rd_u32_le(hdr + 14);
    if (dib_size != 40u && dib_size != 52u && dib_size != 56u &&
        dib_size != 108u && dib_size != 124u) {
        return false;
    }
    if (data_off < 14u + 40u) return false;

    const int32_t raw_w = rd_i32_le(hdr + 18);
    const int32_t raw_h = rd_i32_le(hdr + 22);
    if (raw_w <= 0 || raw_h == 0 || raw_h == INT32_MIN) return false;

    const int top_down = (raw_h < 0) ? 1 : 0;
    const int32_t abs_h = top_down ? -raw_h : raw_h;
    if (raw_w > WP_IMG_MAX_SRC_DIM || abs_h > WP_IMG_MAX_SRC_DIM) return false;

    const uint16_t planes    = rd_u16_le(hdr + 26);
    const uint16_t bit_depth = rd_u16_le(hdr + 28);
    const uint32_t compress  = rd_u32_le(hdr + 30);
    if (planes != 1u) return false;
    if (bit_depth != 24u && bit_depth != 32u) return false;
    if (compress != 0u) return false;

    const uint64_t row_bytes_u64 = (((uint64_t)raw_w * (uint64_t)bit_depth + 31u) / 32u) * 4u;
    const uint64_t pixel_bytes = row_bytes_u64 * (uint64_t)abs_h;
    if ((uint64_t)data_off + pixel_bytes > total_len) return false;

    out->width     = (int)raw_w;
    out->height    = (int)abs_h;
    out->top_down  = top_down;
    out->bit_depth = bit_depth;
    out->data_off  = data_off;
    out->row_bytes = (size_t)row_bytes_u64;
    return true;
}

static void sample_bmp_row(const uint8_t* srow, uint16_t bit_depth,
                           int crop_x, int crop_w, int dst_w, uint16_t* drow) {
    if (bit_depth == 24u) {
        for (int dx = 0; dx < dst_w; ++dx) {
            const int sx = crop_x + (int)(((int64_t)dx * (int64_t)crop_w) / (int64_t)dst_w);
            const uint8_t* p = srow + (size_t)sx * 3u;
            drow[dx] = wp_rgb565_round(p[2], p[1], p[0]);
        }
    } else {
        for (int dx = 0; dx < dst_w; ++dx) {
            const int sx = crop_x + (int)(((int64_t)dx * (int64_t)crop_w) / (int64_t)dst_w);
            const uint8_t* p = srow + (size_t)sx * 4u;
            drow[dx] = wp_rgb565_round(p[2], p[1], p[0]);
        }
    }
}

static bool decode_bmp_mem(const uint8_t* data, size_t len,
                           int dst_w, int dst_h,
                           uint16_t* dst_rgb565, wallpaper_img_info_t* info) {
    wp_bmp_hdr_t bh;
    if (!parse_bmp_header(data, len, (uint64_t)len, &bh)) return false;

    int cx = 0, cy = 0, cw = 0, ch = 0;
    if (!wallpaper_image_calc_aspect_fill_crop(bh.width, bh.height, dst_w, dst_h,
                                               &cx, &cy, &cw, &ch)) {
        return false;
    }

    for (int dy = 0; dy < dst_h; ++dy) {
        const int sy = cy + (int)(((int64_t)dy * (int64_t)ch) / (int64_t)dst_h);
        const int file_row = bh.top_down ? sy : (bh.height - 1 - sy);
        const uint8_t* srow = data + bh.data_off + (size_t)file_row * bh.row_bytes;
        uint16_t* drow = dst_rgb565 + (size_t)dy * (size_t)dst_w;
        sample_bmp_row(srow, bh.bit_depth, cx, cw, dst_w, drow);
    }

    if (info) {
        info->fmt    = WP_IMG_FMT_BMP;
        info->src_w  = bh.width;
        info->src_h  = bh.height;
        info->dst_w  = dst_w;
        info->dst_h  = dst_h;
        info->crop_x = cx;
        info->crop_y = cy;
        info->crop_w = cw;
        info->crop_h = ch;
    }
    return true;
}

static bool decode_bmp_file(FILE* fp, uint64_t file_size,
                            int dst_w, int dst_h,
                            uint16_t* dst_rgb565, wallpaper_img_info_t* info) {
    uint8_t hdr[54];
    if (fseek(fp, 0, SEEK_SET) != 0) return false;
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr)) return false;

    wp_bmp_hdr_t bh;
    if (!parse_bmp_header(hdr, sizeof(hdr), file_size, &bh)) return false;

    int cx = 0, cy = 0, cw = 0, ch = 0;
    if (!wallpaper_image_calc_aspect_fill_crop(bh.width, bh.height, dst_w, dst_h,
                                               &cx, &cy, &cw, &ch)) {
        return false;
    }

    uint8_t* row_buf = (uint8_t*)malloc(bh.row_bytes);
    if (!row_buf) return false;

    int cached_file_row = -1;
    bool ok = true;
    for (int dy = 0; dy < dst_h; ++dy) {
        const int sy = cy + (int)(((int64_t)dy * (int64_t)ch) / (int64_t)dst_h);
        const int file_row = bh.top_down ? sy : (bh.height - 1 - sy);
        if (file_row != cached_file_row) {
            const uint64_t off = (uint64_t)bh.data_off + (uint64_t)file_row * (uint64_t)bh.row_bytes;
            if (off > (uint64_t)LONG_MAX ||
                fseek(fp, (long)off, SEEK_SET) != 0 ||
                fread(row_buf, 1, bh.row_bytes, fp) != bh.row_bytes) {
                ok = false;
                break;
            }
            cached_file_row = file_row;
        }
        uint16_t* drow = dst_rgb565 + (size_t)dy * (size_t)dst_w;
        sample_bmp_row(row_buf, bh.bit_depth, cx, cw, dst_w, drow);
    }

    free(row_buf);
    if (!ok) return false;

    if (info) {
        info->fmt    = WP_IMG_FMT_BMP;
        info->src_w  = bh.width;
        info->src_h  = bh.height;
        info->dst_w  = dst_w;
        info->dst_h  = dst_h;
        info->crop_x = cx;
        info->crop_y = cy;
        info->crop_w = cw;
        info->crop_h = ch;
    }
    return true;
}

/* ── JPEG 解码器（ESP32-S3 ROM TJpgDec / 宿主标准静态 TJpgDec） ────────── */

#if !WP_USE_ROM_TJPGD

#define WP_JD_SZBUF 512u

typedef unsigned int wp_jd_uint_t;
typedef uint8_t      wp_jd_byte_t;

typedef enum {
    JDR_OK = 0,
    JDR_INTR,
    JDR_INP,
    JDR_MEM1,
    JDR_MEM2,
    JDR_PAR,
    JDR_FMT1,
    JDR_FMT2,
    JDR_FMT3
} JRESULT;

typedef struct {
    uint16_t left, right, top, bottom;
} JRECT;

typedef struct JDEC JDEC;
struct JDEC {
    size_t        dctr;
    uint8_t*      dptr;
    uint8_t*      inbuf;
    uint8_t       dbit;
    uint8_t       scale;
    uint8_t       msx, msy;
    uint8_t       qtid[3];
    uint8_t       ncomp;
    int16_t       dcv[3];
    uint16_t      nrst;
    uint16_t      width, height;
    uint8_t*      huffbits[2][2];
    uint16_t*     huffcode[2][2];
    uint8_t*      huffdata[2][2];
    int32_t*      qttbl[4];
    uint32_t      wreg;
    uint8_t       marker;
    void*         workbuf;
    int16_t*      mcubuf;
    void*         pool;
    size_t        sz_pool;
    wp_jd_uint_t (*infunc)(JDEC*, wp_jd_byte_t*, wp_jd_uint_t);
    void*         device;
};

static const uint8_t kZig[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

static const uint16_t kIpsf[64] = {
    (uint16_t)(1.00000*8192), (uint16_t)(1.38704*8192), (uint16_t)(1.30656*8192), (uint16_t)(1.17588*8192),
    (uint16_t)(1.00000*8192), (uint16_t)(0.78570*8192), (uint16_t)(0.54120*8192), (uint16_t)(0.27590*8192),
    (uint16_t)(1.38704*8192), (uint16_t)(1.92388*8192), (uint16_t)(1.81226*8192), (uint16_t)(1.63099*8192),
    (uint16_t)(1.38704*8192), (uint16_t)(1.08979*8192), (uint16_t)(0.75066*8192), (uint16_t)(0.38268*8192),
    (uint16_t)(1.30656*8192), (uint16_t)(1.81226*8192), (uint16_t)(1.70711*8192), (uint16_t)(1.53636*8192),
    (uint16_t)(1.30656*8192), (uint16_t)(1.02656*8192), (uint16_t)(0.70711*8192), (uint16_t)(0.36048*8192),
    (uint16_t)(1.17588*8192), (uint16_t)(1.63099*8192), (uint16_t)(1.53636*8192), (uint16_t)(1.38268*8192),
    (uint16_t)(1.17588*8192), (uint16_t)(0.92388*8192), (uint16_t)(0.63638*8192), (uint16_t)(0.32442*8192),
    (uint16_t)(1.00000*8192), (uint16_t)(1.38704*8192), (uint16_t)(1.30656*8192), (uint16_t)(1.17588*8192),
    (uint16_t)(1.00000*8192), (uint16_t)(0.78570*8192), (uint16_t)(0.54120*8192), (uint16_t)(0.27590*8192),
    (uint16_t)(0.78570*8192), (uint16_t)(1.08979*8192), (uint16_t)(1.02656*8192), (uint16_t)(0.92388*8192),
    (uint16_t)(0.78570*8192), (uint16_t)(0.61732*8192), (uint16_t)(0.42522*8192), (uint16_t)(0.21677*8192),
    (uint16_t)(0.54120*8192), (uint16_t)(0.75066*8192), (uint16_t)(0.70711*8192), (uint16_t)(0.63638*8192),
    (uint16_t)(0.54120*8192), (uint16_t)(0.42522*8192), (uint16_t)(0.29290*8192), (uint16_t)(0.14932*8192),
    (uint16_t)(0.27590*8192), (uint16_t)(0.38268*8192), (uint16_t)(0.36048*8192), (uint16_t)(0.32442*8192),
    (uint16_t)(0.27590*8192), (uint16_t)(0.21678*8192), (uint16_t)(0.14932*8192), (uint16_t)(0.07612*8192)
};

static inline uint8_t jd_byteclip(int val) {
    if (val < 0) return 0u;
    if (val > 255) return 255u;
    return (uint8_t)val;
}

static void* jd_alloc_pool(JDEC* jd, size_t ndata) {
    ndata = (ndata + 3u) & ~(size_t)3u;
    if (jd->sz_pool < ndata) return NULL;
    jd->sz_pool -= ndata;
    char* rp = (char*)jd->pool;
    jd->pool = (void*)(rp + ndata);
    return (void*)rp;
}

static JRESULT jd_create_qt(JDEC* jd, const uint8_t* data, size_t ndata) {
    while (ndata) {
        if (ndata < 65u) return JDR_FMT1;
        ndata -= 65u;
        const uint8_t d = *data++;
        if (d & 0xF0u) return JDR_FMT3;
        const unsigned int id = d & 3u;
        int32_t* pb = (int32_t*)jd_alloc_pool(jd, 64u * sizeof(int32_t));
        if (!pb) return JDR_MEM1;
        jd->qttbl[id] = pb;
        for (unsigned int i = 0; i < 64u; ++i) {
            const unsigned int zi = kZig[i];
            pb[zi] = (int32_t)((uint32_t)*data++ * (uint32_t)kIpsf[zi]);
        }
    }
    return JDR_OK;
}

static JRESULT jd_create_huff(JDEC* jd, const uint8_t* data, size_t ndata) {
    while (ndata) {
        if (ndata < 17u) return JDR_FMT1;
        ndata -= 17u;
        const uint8_t d = *data++;
        if (d & 0xEEu) return JDR_FMT1;
        const unsigned int cls = (unsigned int)(d >> 4);
        const unsigned int num = (unsigned int)(d & 0x0Fu);

        uint8_t* pb = (uint8_t*)jd_alloc_pool(jd, 16u);
        if (!pb) return JDR_MEM1;
        jd->huffbits[num][cls] = pb;

        size_t np = 0;
        for (unsigned int i = 0; i < 16u; ++i) {
            pb[i] = *data++;
            np += pb[i];
        }
        if (np > 256u || ndata < np) return JDR_FMT1;

        uint16_t* ph = (uint16_t*)jd_alloc_pool(jd, np * sizeof(uint16_t));
        if (!ph) return JDR_MEM1;
        jd->huffcode[num][cls] = ph;

        uint16_t hc = 0;
        for (unsigned int i = 0, j = 0; i < 16u; ++i) {
            unsigned int b = pb[i];
            while (b--) ph[j++] = hc++;
            hc = (uint16_t)(hc << 1);
        }

        ndata -= np;
        uint8_t* pd = (uint8_t*)jd_alloc_pool(jd, np);
        if (!pd) return JDR_MEM1;
        jd->huffdata[num][cls] = pd;
        for (size_t i = 0; i < np; ++i) {
            const uint8_t v = *data++;
            if (!cls && v > 11u) return JDR_FMT1;
            pd[i] = v;
        }
    }
    return JDR_OK;
}

static int jd_huffext(JDEC* jd, unsigned int id, unsigned int cls) {
    size_t dc = jd->dctr;
    uint8_t* dp = jd->dptr;
    unsigned int flg = 0;
    unsigned int wbit = (unsigned int)(jd->dbit % 32u);
    uint32_t w = (wbit > 0u) ? (jd->wreg & ((1UL << wbit) - 1UL)) : 0UL;

    while (wbit < 16u) {
        unsigned int d;
        if (jd->marker) {
            d = 0xFFu;
        } else {
            if (!dc) {
                dp = jd->inbuf;
                dc = jd->infunc(jd, dp, (wp_jd_uint_t)WP_JD_SZBUF);
                if (!dc) return -(int)JDR_INP;
            }
            d = *dp++;
            --dc;
            if (flg) {
                flg = 0;
                if (d != 0u) jd->marker = (uint8_t)d;
                d = 0xFFu;
            } else if (d == 0xFFu) {
                flg = 1;
                continue;
            }
        }
        w = (w << 8) | (uint32_t)d;
        wbit += 8u;
    }
    jd->dctr = dc;
    jd->dptr = dp;
    jd->wreg = w;

    const uint8_t*  hb = jd->huffbits[id][cls];
    const uint16_t* hc = jd->huffcode[id][cls];
    const uint8_t*  hd = jd->huffdata[id][cls];
    for (unsigned int bl = 1u; bl <= 16u; ++bl) {
        unsigned int nc = *hb++;
        if (nc) {
            const unsigned int d = (unsigned int)(w >> (wbit - bl));
            do {
                if (d == *hc++) {
                    jd->dbit = (uint8_t)(wbit - bl);
                    return (int)*hd;
                }
                ++hd;
            } while (--nc);
        }
    }
    return -(int)JDR_FMT1;
}

static int jd_bitext(JDEC* jd, unsigned int nbit) {
    size_t dc = jd->dctr;
    uint8_t* dp = jd->dptr;
    unsigned int flg = 0;
    unsigned int wbit = (unsigned int)(jd->dbit % 32u);
    uint32_t w = (wbit > 0u) ? (jd->wreg & ((1UL << wbit) - 1UL)) : 0UL;

    while (wbit < nbit) {
        unsigned int d;
        if (jd->marker) {
            d = 0xFFu;
        } else {
            if (!dc) {
                dp = jd->inbuf;
                dc = jd->infunc(jd, dp, (wp_jd_uint_t)WP_JD_SZBUF);
                if (!dc) return -(int)JDR_INP;
            }
            d = *dp++;
            --dc;
            if (flg) {
                flg = 0;
                if (d != 0u) jd->marker = (uint8_t)d;
                d = 0xFFu;
            } else if (d == 0xFFu) {
                flg = 1;
                continue;
            }
        }
        w = (w << 8) | (uint32_t)d;
        wbit += 8u;
    }
    jd->wreg = w;
    jd->dbit = (uint8_t)(wbit - nbit);
    jd->dctr = dc;
    jd->dptr = dp;
    return (int)(w >> ((wbit - nbit) % 32u));
}

static JRESULT jd_restart(JDEC* jd, uint16_t rstn) {
    uint8_t* dp = jd->dptr;
    size_t dc = jd->dctr;
    uint16_t marker = 0;

    if (jd->marker) {
        marker = (uint16_t)(0xFF00u | jd->marker);
        jd->marker = 0u;
    } else {
        for (int i = 0; i < 2; ++i) {
            if (!dc) {
                dp = jd->inbuf;
                dc = jd->infunc(jd, dp, (wp_jd_uint_t)WP_JD_SZBUF);
                if (!dc) return JDR_INP;
            }
            marker = (uint16_t)((marker << 8) | *dp++);
            --dc;
        }
        jd->dptr = dp;
        jd->dctr = dc;
    }

    if ((marker & 0xFFD8u) != 0xFFD0u || (marker & 7u) != (rstn & 7u)) {
        return JDR_FMT1;
    }
    jd->dbit = 0u;
    jd->dcv[2] = jd->dcv[1] = jd->dcv[0] = 0;
    return JDR_OK;
}

static void jd_block_idct(int32_t* src, int16_t* dst) {
    const int32_t M13 = (int32_t)(1.41421 * 4096);
    const int32_t M2  = (int32_t)(1.08239 * 4096);
    const int32_t M4  = (int32_t)(2.61313 * 4096);
    const int32_t M5  = (int32_t)(1.84776 * 4096);

    for (int i = 0; i < 8; ++i) {
        int32_t v0 = src[8 * 0], v1 = src[8 * 2], v2 = src[8 * 4], v3 = src[8 * 6];
        int32_t t10 = v0 + v2;
        int32_t t12 = v0 - v2;
        int32_t t11 = ((v1 - v3) * M13) >> 12;
        v3 += v1;
        t11 -= v3;
        v0 = t10 + v3;
        v3 = t10 - v3;
        v1 = t11 + t12;
        v2 = t12 - t11;

        int32_t v4 = src[8 * 7], v5 = src[8 * 1], v6 = src[8 * 5], v7 = src[8 * 3];
        t10 = v5 - v4;
        t11 = v5 + v4;
        t12 = v6 - v7;
        v7 += v6;
        v5 = ((t11 - v7) * M13) >> 12;
        v7 += t11;
        int32_t t13 = ((t10 + t12) * M5) >> 12;
        v4 = t13 - ((t10 * M2) >> 12);
        v6 = t13 - ((t12 * M4) >> 12) - v7;
        v5 -= v6;
        v4 -= v5;

        src[8 * 0] = v0 + v7; src[8 * 7] = v0 - v7;
        src[8 * 1] = v1 + v6; src[8 * 6] = v1 - v6;
        src[8 * 2] = v2 + v5; src[8 * 5] = v2 - v5;
        src[8 * 3] = v3 + v4; src[8 * 4] = v3 - v4;
        ++src;
    }

    src -= 8;
    for (int i = 0; i < 8; ++i) {
        int32_t v0 = src[0] + (128L << 8);
        int32_t v1 = src[2], v2 = src[4], v3 = src[6];
        int32_t t10 = v0 + v2;
        int32_t t12 = v0 - v2;
        int32_t t11 = ((v1 - v3) * M13) >> 12;
        v3 += v1;
        t11 -= v3;
        v0 = t10 + v3;
        v3 = t10 - v3;
        v1 = t11 + t12;
        v2 = t12 - t11;

        int32_t v4 = src[7], v5 = src[1], v6 = src[5], v7 = src[3];
        t10 = v5 - v4;
        t11 = v5 + v4;
        t12 = v6 - v7;
        v7 += v6;
        v5 = ((t11 - v7) * M13) >> 12;
        v7 += t11;
        int32_t t13 = ((t10 + t12) * M5) >> 12;
        v4 = t13 - ((t10 * M2) >> 12);
        v6 = t13 - ((t12 * M4) >> 12) - v7;
        v5 -= v6;
        v4 -= v5;

        dst[0] = (int16_t)((v0 + v7) >> 8);
        dst[7] = (int16_t)((v0 - v7) >> 8);
        dst[1] = (int16_t)((v1 + v6) >> 8);
        dst[6] = (int16_t)((v1 - v6) >> 8);
        dst[2] = (int16_t)((v2 + v5) >> 8);
        dst[5] = (int16_t)((v2 - v5) >> 8);
        dst[3] = (int16_t)((v3 + v4) >> 8);
        dst[4] = (int16_t)((v3 - v4) >> 8);
        dst += 8;
        src += 8;
    }
}

static JRESULT jd_mcu_load(JDEC* jd) {
    int32_t* tmp = (int32_t*)jd->workbuf;
    const unsigned int nby = (unsigned int)jd->msx * (unsigned int)jd->msy;
    int16_t* bp = jd->mcubuf;

    for (unsigned int blk = 0; blk < nby + 2u; ++blk) {
        const unsigned int cmp = (blk < nby) ? 0u : (blk - nby + 1u);
        if (cmp && jd->ncomp != 3u) {
            for (unsigned int i = 0; i < 64u; ++i) bp[i] = 128;
        } else {
            const unsigned int id = cmp ? 1u : 0u;
            int d = jd_huffext(jd, id, 0u);
            if (d < 0) return (JRESULT)(-d);
            unsigned int bc = (unsigned int)d;
            d = jd->dcv[cmp];
            if (bc) {
                int e = jd_bitext(jd, bc);
                if (e < 0) return (JRESULT)(-e);
                const unsigned int msb = 1u << (bc - 1u);
                if (((unsigned int)e & msb) == 0u) e -= (int)((msb << 1) - 1u);
                d += e;
                jd->dcv[cmp] = (int16_t)d;
            }
            const int32_t* dqf = jd->qttbl[jd->qtid[cmp]];
            tmp[0] = (d * dqf[0]) >> 8;

            memset(&tmp[1], 0, 63u * sizeof(int32_t));
            unsigned int z = 1u;
            do {
                d = jd_huffext(jd, id, 1u);
                if (d == 0) break;
                if (d < 0) return (JRESULT)(-d);
                bc = (unsigned int)d;
                z += bc >> 4;
                if (z >= 64u) return JDR_FMT1;
                bc &= 0x0Fu;
                if (bc) {
                    int val = jd_bitext(jd, bc);
                    if (val < 0) return (JRESULT)(-val);
                    const unsigned int msb = 1u << (bc - 1u);
                    if (((unsigned int)val & msb) == 0u) val -= (int)((msb << 1) - 1u);
                    const unsigned int idx = kZig[z];
                    tmp[idx] = (val * dqf[idx]) >> 8;
                }
            } while (++z < 64u);

            if (z == 1u || jd->scale == 3u) {
                const int16_t dc_px = (int16_t)((tmp[0] / 256) + 128);
                for (unsigned int i = 0; i < 64u; ++i) bp[i] = dc_px;
            } else {
                jd_block_idct(tmp, bp);
            }
        }
        bp += 64;
    }
    return JDR_OK;
}

static JRESULT jd_mcu_output(JDEC* jd,
                             wp_jd_uint_t (*outfunc)(JDEC*, void*, JRECT*),
                             unsigned int img_x, unsigned int img_y) {
    const int CVACC = 1024;
    unsigned int mx = (unsigned int)jd->msx * 8u;
    unsigned int my = (unsigned int)jd->msy * 8u;
    unsigned int rx = (img_x + mx <= jd->width) ? mx : (jd->width - img_x);
    unsigned int ry = (img_y + my <= jd->height) ? my : (jd->height - img_y);

    rx >>= jd->scale;
    ry >>= jd->scale;
    if (!rx || !ry) return JDR_OK;
    img_x >>= jd->scale;
    img_y >>= jd->scale;

    JRECT rect;
    rect.left   = (uint16_t)img_x;
    rect.right  = (uint16_t)(img_x + rx - 1u);
    rect.top    = (uint16_t)img_y;
    rect.bottom = (uint16_t)(img_y + ry - 1u);

    uint8_t* pix = (uint8_t*)jd->workbuf;
    if (jd->scale != 3u) {
        for (unsigned int iy = 0; iy < my; ++iy) {
            const int16_t* py = jd->mcubuf + iy * 8u;
            const int16_t* pc = jd->mcubuf;
            if (my == 16u) {
                pc += 64u * 4u + (iy >> 1) * 8u;
                if (iy >= 8u) py += 64u;
            } else {
                pc += mx * 8u + iy * 8u;
            }
            for (unsigned int ix = 0; ix < mx; ++ix) {
                const int cb = pc[0] - 128;
                const int cr = pc[64] - 128;
                if (mx == 16u) {
                    if (ix == 8u) py += 64u - 8u;
                    pc += (ix & 1u);
                } else {
                    ++pc;
                }
                const int yy = *py++;
                *pix++ = jd_byteclip(yy + (((int)(1.402 * CVACC) * cr) / CVACC));
                *pix++ = jd_byteclip(yy - (((int)(0.344 * CVACC) * cb + (int)(0.714 * CVACC) * cr) / CVACC));
                *pix++ = jd_byteclip(yy + (((int)(1.772 * CVACC) * cb) / CVACC));
            }
        }
        if (jd->scale) {
            const unsigned int s = (unsigned int)jd->scale * 2u;
            const unsigned int w = 1u << jd->scale;
            const unsigned int a = (mx - w) * 3u;
            uint8_t* op = (uint8_t*)jd->workbuf;
            for (unsigned int iy = 0; iy < my; iy += w) {
                for (unsigned int ix = 0; ix < mx; ix += w) {
                    const uint8_t* sp = (const uint8_t*)jd->workbuf + (iy * mx + ix) * 3u;
                    unsigned int r = 0, g = 0, b = 0;
                    for (unsigned int y = 0; y < w; ++y) {
                        for (unsigned int x = 0; x < w; ++x) {
                            r += *sp++;
                            g += *sp++;
                            b += *sp++;
                        }
                        sp += a;
                    }
                    *op++ = (uint8_t)(r >> s);
                    *op++ = (uint8_t)(g >> s);
                    *op++ = (uint8_t)(b >> s);
                }
            }
        }
    } else {
        const int16_t* pc = jd->mcubuf + mx * my;
        const int cb = pc[0] - 128;
        const int cr = pc[64] - 128;
        for (unsigned int iy = 0; iy < my; iy += 8u) {
            const int16_t* py = jd->mcubuf + ((iy == 8u) ? (64u * 2u) : 0u);
            for (unsigned int ix = 0; ix < mx; ix += 8u) {
                const int yy = *py;
                py += 64;
                *pix++ = jd_byteclip(yy + (((int)(1.402 * CVACC) * cr) / CVACC));
                *pix++ = jd_byteclip(yy - (((int)(0.344 * CVACC) * cb + (int)(0.714 * CVACC) * cr) / CVACC));
                *pix++ = jd_byteclip(yy + (((int)(1.772 * CVACC) * cb) / CVACC));
            }
        }
    }

    mx >>= jd->scale;
    if (rx < mx) {
        const uint8_t* s = (const uint8_t*)jd->workbuf;
        uint8_t* d = (uint8_t*)jd->workbuf;
        for (unsigned int y = 0; y < ry; ++y) {
            for (unsigned int x = 0; x < rx; ++x) {
                *d++ = *s++;
                *d++ = *s++;
                *d++ = *s++;
            }
            s += (mx - rx) * 3u;
        }
    }

    return outfunc(jd, jd->workbuf, &rect) ? JDR_OK : JDR_INTR;
}

static JRESULT jd_prepare(JDEC* jd,
                          wp_jd_uint_t (*infunc)(JDEC*, wp_jd_byte_t*, wp_jd_uint_t),
                          void* pool, wp_jd_uint_t sz_pool, void* dev) {
    memset(jd, 0, sizeof(JDEC));
    jd->pool    = pool;
    jd->sz_pool = (size_t)sz_pool;
    jd->infunc  = infunc;
    jd->device  = dev;

    uint8_t* seg = (uint8_t*)jd_alloc_pool(jd, WP_JD_SZBUF);
    if (!seg) return JDR_MEM1;
    jd->inbuf = seg;

    /* 检查 SOI (0xFF 0xD8) */
    if (jd->infunc(jd, seg, 2u) != 2u) return JDR_INP;
    if (seg[0] != 0xFFu || seg[1] != 0xD8u) return JDR_FMT1;

    for (;;) {
        uint8_t b = 0;
        if (jd->infunc(jd, &b, 1u) != 1u) return JDR_INP;
        if (b != 0xFFu) return JDR_FMT1;
        do {
            if (jd->infunc(jd, &b, 1u) != 1u) return JDR_INP;
        } while (b == 0xFFu);

        if (b == 0x01u || (b >= 0xD0u && b <= 0xD8u)) {
            continue;
        }
        if (b == 0xD9u) {
            return JDR_FMT3;
        }

        if (jd->infunc(jd, seg, 2u) != 2u) return JDR_INP;
        const size_t seglen = ((size_t)seg[0] << 8) | (size_t)seg[1];
        if (seglen < 2u) return JDR_FMT1;
        const size_t len = seglen - 2u;

        switch (b) {
        case 0xC0u: { /* SOF0 */
            if (len > WP_JD_SZBUF) return JDR_MEM2;
            if (len < 6u) return JDR_FMT1;
            if (jd->infunc(jd, seg, (wp_jd_uint_t)len) != (wp_jd_uint_t)len) return JDR_INP;
            if (seg[0] != 8u) return JDR_FMT3;
            jd->height = (uint16_t)(((uint16_t)seg[1] << 8) | seg[2]);
            jd->width  = (uint16_t)(((uint16_t)seg[3] << 8) | seg[4]);
            jd->ncomp  = seg[5];
            if (jd->width == 0u || jd->height == 0u) return JDR_FMT1;
            if (jd->ncomp != 1u && jd->ncomp != 3u) return JDR_FMT3;
            if (len < (size_t)(6u + jd->ncomp * 3u)) return JDR_FMT1;
            for (unsigned int i = 0; i < jd->ncomp; ++i) {
                const uint8_t sf = seg[7u + 3u * i];
                if (i == 0u) {
                    if (sf != 0x11u && sf != 0x22u && sf != 0x21u) return JDR_FMT3;
                    jd->msx = (uint8_t)(sf >> 4);
                    jd->msy = (uint8_t)(sf & 15u);
                } else {
                    if (sf != 0x11u) return JDR_FMT3;
                }
                jd->qtid[i] = seg[8u + 3u * i];
                if (jd->qtid[i] > 3u) return JDR_FMT3;
            }
            break;
        }
        case 0xDDu: { /* DRI */
            if (len > WP_JD_SZBUF || len < 2u) return JDR_FMT1;
            if (jd->infunc(jd, seg, (wp_jd_uint_t)len) != (wp_jd_uint_t)len) return JDR_INP;
            jd->nrst = (uint16_t)(((uint16_t)seg[0] << 8) | seg[1]);
            break;
        }
        case 0xC4u: { /* DHT */
            if (len > WP_JD_SZBUF) return JDR_MEM2;
            if (jd->infunc(jd, seg, (wp_jd_uint_t)len) != (wp_jd_uint_t)len) return JDR_INP;
            const JRESULT rc = jd_create_huff(jd, seg, len);
            if (rc != JDR_OK) return rc;
            break;
        }
        case 0xDBu: { /* DQT */
            if (len > WP_JD_SZBUF) return JDR_MEM2;
            if (jd->infunc(jd, seg, (wp_jd_uint_t)len) != (wp_jd_uint_t)len) return JDR_INP;
            const JRESULT rc = jd_create_qt(jd, seg, len);
            if (rc != JDR_OK) return rc;
            break;
        }
        case 0xDAu: { /* SOS */
            if (len > WP_JD_SZBUF || len < 1u) return JDR_FMT1;
            if (jd->infunc(jd, seg, (wp_jd_uint_t)len) != (wp_jd_uint_t)len) return JDR_INP;
            if (!jd->width || !jd->height) return JDR_FMT1;
            if (seg[0] != jd->ncomp || len < (size_t)(1u + jd->ncomp * 2u + 3u)) return JDR_FMT3;

            for (unsigned int i = 0; i < jd->ncomp; ++i) {
                const uint8_t ht = seg[2u + 2u * i];
                if (ht != 0x00u && ht != 0x11u) return JDR_FMT3;
                const unsigned int n = i ? 1u : 0u;
                if (!jd->huffbits[n][0] || !jd->huffbits[n][1]) return JDR_FMT1;
                if (!jd->qttbl[jd->qtid[i]]) return JDR_FMT1;
            }

            const unsigned int n = (unsigned int)jd->msy * (unsigned int)jd->msx;
            if (!n) return JDR_FMT1;
            size_t wlen = (size_t)n * 64u * 3u;
            if (wlen < 256u) wlen = 256u;
            jd->workbuf = jd_alloc_pool(jd, wlen);
            if (!jd->workbuf) return JDR_MEM1;
            jd->mcubuf = (int16_t*)jd_alloc_pool(jd, (size_t)(n + 2u) * 64u * sizeof(int16_t));
            if (!jd->mcubuf) return JDR_MEM1;

            jd->dctr = jd->infunc(jd, jd->inbuf, (wp_jd_uint_t)WP_JD_SZBUF);
            jd->dptr = jd->inbuf;
            return JDR_OK;
        }
        case 0xC1u: case 0xC2u: case 0xC3u: case 0xC5u: case 0xC6u: case 0xC7u:
        case 0xC9u: case 0xCAu: case 0xCBu: case 0xCDu: case 0xCEu: case 0xCFu:
            return JDR_FMT3;
        default: {
            size_t rem = len;
            while (rem > 0u) {
                const wp_jd_uint_t chunk = (rem > WP_JD_SZBUF) ? (wp_jd_uint_t)WP_JD_SZBUF : (wp_jd_uint_t)rem;
                if (jd->infunc(jd, NULL, chunk) != chunk) return JDR_INP;
                rem -= (size_t)chunk;
            }
            break;
        }
        }
    }
}

static JRESULT jd_decomp(JDEC* jd,
                         wp_jd_uint_t (*outfunc)(JDEC*, void*, JRECT*),
                         uint8_t scale) {
    if (scale > 3u) return JDR_PAR;
    jd->scale = scale;

    const unsigned int mx = (unsigned int)jd->msx * 8u;
    const unsigned int my = (unsigned int)jd->msy * 8u;
    jd->dcv[2] = jd->dcv[1] = jd->dcv[0] = 0;

    uint16_t rst = 0u, rsc = 0u;
    for (unsigned int y = 0; y < jd->height; y += my) {
        for (unsigned int x = 0; x < jd->width; x += mx) {
            if (jd->nrst && rst++ == jd->nrst) {
                const JRESULT rc = jd_restart(jd, rsc++);
                if (rc != JDR_OK) return rc;
                rst = 1u;
            }
            JRESULT rc = jd_mcu_load(jd);
            if (rc != JDR_OK) return rc;
            rc = jd_mcu_output(jd, outfunc, x, y);
            if (rc != JDR_OK) return rc;
        }
    }
    return JDR_OK;
}

#else /* WP_USE_ROM_TJPGD */

typedef UINT wp_jd_uint_t;
typedef BYTE wp_jd_byte_t;

#endif /* !WP_USE_ROM_TJPGD */

/* ── JPEG 公共桥接（内存流 / 文件流 + aspect-fill 居中裁切直写 RGB565_LE） ─ */

typedef struct {
    /* 输入源：data != NULL 为内存流，否则使用 fp */
    const uint8_t* data;
    size_t         len;
    size_t         off;
    FILE*          fp;

    /* 缩放与裁切参数（在缩放后坐标系内） */
    int            eff_w;
    int            eff_h;
    int            crop_x;
    int            crop_y;
    int            crop_w;
    int            crop_h;
    int            dst_w;
    int            dst_h;
    uint16_t*      dst_rgb565;
} wp_jpg_ctx_t;

static wp_jd_uint_t wp_jpg_infunc(JDEC* jd, wp_jd_byte_t* buf, wp_jd_uint_t nbyte) {
    wp_jpg_ctx_t* ctx = (wp_jpg_ctx_t*)jd->device;
    if (!ctx) return 0u;

    if (ctx->data) {
        const size_t avail = (ctx->off < ctx->len) ? (ctx->len - ctx->off) : 0u;
        const size_t n = ((size_t)nbyte < avail) ? (size_t)nbyte : avail;
        if (buf && n > 0u) {
            memcpy(buf, ctx->data + ctx->off, n);
        }
        ctx->off += n;
        return (wp_jd_uint_t)n;
    }

    if (ctx->fp) {
        if (buf) {
            return (wp_jd_uint_t)fread(buf, 1, (size_t)nbyte, ctx->fp);
        } else {
            if (fseek(ctx->fp, (long)nbyte, SEEK_CUR) != 0) return 0u;
            return nbyte;
        }
    }
    return 0u;
}

static wp_jd_uint_t wp_jpg_outfunc(JDEC* jd, void* bitmap, JRECT* rect) {
    wp_jpg_ctx_t* ctx = (wp_jpg_ctx_t*)jd->device;
    if (!ctx || !bitmap || !rect) return 0u;

    const int left   = (int)rect->left;
    const int right  = (int)rect->right;
    const int top    = (int)rect->top;
    const int bottom = (int)rect->bottom;
    const int rw     = right - left + 1;
    if (rw <= 0 || bottom < top) return 1u;

    /* 算出落入当前 MCU 矩形的目标行区间 [dy_start, dy_end) */
    const int64_t ty0 = (int64_t)top - (int64_t)ctx->crop_y;
    const int64_t ty1 = (int64_t)bottom + 1 - (int64_t)ctx->crop_y;
    if (ty1 <= 0) return 1u;
    int dy_start = (ty0 <= 0) ? 0
                              : (int)((ty0 * (int64_t)ctx->dst_h + (int64_t)ctx->crop_h - 1) / (int64_t)ctx->crop_h);
    int dy_end   = (int)((ty1 * (int64_t)ctx->dst_h + (int64_t)ctx->crop_h - 1) / (int64_t)ctx->crop_h);
    if (dy_start < 0) dy_start = 0;
    if (dy_end > ctx->dst_h) dy_end = ctx->dst_h;
    if (dy_start >= dy_end) return 1u;

    /* 算出落入当前 MCU 矩形的目标列区间 [dx_start, dx_end) */
    const int64_t lx0 = (int64_t)left - (int64_t)ctx->crop_x;
    const int64_t rx1 = (int64_t)right + 1 - (int64_t)ctx->crop_x;
    if (rx1 <= 0) return 1u;
    int dx_start = (lx0 <= 0) ? 0
                              : (int)((lx0 * (int64_t)ctx->dst_w + (int64_t)ctx->crop_w - 1) / (int64_t)ctx->crop_w);
    int dx_end   = (int)((rx1 * (int64_t)ctx->dst_w + (int64_t)ctx->crop_w - 1) / (int64_t)ctx->crop_w);
    if (dx_start < 0) dx_start = 0;
    if (dx_end > ctx->dst_w) dx_end = ctx->dst_w;
    if (dx_start >= dx_end) return 1u;

    const uint8_t* rgb = (const uint8_t*)bitmap;
    for (int dy = dy_start; dy < dy_end; ++dy) {
        int sy = ctx->crop_y + (int)(((int64_t)dy * (int64_t)ctx->crop_h) / (int64_t)ctx->dst_h);
        if (sy < top) sy = top;
        if (sy > bottom) sy = bottom;
        const uint8_t* srow = rgb + (size_t)(sy - top) * (size_t)rw * 3u;
        uint16_t* drow = ctx->dst_rgb565 + (size_t)dy * (size_t)ctx->dst_w;

        for (int dx = dx_start; dx < dx_end; ++dx) {
            int sx = ctx->crop_x + (int)(((int64_t)dx * (int64_t)ctx->crop_w) / (int64_t)ctx->dst_w);
            if (sx < left) sx = left;
            if (sx > right) sx = right;
            const uint8_t* p = srow + (size_t)(sx - left) * 3u;
            drow[dx] = wp_rgb565_round(p[0], p[1], p[2]);
        }
    }
    return 1u;
}

static bool decode_jpeg_ctx(wp_jpg_ctx_t* ctx, int dst_w, int dst_h,
                            uint16_t* dst_rgb565, wallpaper_img_info_t* info) {
    void* work = malloc(WP_JPEG_WORK_BYTES);
    if (!work) return false;

    JDEC jd;
    if (jd_prepare(&jd, wp_jpg_infunc, work, (wp_jd_uint_t)WP_JPEG_WORK_BYTES, ctx) != JDR_OK) {
        free(work);
        return false;
    }

    if (jd.width == 0u || jd.height == 0u ||
        (int)jd.width > WP_IMG_MAX_SRC_DIM || (int)jd.height > WP_IMG_MAX_SRC_DIM) {
        free(work);
        return false;
    }

    /* 选择尽量大的预缩小倍数（要求缩小后仍 >= 目标宽高，保持清晰度） */
    uint8_t scale = 0u;
    for (uint8_t s = 3u; s >= 1u; --s) {
        const int sw = (int)(((jd.width - 1u) >> s) + 1u);
        const int sh = (int)(((jd.height - 1u) >> s) + 1u);
        if (sw >= dst_w && sh >= dst_h) {
            scale = s;
            break;
        }
    }

    ctx->eff_w = (int)(((jd.width - 1u) >> scale) + 1u);
    ctx->eff_h = (int)(((jd.height - 1u) >> scale) + 1u);
    ctx->dst_w = dst_w;
    ctx->dst_h = dst_h;
    ctx->dst_rgb565 = dst_rgb565;

    if (!wallpaper_image_calc_aspect_fill_crop(ctx->eff_w, ctx->eff_h, dst_w, dst_h,
                                               &ctx->crop_x, &ctx->crop_y,
                                               &ctx->crop_w, &ctx->crop_h)) {
        free(work);
        return false;
    }

    const JRESULT rc = jd_decomp(&jd, wp_jpg_outfunc, scale);
    free(work);
    if (rc != JDR_OK) return false;

    if (info) {
        info->fmt    = WP_IMG_FMT_JPEG;
        info->src_w  = (int)jd.width;
        info->src_h  = (int)jd.height;
        info->dst_w  = dst_w;
        info->dst_h  = dst_h;
        info->crop_x = ctx->crop_x << scale;
        info->crop_y = ctx->crop_y << scale;
        info->crop_w = ctx->crop_w << scale;
        info->crop_h = ctx->crop_h << scale;
        if (info->crop_x + info->crop_w > (int)jd.width) {
            info->crop_w = (int)jd.width - info->crop_x;
        }
        if (info->crop_y + info->crop_h > (int)jd.height) {
            info->crop_h = (int)jd.height - info->crop_y;
        }
    }
    return true;
}

/* ── 公共解码入口 ────────────────────────────────────────────────────────── */

bool wallpaper_image_decode_mem(const uint8_t* data, size_t len,
                                int dst_w, int dst_h,
                                uint16_t* dst_rgb565, size_t dst_cap_pixels,
                                wallpaper_img_info_t* info) {
    if (info) memset(info, 0, sizeof(*info));
    if (!data || len < 2u) return false;
    if (!validate_dst_params(dst_w, dst_h, dst_rgb565, dst_cap_pixels)) return false;

    const wallpaper_img_fmt_t fmt = wallpaper_image_detect_format(data, len);
    if (fmt == WP_IMG_FMT_BMP) {
        return decode_bmp_mem(data, len, dst_w, dst_h, dst_rgb565, info);
    }
    if (fmt == WP_IMG_FMT_JPEG) {
        wp_jpg_ctx_t ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.data = data;
        ctx.len  = len;
        return decode_jpeg_ctx(&ctx, dst_w, dst_h, dst_rgb565, info);
    }
    return false;
}

bool wallpaper_image_decode_file(const char* path,
                                 int dst_w, int dst_h,
                                 uint16_t* dst_rgb565, size_t dst_cap_pixels,
                                 wallpaper_img_info_t* info) {
    if (info) memset(info, 0, sizeof(*info));
    if (!path || path[0] == '\0') return false;
    if (!validate_dst_params(dst_w, dst_h, dst_rgb565, dst_cap_pixels)) return false;

    FILE* fp = fopen(path, "rb");
    if (!fp) return false;

    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    const long fsz = ftell(fp);
    if (fsz < 2L || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return false;
    }

    uint8_t magic[2] = {0, 0};
    if (fread(magic, 1, 2, fp) != 2u) {
        fclose(fp);
        return false;
    }

    const wallpaper_img_fmt_t fmt = wallpaper_image_detect_format(magic, sizeof(magic));
    bool ok = false;
    if (fmt == WP_IMG_FMT_BMP) {
        ok = decode_bmp_file(fp, (uint64_t)fsz, dst_w, dst_h, dst_rgb565, info);
    } else if (fmt == WP_IMG_FMT_JPEG) {
        if (fseek(fp, 0, SEEK_SET) == 0) {
            wp_jpg_ctx_t ctx;
            memset(&ctx, 0, sizeof(ctx));
            ctx.fp = fp;
            ok = decode_jpeg_ctx(&ctx, dst_w, dst_h, dst_rgb565, info);
        }
    }

    fclose(fp);
    return ok;
}
