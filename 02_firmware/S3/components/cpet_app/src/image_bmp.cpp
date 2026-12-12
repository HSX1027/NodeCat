/**
 * @file image_bmp.cpp
 * @brief BMP → RGB565（纯逻辑）。支持范围与划界理由见头文件。
 */
#include "image_bmp.h"
#include <string.h>

/* BMP 头字段偏移（Windows BITMAPINFOHEADER，DIB 头 40 字节）。
 * 全部小端。写成常量而不是魔法数，是因为下面要逐字段做"够不够长"的检查 ——
 * 用魔法数很容易在某一处漏掉一个边界。 */
#define BMP_OFF_SIG        0    /* 2 字节 "BM" */
#define BMP_OFF_DATA_OFF  10    /* 4 字节：像素数据相对文件头偏移 */
#define BMP_OFF_DIB_SIZE  14    /* 4 字节：DIB 头尺寸 */
#define BMP_OFF_WIDTH     18    /* 4 字节：有符号 */
#define BMP_OFF_HEIGHT    22    /* 4 字节：有符号（负 = 自上而下） */
#define BMP_OFF_PLANES    26    /* 2 字节 */
#define BMP_OFF_BITDEPTH  28    /* 2 字节 */
#define BMP_OFF_COMPRESS  30    /* 4 字节 */
#define BMP_OFF_PALCOUNT  46    /* 4 字节：调色板颜色数（0 = 按位深推） */
#define BMP_FILE_HEADER   14
#define BMP_DIB_CORE12    12    /* OS/2 1.x */
#define BMP_DIB_INFO40    40
#define BMP_DIB_V4        108
#define BMP_DIB_V5        124

/** 硬上限：`media_download_core` 的单图上限是 4 MB，但**解码要占内存**。
 * 一张 24 位 4 MB 的图约 140 万像素 ⇒ RGB565 要 2.8 MB，PSRAM 放得下，
 * 但主画布只有 410x502。所以这里限制到"比画布大得多的合理值"，
 * 由下游的 fit 去缩小。取 4096x4096 是"任何真正的表情包/照片都够"的量级。 */
#define BMP_MAX_DIM 4096

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int32_t rd32s(const uint8_t* p) { return (int32_t)rd32(p); }

const char* img_bmp_error_name(img_bmp_error_t e) {
  switch (e) {
    case IMG_BMP_OK:               return "ok";
    case IMG_BMP_ERR_NULL:         return "null_argument";
    case IMG_BMP_ERR_TRUNCATED:    return "truncated";
    case IMG_BMP_ERR_SIGNATURE:    return "not_bmp";
    case IMG_BMP_ERR_DIB_SIZE:     return "unsupported_dib_header";
    case IMG_BMP_ERR_BIT_DEPTH:    return "unsupported_bit_depth";
    case IMG_BMP_ERR_COMPRESSION:  return "unsupported_compression";
    case IMG_BMP_ERR_DIMENSIONS:   return "bad_dimensions";
    case IMG_BMP_ERR_OUT_TOO_SMALL:return "output_too_small";
    case IMG_BMP_ERR_PALETTE:      return "missing_palette";
    default:                       return "?";
  }
}

uint16_t img_bmp_rgb565(uint8_t r, uint8_t g, uint8_t b) {
  /* 四舍五入而不是右移截断：直接 `r >> 3` 会把 255 变成 31（对），
   * 但把 7 变成 0（错，应最接近 0 与 1 的边界）—— 平均偏暗半个色阶，
   * 在"很多浅色小图"上会看得出来。加半个量化步长再除。 */
  const uint16_t r5 = (uint16_t)(((uint32_t)r * 31u + 127u) / 255u);
  const uint16_t g6 = (uint16_t)(((uint32_t)g * 63u + 127u) / 255u);
  const uint16_t b5 = (uint16_t)(((uint32_t)b * 31u + 127u) / 255u);
  return (uint16_t)((r5 << 11) | (g6 << 5) | b5);
}

/** 行字节数（含 4 字节对齐填充）。**这是 BMP 最容易错的地方**：
 *  每行都按 4 字节对齐补零，不是整个像素数组对齐。
 *  漏掉填充会让每一行逐渐偏移，表现为图像**斜切**。 */
static size_t bmp_row_bytes(int width, int bit_depth) {
  const size_t bits = (size_t)width * (size_t)bit_depth;
  return ((bits + 31u) / 32u) * 4u;
}

