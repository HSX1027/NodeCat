#ifndef CPET_FONT_PACK_FMT_H
#define CPET_FONT_PACK_FMT_H

/**
 * @file cpet_font_pack_fmt.h
 * @brief CyberPet S3 `font` 分区零拷贝二进制字库格式定义 (`CPFN` v1)
 *
 * 分区布局建议（位于低 16MB 可 mmap 区域）：
 *   font, data, 0x41, 0xC30000, 0x2C0000   (2.75 MB = 2,883,584 B)
 *   dict, data, 0x42, 0xEF0000, 0x40000    (256 KB  = 262,144 B)
 *
 * 零拷贝挂载方式：
 *   1. `esp_partition_mmap(fp, 0, fp->size, ESP_PARTITION_MMAP_DATA, &base, &hdl)`
 *   2. 校验 `hdr->magic == CPFN_MAGIC` && `hdr->version == CPFN_VERSION`
 *   3. 兼容旧自绘引擎：`font_cjk_mount_blob(base + hdr->cpft_off, hdr->cpft_size)`
 *   4. LVGL 8.4 零拷贝挂载（三套字号 16px/4bpp, 20px/2bpp, 26px/4bpp）：
 *      - `fdsc[i].glyph_bitmap = base + hdr->fonts[i].bitmap_off`
 *      - `fdsc[i].glyph_dsc    = (const lv_font_fmt_txt_glyph_dsc_t *)(base + hdr->fonts[i].glyph_dsc_off)`
 *      - 构建极小 RAM 数组 `cmaps[i][j].unicode_list = (const uint16_t *)(base + meta[j].unicode_list_off)`
 *      - `.get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt`, `.get_glyph_bitmap = lv_font_get_bitmap_fmt_txt`
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CPFN_MAGIC        0x4E465043u  /* "CPFN" little-endian */
#define CPFN_VERSION      1u
#define CPFN_FONT_COUNT   3u
#define CPFN_MAX_PART_SZ  0x2C0000u    /* 2.75 MB = 2,883,584 B */
#define CPFN_BITMAP_MAX   1048575u     /* LVGL 8.4 默认 20-bit bitmap_index 上限 */

typedef struct __attribute__((packed)) {
    uint32_t range_start;
    uint16_t range_length;
    uint16_t glyph_id_start;
    uint16_t list_length;
    uint8_t  type;             /* 0=FORMAT0_FULL, 1=SPARSE_FULL, 2=FORMAT0_TINY, 3=SPARSE_TINY */
    uint8_t  reserved;
    uint32_t unicode_list_off; /* 相对包头偏移 (4B 对齐)；0 表示 NULL */
} cpfn_cmap_meta_t;            /* 16 bytes */

typedef struct __attribute__((packed)) {
    uint32_t px_size;          /* 16 / 20 / 26 */
    uint32_t bpp;              /* 4 / 2 / 4 */
    uint32_t line_height;      /* ascent + descent */
    uint32_t base_line;        /* descent */
    uint32_t glyph_count;      /* 有效字形数（不含保留 glyph_id=0） */
    uint32_t cmap_count;       /* cpfn_cmap_meta_t 数组元素数 */
    uint32_t bitmap_off;       /* 相对包头偏移 (4B 对齐) */
    uint32_t bitmap_bytes;     /* 严格 <= CPFN_BITMAP_MAX */
    uint32_t glyph_dsc_off;    /* 指向 lv_font_fmt_txt_glyph_dsc_t[glyph_count + 1] (4B 对齐) */
    uint32_t cmap_meta_off;    /* 指向 cpfn_cmap_meta_t[cmap_count] (4B 对齐) */
} cpfn_font_entry_t;           /* 40 bytes */

typedef struct __attribute__((packed)) {
    uint32_t magic;            /* CPFN_MAGIC */
    uint16_t version;          /* CPFN_VERSION */
    uint16_t font_count;       /* CPFN_FONT_COUNT (3) */
    uint32_t total_bytes;      /* 整个 font_pack.bin 精确字节数 */
    uint32_t cpft_off;         /* 内嵌 font16.cpft 偏移 (4B 对齐) */
    uint32_t cpft_size;        /* 内嵌 font16.cpft 字节数 */
    uint32_t crc32;            /* 从 offset 32 (fonts[] 起) 到 total_bytes 的 CRC32 */
    uint32_t reserved;
    uint32_t reserved2;
    cpfn_font_entry_t fonts[CPFN_FONT_COUNT];
} cpfn_header_t;               /* 32 + 120 = 152 bytes */

#ifdef __cplusplus
}
#endif

#endif /* CPET_FONT_PACK_FMT_H */
