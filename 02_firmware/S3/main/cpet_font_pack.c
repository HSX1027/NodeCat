/**
 * @file cpet_font_pack.c
 * @brief CyberPet S3 `font` 分区 (`CPFN` v1) 零拷贝 mmap 挂载至 LVGL 8.4 字体
 */
#include "cpet_font_pack.h"
#include "cpet_font_pack_fmt.h"
#include "ui_lvgl/fonts/cpet_fonts.h"

#include "esp_crc.h"
#include "esp_log.h"
#include "src/font/lv_font_fmt_txt.h"

#include <stdlib.h>
#include <string.h>

#if defined(LV_FONT_FMT_TXT_LARGE) && (LV_FONT_FMT_TXT_LARGE != 0)
#error "CPFN zero-copy glyph_dsc requires LV_FONT_FMT_TXT_LARGE == 0"
#endif

_Static_assert(sizeof(lv_font_fmt_txt_glyph_dsc_t) == 8,
               "LVGL lv_font_fmt_txt_glyph_dsc_t must be 8 bytes");
_Static_assert(sizeof(cpfn_cmap_meta_t) == 16, "cpfn_cmap_meta_t size mismatch");
_Static_assert(sizeof(cpfn_font_entry_t) == 40, "cpfn_font_entry_t size mismatch");
_Static_assert(sizeof(cpfn_header_t) == 152, "cpfn_header_t size mismatch");

static const char *TAG = "FONT_PACK";

static bool fallback_only_get_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc_out,
                                        uint32_t unicode_letter, uint32_t unicode_letter_next)
{
    (void)font;
    (void)dsc_out;
    (void)unicode_letter;
    (void)unicode_letter_next;
    return false;
}

static const uint8_t *fallback_only_get_glyph_bitmap(const lv_font_t *font, uint32_t unicode_letter)
{
    (void)font;
    (void)unicode_letter;
    return NULL;
}

/* 启动前及挂载失败时自动走 Montserrat fallback，绝不触发 NULL 函数指针崩溃 */
lv_font_t cpet_font_cn_16 = {
    .get_glyph_dsc = fallback_only_get_glyph_dsc,
    .get_glyph_bitmap = fallback_only_get_glyph_bitmap,
    .line_height = 16,
    .base_line = 3,
    .subpx = LV_FONT_SUBPX_NONE,
    .underline_position = -2,
    .underline_thickness = 1,
    .dsc = NULL,
    .fallback = &lv_font_montserrat_16,
#if LV_USE_USER_DATA
    .user_data = NULL,
#endif
};

lv_font_t cpet_font_cn_20 = {
    .get_glyph_dsc = fallback_only_get_glyph_dsc,
    .get_glyph_bitmap = fallback_only_get_glyph_bitmap,
    .line_height = 20,
    .base_line = 4,
    .subpx = LV_FONT_SUBPX_NONE,
    .underline_position = -2,
    .underline_thickness = 1,
    .dsc = NULL,
    .fallback = &lv_font_montserrat_20,
#if LV_USE_USER_DATA
    .user_data = NULL,
#endif
};

lv_font_t cpet_font_cn_26 = {
    .get_glyph_dsc = fallback_only_get_glyph_dsc,
    .get_glyph_bitmap = fallback_only_get_glyph_bitmap,
    .line_height = 26,
    .base_line = 5,
    .subpx = LV_FONT_SUBPX_NONE,
    .underline_position = -2,
    .underline_thickness = 1,
    .dsc = NULL,
    .fallback = &lv_font_montserrat_26,
#if LV_USE_USER_DATA
    .user_data = NULL,
#endif
};

static lv_font_fmt_txt_dsc_t s_fdsc[CPFN_FONT_COUNT];
static lv_font_fmt_txt_glyph_cache_t s_cache[CPFN_FONT_COUNT];
static lv_font_fmt_txt_cmap_t *s_cmaps[CPFN_FONT_COUNT] = { NULL, NULL, NULL };
static const void *s_cpft_ptr = NULL;
static size_t s_cpft_len = 0;
static bool s_mounted = false;