img_bmp_error_t img_bmp_decode_scaled(const uint8_t* data, size_t len,
                                      int dst_w, int dst_h,
                                      uint16_t* out, size_t out_cap,
                                      img_bmp_info_t* info) {
  if (info) { info->width = 0; info->height = 0; info->top_down = 0; info->out_pixels = 0; }
  if (!data || !out) return IMG_BMP_ERR_NULL;
  if (dst_w <= 0 || dst_h <= 0) return IMG_BMP_ERR_DIMENSIONS;
  if (len < BMP_FILE_HEADER) return IMG_BMP_ERR_TRUNCATED;

  if (data[0] != 'B' || data[1] != 'M') return IMG_BMP_ERR_SIGNATURE;

  const uint32_t dib_size = rd32(data + BMP_OFF_DIB_SIZE);
  /* OS/2 1.x 头是 12 字节且**字段布局不同**（宽高是 16 位）。
   * 混着解会读出完全错误的尺寸 —— 宁可明确拒绝。 */
  if (dib_size == BMP_DIB_CORE12) return IMG_BMP_ERR_DIB_SIZE;
  if (dib_size != BMP_DIB_INFO40 && dib_size != BMP_DIB_V4 && dib_size != BMP_DIB_V5) {
    return IMG_BMP_ERR_DIB_SIZE;
  }
  if (len < BMP_FILE_HEADER + dib_size) return IMG_BMP_ERR_TRUNCATED;

  const int32_t raw_w = rd32s(data + BMP_OFF_WIDTH);
  const int32_t raw_h = rd32s(data + BMP_OFF_HEIGHT);
  if (raw_w <= 0 || raw_h == 0) return IMG_BMP_ERR_DIMENSIONS;
  /* 高度为负 = 自上而下；取绝对值当高度。 */
  const int width = (int)raw_w;
  const int top_down = (raw_h < 0) ? 1 : 0;
  const int32_t ah = (raw_h < 0) ? -raw_h : raw_h;
  if (ah > BMP_MAX_DIM || width > BMP_MAX_DIM) return IMG_BMP_ERR_DIMENSIONS;
  const int height = (int)ah;

  const uint16_t bit_depth = rd16(data + BMP_OFF_BITDEPTH);
  const uint32_t compress = rd32(data + BMP_OFF_COMPRESS);
  /* 只接受 BI_RGB(0)。RLE4/RLE8 需要状态机，且这些文件极罕见 ——
   * 宁可拒绝，也不要"看起来解出来了但内容是错的"。 */
  if (compress != 0) return IMG_BMP_ERR_COMPRESSION;

  /* ⚠️ 需要的是**目的**像素数，不是源像素数 —— 这正是"直接按目标尺寸解码"
   *    能省内存的原因：一张 2000x2000 的图缩到 200x200，缓冲只要 4 万像素。 */
  const size_t need_px = (size_t)dst_w * (size_t)dst_h;
  if (need_px == 0) return IMG_BMP_ERR_DIMENSIONS;
  if (out_cap < need_px) return IMG_BMP_ERR_OUT_TOO_SMALL;

  const uint32_t data_off = rd32(data + BMP_OFF_DATA_OFF);
  const size_t row_bytes = bmp_row_bytes(width, bit_depth);
  if ((size_t)data_off + row_bytes * (size_t)height > len) return IMG_BMP_ERR_TRUNCATED;

  /* ── 8 位调色板 ───────────────────────────────────────────────────── */
  uint16_t palette[256];
  int palette_n = 0;
  if (bit_depth == 8) {
    uint32_t used = rd32(data + BMP_OFF_PALCOUNT);
    if (used == 0) used = 256;                 /* 0 = 按位深推满 */
    if (used > 256) used = 256;
    const size_t pal_off = BMP_FILE_HEADER + dib_size;
    if (pal_off + (size_t)used * 4u > len) return IMG_BMP_ERR_PALETTE;
    for (uint32_t i = 0; i < used; ++i) {
      const uint8_t* e = data + pal_off + (size_t)i * 4u;
      /* 调色板项是 BGRA（第 4 字节保留/alpha） */
      palette[i] = img_bmp_rgb565(e[2], e[1], e[0]);
    }
    palette_n = (int)used;
  } else if (bit_depth != 24 && bit_depth != 32) {
    return IMG_BMP_ERR_BIT_DEPTH;
  }

  /* ── 逐**目的**行转换 + 最近邻取样 ────────────────────────────────────
   *
   * 取样公式 `sy = (dy * height) / dst_h` 在 `dst_h == height` 时**恒等**
   * （取值恰好是 0,1,2,...），所以"不缩放"是缩放的一个特例，
   * 既有行为逐像素不变 —— 这一点由 T27 的原有用例守着。 */
  for (int dy = 0; dy < dst_h; ++dy) {
    const int src_y = (int)(((int64_t)dy * height) / dst_h);
    /* 文件里的行序：自下而上时，第一行在最后。 */
    const int file_row = top_down ? src_y : (height - 1 - src_y);
    const uint8_t* srow = data + data_off + (size_t)file_row * row_bytes;
    uint16_t* drow = out + (size_t)dy * (size_t)dst_w;

    if (bit_depth == 24) {
      for (int dx = 0; dx < dst_w; ++dx) {
        const int src_x = (int)(((int64_t)dx * width) / dst_w);
        const uint8_t* p = srow + (size_t)src_x * 3u;      /* BGR */
        drow[dx] = img_bmp_rgb565(p[2], p[1], p[0]);
      }
    } else if (bit_depth == 32) {
      for (int dx = 0; dx < dst_w; ++dx) {
        const int src_x = (int)(((int64_t)dx * width) / dst_w);
        const uint8_t* p = srow + (size_t)src_x * 4u;      /* BGRA，忽略 A */
        drow[dx] = img_bmp_rgb565(p[2], p[1], p[0]);
      }
    } else {                                                /* 8 位索引 */
      for (int dx = 0; dx < dst_w; ++dx) {
        const int src_x = (int)(((int64_t)dx * width) / dst_w);
        const uint8_t idx = srow[src_x];
        if ((int)idx >= palette_n) return IMG_BMP_ERR_PALETTE;
        drow[dx] = palette[idx];
      }
    }
  }

  if (info) {
    info->width = width;
    info->height = height;
    info->top_down = top_down;
    info->out_pixels = (int)need_px;
  }
  return IMG_BMP_OK;
}

/* 等尺寸包装：`img_bmp_decode()` 就是"缩放到源尺寸"。
 * 保留它是因为绝大多数调用方只想要"原样解出来"，
 * 而多写两个参数容易传错（顺序是 dst_w, dst_h —— 手滑写反在方图上不会报错）。 */
img_bmp_error_t img_bmp_decode(const uint8_t* data, size_t len,
                               uint16_t* out, size_t out_cap,
                               img_bmp_info_t* info) {
  /* 需要先知道源尺寸，所以这里探一次头 —— 复用同一套校验，
   * 避免"包装函数自己再实现一遍校验"而出现两套判据。 */
  if (!data || !out) return IMG_BMP_ERR_NULL;
  if (len < BMP_FILE_HEADER) return IMG_BMP_ERR_TRUNCATED;
  if (data[0] != 'B' || data[1] != 'M') return IMG_BMP_ERR_SIGNATURE;
  const int32_t raw_w = (int32_t)rd32(data + BMP_OFF_WIDTH);
  const int32_t raw_h = (int32_t)rd32(data + BMP_OFF_HEIGHT);
  if (raw_w <= 0 || raw_h == 0) return IMG_BMP_ERR_DIMENSIONS;
  const int32_t ah = (raw_h < 0) ? -raw_h : raw_h;
  return img_bmp_decode_scaled(data, len, (int)raw_w, (int)ah, out, out_cap, info);
}
/* 只读头的尺寸探测。**刻意不碰像素** —— 见头文件里为什么必须有它。
 * 校验范围与 `img_bmp_decode_scaled()` 的头部部分**保持一致**：
 * 若这里放过的头在解码时会被拒，调用方就会先算出一个目的尺寸、
 * 再去解码才发现不行，多绕一圈。 */
img_bmp_error_t img_bmp_peek_size(const uint8_t* data, size_t len,
                                  int* out_w, int* out_h, int* out_top_down) {
  if (out_w) *out_w = 0;
  if (out_h) *out_h = 0;
  if (out_top_down) *out_top_down = 0;
  if (!data) return IMG_BMP_ERR_NULL;
  if (len < BMP_FILE_HEADER) return IMG_BMP_ERR_TRUNCATED;
  if (data[0] != 'B' || data[1] != 'M') return IMG_BMP_ERR_SIGNATURE;

  const uint32_t dib_size = rd32(data + BMP_OFF_DIB_SIZE);
  if (dib_size == BMP_DIB_CORE12) return IMG_BMP_ERR_DIB_SIZE;
  if (dib_size != BMP_DIB_INFO40 && dib_size != BMP_DIB_V4 && dib_size != BMP_DIB_V5) {
    return IMG_BMP_ERR_DIB_SIZE;
  }
  if (len < BMP_FILE_HEADER + dib_size) return IMG_BMP_ERR_TRUNCATED;

  const int32_t raw_w = rd32s(data + BMP_OFF_WIDTH);
  const int32_t raw_h = rd32s(data + BMP_OFF_HEIGHT);
  if (raw_w <= 0 || raw_h == 0) return IMG_BMP_ERR_DIMENSIONS;
  const int32_t ah = (raw_h < 0) ? -raw_h : raw_h;
  if (ah > BMP_MAX_DIM || raw_w > BMP_MAX_DIM) return IMG_BMP_ERR_DIMENSIONS;

  if (out_w) *out_w = (int)raw_w;
  if (out_h) *out_h = (int)ah;
  if (out_top_down) *out_top_down = (raw_h < 0) ? 1 : 0;
  return IMG_BMP_OK;
}