bool cpet_font_pack_mount(const void *blob, size_t len)
{
    if (!blob || len < sizeof(cpfn_header_t)) {
        return false;
    }

    const uint8_t *base = (const uint8_t *)blob;
    const cpfn_header_t *hdr = (const cpfn_header_t *)blob;
    if (hdr->magic != CPFN_MAGIC || hdr->version != CPFN_VERSION ||
        hdr->font_count != CPFN_FONT_COUNT) {
        return false;
    }
    if (hdr->total_bytes < sizeof(cpfn_header_t) ||
        hdr->total_bytes > len ||
        hdr->total_bytes > CPFN_MAX_PART_SZ) {
        ESP_LOGE(TAG, "CPFN total_bytes 非法: %lu (part=%u)",
                 (unsigned long)hdr->total_bytes, (unsigned)len);
        return false;
    }

    const uint32_t calc_crc = esp_crc32_le(0u, base + 32u, hdr->total_bytes - 32u);
    if (calc_crc != hdr->crc32) {
        ESP_LOGE(TAG, "CPFN CRC32 校验失败: calc=0x%08lX expect=0x%08lX",
                 (unsigned long)calc_crc, (unsigned long)hdr->crc32);
        return false;
    }

    if (hdr->cpft_size > 0u) {
        if ((hdr->cpft_off & 3u) != 0u ||
            hdr->cpft_off > hdr->total_bytes ||
            hdr->cpft_size > (hdr->total_bytes - hdr->cpft_off)) {
            ESP_LOGE(TAG, "CPFN 内嵌 CPFT 越界: off=%lu size=%lu",
                     (unsigned long)hdr->cpft_off, (unsigned long)hdr->cpft_size);
            return false;
        }
    }

    static const uint32_t kExpectedPx[CPFN_FONT_COUNT] = { 16u, 20u, 26u };
    lv_font_fmt_txt_cmap_t *staged_cmaps[CPFN_FONT_COUNT] = { NULL, NULL, NULL };

    for (uint32_t i = 0; i < CPFN_FONT_COUNT; ++i) {
        const cpfn_font_entry_t *fe = &hdr->fonts[i];
        if (fe->px_size != kExpectedPx[i] ||
            !(fe->bpp == 1u || fe->bpp == 2u || fe->bpp == 4u || fe->bpp == 8u) ||
            fe->bitmap_bytes > CPFN_BITMAP_MAX ||
            fe->cmap_count == 0u || fe->cmap_count > 511u) {
            ESP_LOGE(TAG, "CPFN font[%lu] 参数非法: px=%lu bpp=%lu bmp=%lu cmaps=%lu",
                     (unsigned long)i, (unsigned long)fe->px_size,
                     (unsigned long)fe->bpp, (unsigned long)fe->bitmap_bytes,
                     (unsigned long)fe->cmap_count);
            goto fail;
        }
        if ((fe->bitmap_off & 3u) != 0u ||
            (fe->glyph_dsc_off & 3u) != 0u ||
            (fe->cmap_meta_off & 3u) != 0u ||
            fe->bitmap_off > hdr->total_bytes ||
            fe->bitmap_bytes > (hdr->total_bytes - fe->bitmap_off) ||
            fe->glyph_dsc_off > hdr->total_bytes ||
            ((uint64_t)fe->glyph_count + 1ULL) * sizeof(lv_font_fmt_txt_glyph_dsc_t) >
                (uint64_t)(hdr->total_bytes - fe->glyph_dsc_off) ||
            fe->cmap_meta_off > hdr->total_bytes ||
            (uint64_t)fe->cmap_count * sizeof(cpfn_cmap_meta_t) >
                (uint64_t)(hdr->total_bytes - fe->cmap_meta_off)) {
            ESP_LOGE(TAG, "CPFN font[%lu] 段越界/未对齐", (unsigned long)i);
            goto fail;
        }

        staged_cmaps[i] = (lv_font_fmt_txt_cmap_t *)calloc(
            fe->cmap_count, sizeof(lv_font_fmt_txt_cmap_t));
        if (!staged_cmaps[i]) {
            ESP_LOGE(TAG, "CPFN cmap 内存分配失败 (cnt=%lu)", (unsigned long)fe->cmap_count);
            goto fail;
        }

        const cpfn_cmap_meta_t *meta = (const cpfn_cmap_meta_t *)(base + fe->cmap_meta_off);
        for (uint32_t j = 0; j < fe->cmap_count; ++j) {
            if (meta[j].type != LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY &&
                meta[j].type != LV_FONT_FMT_TXT_CMAP_SPARSE_TINY) {
                ESP_LOGE(TAG, "CPFN font[%lu] cmap[%lu] 不支持类型 %u",
                         (unsigned long)i, (unsigned long)j, (unsigned)meta[j].type);
                goto fail;
            }
            const uint16_t *ulist = NULL;
            if (meta[j].unicode_list_off != 0u) {
                if ((meta[j].unicode_list_off & 1u) != 0u ||
                    meta[j].unicode_list_off > hdr->total_bytes ||
                    (uint64_t)meta[j].list_length * sizeof(uint16_t) >
                        (uint64_t)(hdr->total_bytes - meta[j].unicode_list_off)) {
                    ESP_LOGE(TAG, "CPFN font[%lu] cmap[%lu] unicode_list 越界",
                             (unsigned long)i, (unsigned long)j);
                    goto fail;
                }
                ulist = (const uint16_t *)(base + meta[j].unicode_list_off);
            } else if (meta[j].type == LV_FONT_FMT_TXT_CMAP_SPARSE_TINY &&
                       meta[j].list_length > 0u) {
                ESP_LOGE(TAG, "CPFN font[%lu] cmap[%lu] SPARSE_TINY 缺少 unicode_list",
                         (unsigned long)i, (unsigned long)j);
                goto fail;
            }

            staged_cmaps[i][j].range_start = meta[j].range_start;
            staged_cmaps[i][j].range_length = meta[j].range_length;
            staged_cmaps[i][j].glyph_id_start = meta[j].glyph_id_start;
            staged_cmaps[i][j].unicode_list = ulist;
            staged_cmaps[i][j].glyph_id_ofs_list = NULL;
            staged_cmaps[i][j].list_length = meta[j].list_length;
            staged_cmaps[i][j].type = meta[j].type;
        }
    }

    lv_font_t *targets[CPFN_FONT_COUNT] = {
        &cpet_font_cn_16, &cpet_font_cn_20, &cpet_font_cn_26
    };
    const lv_font_t *fallbacks[CPFN_FONT_COUNT] = {
        &lv_font_montserrat_16, &lv_font_montserrat_20, &lv_font_montserrat_26
    };

    for (uint32_t i = 0; i < CPFN_FONT_COUNT; ++i) {
        const cpfn_font_entry_t *fe = &hdr->fonts[i];
        lv_font_fmt_txt_cmap_t *old = s_cmaps[i];
        s_cmaps[i] = staged_cmaps[i];
        staged_cmaps[i] = NULL;
        if (old) free(old);

        memset(&s_cache[i], 0, sizeof(s_cache[i]));
        memset(&s_fdsc[i], 0, sizeof(s_fdsc[i]));
        s_fdsc[i].glyph_bitmap = base + fe->bitmap_off;
        s_fdsc[i].glyph_dsc = (const lv_font_fmt_txt_glyph_dsc_t *)(base + fe->glyph_dsc_off);
        s_fdsc[i].cmaps = s_cmaps[i];
        s_fdsc[i].kern_dsc = NULL;
        s_fdsc[i].kern_scale = 0;
        s_fdsc[i].cmap_num = (uint16_t)fe->cmap_count;
        s_fdsc[i].bpp = (uint16_t)fe->bpp;
        s_fdsc[i].kern_classes = 0;
        s_fdsc[i].bitmap_format = LV_FONT_FMT_TXT_PLAIN;
        s_fdsc[i].cache = &s_cache[i];

        targets[i]->line_height = (lv_coord_t)fe->line_height;
        targets[i]->base_line = (lv_coord_t)fe->base_line;
        targets[i]->subpx = LV_FONT_SUBPX_NONE;
        targets[i]->underline_position = (fe->px_size >= 24u) ? -2 : -1;
        targets[i]->underline_thickness = 1;
        targets[i]->dsc = &s_fdsc[i];
        targets[i]->fallback = fallbacks[i];
        __sync_synchronize();
        targets[i]->get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt;
        targets[i]->get_glyph_bitmap = lv_font_get_bitmap_fmt_txt;
    }

    s_cpft_ptr = (hdr->cpft_size > 0u) ? (base + hdr->cpft_off) : NULL;
    s_cpft_len = (size_t)hdr->cpft_size;
    s_mounted = true;

    ESP_LOGI(TAG, "CPFN 零拷贝字库已挂载: %lu B (16/20/26px=%lu/%lu/%lu glyphs, cpft=%u B)",
             (unsigned long)hdr->total_bytes,
             (unsigned long)hdr->fonts[0].glyph_count,
             (unsigned long)hdr->fonts[1].glyph_count,
             (unsigned long)hdr->fonts[2].glyph_count,
             (unsigned)s_cpft_len);
    return true;

fail:
    for (uint32_t i = 0; i < CPFN_FONT_COUNT; ++i) {
        if (staged_cmaps[i]) {
            free(staged_cmaps[i]);
        }
    }
    return false;
}

bool cpet_font_pack_get_cpft(const void **out_ptr, size_t *out_len)
{
    if (!s_mounted || !s_cpft_ptr || s_cpft_len == 0u) {
        return false;
    }
    if (out_ptr) *out_ptr = s_cpft_ptr;
    if (out_len) *out_len = s_cpft_len;
    return true;
}

bool cpet_font_pack_is_mounted(void)
{
    return s_mounted;
}
