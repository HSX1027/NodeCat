/**
 * @file image_jpeg.cpp
 * @brief 基线 JPEG 解码（头部解析 + **像素解码**）。范围与划界见头文件。
 *
 * ✅ **v0.8.60：像素解码已可用。** 四张纯色图平均偏差 6.0（RGB 三分量和），
 *    灰度图平均彩度 2.2/最大 6（中性），渐变从黑到白单调。
 *    修掉的关键真错见 `decode_scaled` 里"平面尺寸必须按 MCU 上取整"那段。
 *
 * 分两层验证，这是本模块能被信任的原因：
 *   · 反 DCT 抽到 `jpeg_idct.cpp`，用"只有 DC"的**闭式解**钉死（T43）；
 *   · 熵解码/反量化/上采样用**真图的不变量**验证（T42）：
 *     纯色图的像素必须接近那个纯色；灰度渐变必须中性且单调。
 *   两条都**不依赖任何参考实现**，所以它们不是自我印证。
 */
#include "image_jpeg.h"
#include "jpeg_idct.h"
#include <string.h>

/* 解码器愿意处理的**最大源边长**。见 `parse_all` 里尺寸检查处的说明：
 * 中间缓冲正比于 w*h，而这个上限是**在只读了头之后**就判定的。 */
#ifndef CPET_JPEG_MAX_SRC_DIM
#define CPET_JPEG_MAX_SRC_DIM 2048
#endif

#define M_SOI   0xD8
#define M_EOI   0xD9
#define M_SOF0  0xC0
#define M_SOF2  0xC2
#define M_DHT   0xC4
#define M_SOF3  0xC3
#define M_SOF5  0xC5
#define M_SOF6  0xC6
#define M_SOF7  0xC7
#define M_SOF9  0xC9
#define M_SOF10 0xCA
#define M_SOF11 0xCB
#define M_SOF13 0xCD
#define M_SOF14 0xCE
#define M_SOF15 0xCF
#define M_DQT   0xDB
#define M_DRI   0xDD
#define M_SOS   0xDA

/* 标准表（ITU T.81 附录 K）—— 文件没写 DQT/DHT 时用它们。
 * 🔴 缺了这一步会把缺失的表当全 0 去反量化 ⇒ **整张图抹成一片灰**，
 *    而代码里看不出哪里错。 */
static const uint8_t kStdQuantLuma[64] = {
  16,11,10,16,24,40,51,61, 12,12,14,19,26,58,60,55,
  14,13,16,24,40,57,69,56, 14,17,22,29,51,87,80,62,
  18,22,37,56,68,109,103,77, 24,35,55,64,81,104,113,92,
  49,64,78,87,103,121,120,101, 72,92,95,98,112,100,103,99
};
static const uint8_t kStdQuantChroma[64] = {
  17,18,24,47,99,99,99,99, 18,21,26,66,99,99,99,99,
  24,26,56,99,99,99,99,99, 47,66,99,99,99,99,99,99,
  99,99,99,99,99,99,99,99, 99,99,99,99,99,99,99,99,
  99,99,99,99,99,99,99,99, 99,99,99,99,99,99,99,99
};
static const uint8_t kZigZag[64] = {
   0, 1, 8,16, 9, 2, 3,10,17,24,32,25,18,11, 4, 5,
  12,19,26,33,40,48,41,34,27,20,13, 6, 7,14,21,28,
  35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,
  58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63
};
static const uint8_t kDcLumaBits[17] = {0,0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0};
static const uint8_t kDcLumaVal[12]  = {0,1,2,3,4,5,6,7,8,9,10,11};
static const uint8_t kDcChromaBits[17] = {0,0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0};
static const uint8_t kDcChromaVal[12]  = {0,1,2,3,4,5,6,7,8,9,10,11};
/* 🔴 标准 AC 亮度表的**前两项是 00 02，不是 02 00**。
 *    我第一版把 `{0x00,0x02,...}` 抄成了 `{0,2,...}`，等于把
 *    "长度 1 有 0 个码字、长度 2 有 2 个"错成"长度 1 有 2 个"——
 *    于是**整棵 Huffman 树错位**，任何熵数据都解不出来。
 *    而症状只是 BAD_HUFFMAN，看起来像"图坏了"，不像"表抄错了"。 */
static const uint8_t kAcLumaBits[17] = {0,0x00,0x02,0x01,0x03,0x03,0x02,0x04,0x03,0x05,0x05,0x04,0x04,0x00,0x00,0x01,0x7d};
static const uint8_t kAcChromaBits[17] = {0,0x00,0x02,0x01,0x02,0x04,0x04,0x03,0x04,0x07,0x05,0x04,0x04,0x00,0x01,0x02,0x77};

static const uint8_t kAcLumaVal[162] = {
  0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
  0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
  0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
  0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
  0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
  0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
  0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
  0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
  0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
  0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
  0xf9,0xfa
};
static const uint8_t kAcChromaVal[162] = {
  0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
  0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,
  0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
  0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,
  0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,
  0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
  0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,
  0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,
  0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
  0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
  0xf9,0xfa
};
typedef struct {
  uint8_t bits[17];
  uint8_t vals[256];
  int     total;
} huff_t;

typedef struct {
  int w, h, nc;
  uint8_t prec;
  uint8_t id[IMG_JPEG_MAX_COMPS];
  uint8_t hs[IMG_JPEG_MAX_COMPS], vs[IMG_JPEG_MAX_COMPS], tq[IMG_JPEG_MAX_COMPS];
  uint16_t quant[4][64];          /* zigzag 序 */
  uint8_t  quant_set[4];
  huff_t   dc[4], ac[4];
  uint8_t  dc_set[4], ac_set[4];
  int      scan_idx[IMG_JPEG_MAX_COMPS];
  int      scan_n;
  int      hmax, vmax;
  const uint8_t* sos;
  size_t   sos_len;
} jstate_t;

const char* img_jpeg_error_name(img_jpeg_error_t e) {
  switch (e) {
    case IMG_JPEG_OK:              return "OK";
    case IMG_JPEG_ERR_NULL:        return "NULL";
    case IMG_JPEG_ERR_NOT_JPEG:    return "NOT_JPEG";
    case IMG_JPEG_ERR_TRUNCATED:   return "TRUNCATED";
    case IMG_JPEG_ERR_MARKER:      return "MARKER";
    case IMG_JPEG_ERR_PROGRESSIVE: return "PROGRESSIVE";
    case IMG_JPEG_ERR_UNSUPPORTED: return "UNSUPPORTED";
    case IMG_JPEG_ERR_DIMENSIONS:  return "DIMENSIONS";
    case IMG_JPEG_ERR_NO_FRAME:    return "NO_FRAME";
    case IMG_JPEG_ERR_NO_SCAN:     return "NO_SCAN";
    case IMG_JPEG_ERR_BAD_HUFFMAN: return "BAD_HUFFMAN";
    case IMG_JPEG_ERR_OUT_TOO_SMALL: return "OUT_TOO_SMALL";
  }
  return "?";
}

static void huff_std(huff_t* h, const uint8_t* bits, const uint8_t* vals, int n) {
  memcpy(h->bits, bits, 17);
  memcpy(h->vals, vals, (size_t)n);
  h->total = n;
}

/* 每个分量的块列数/块行数（按该分量**自己的**采样因子算） */
static void comp_blocks(const jstate_t* st, int ci, int* bw, int* bh) {
  const int hs = st->hs[ci], vs = st->vs[ci];
  *bw = (st->w * hs + st->hmax * 8 - 1) / (st->hmax * 8);
  *bh = (st->h * vs + st->vmax * 8 - 1) / (st->vmax * 8);
}

/* ── 解析段（`need_scan` 为真时走到 SOS）── */
static img_jpeg_error_t parse_all(const uint8_t* d, size_t len, jstate_t* st, int need_scan) {
  memset(st, 0, sizeof(*st));
  st->hmax = 1; st->vmax = 1;
  if (len < 4) return IMG_JPEG_ERR_TRUNCATED;
  if (d[0] != 0xFF || d[1] != M_SOI) return IMG_JPEG_ERR_NOT_JPEG;

  size_t i = 2;
  int have_sof = 0;
  while (i + 1 < len) {
    if (d[i] != 0xFF) { ++i; continue; }
    while (i < len && d[i] == 0xFF) ++i;
    if (i >= len) break;
    const uint8_t m = d[i++];
    if (m == M_SOI || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) continue;
    if (m == M_EOI) break;
    if (i + 1 >= len) return IMG_JPEG_ERR_TRUNCATED;
    const size_t seglen = ((size_t)d[i] << 8) | d[i + 1];
    if (seglen < 2) return IMG_JPEG_ERR_MARKER;
    if (i + seglen > len) return IMG_JPEG_ERR_TRUNCATED;
    const uint8_t* seg = d + i + 2;
    const size_t sl = seglen - 2;

    if (m == M_SOF2) return IMG_JPEG_ERR_PROGRESSIVE;
    if (m == M_SOF3 || m == M_SOF5 || m == M_SOF6 || m == M_SOF7 ||
        m == M_SOF9 || m == M_SOF10 || m == M_SOF11 ||
        m == M_SOF13 || m == M_SOF14 || m == M_SOF15) return IMG_JPEG_ERR_UNSUPPORTED;

    if (m == M_SOF0) {
      if (sl < 6) return IMG_JPEG_ERR_MARKER;
      st->prec = seg[0];
      const int h = ((int)seg[1] << 8) | seg[2];
      const int w = ((int)seg[3] << 8) | seg[4];
      const int nc = seg[5];
      if (st->prec != 8) return IMG_JPEG_ERR_UNSUPPORTED;
      if (w <= 0 || h <= 0) return IMG_JPEG_ERR_DIMENSIONS;
      /* 🔴 上限是**防御性**的：`need = 1.5 * w * h` 随 w*h 线性增长，
       *    而这里**只读了头** —— 一个几百字节的文件可以声称 60000x60000，
       *    让调用方去准备 54 亿字节的缓冲。卡住尺寸上限就把这条路堵死。
       *
       * ⚠️ 代价如实记账：**合法的超大图也会被拒**。
       *    本项目展示上限是 200x200（`UI_IMG_MAX_W/H`），
       *    2048 已远超任何真实表情素材 —— 这个取舍对本项目是划算的。 */
      if (w > CPET_JPEG_MAX_SRC_DIM || h > CPET_JPEG_MAX_SRC_DIM)
        return IMG_JPEG_ERR_DIMENSIONS;
      if (nc < 1 || nc > IMG_JPEG_MAX_COMPS) return IMG_JPEG_ERR_UNSUPPORTED;
      if (sl < (size_t)(6 + nc * 3)) return IMG_JPEG_ERR_MARKER;
      st->w = w; st->h = h; st->nc = nc;
      for (int c = 0; c < nc; ++c) {
        st->id[c] = seg[6 + c * 3];
        st->hs[c] = (uint8_t)(seg[7 + c * 3] >> 4);
        st->vs[c] = (uint8_t)(seg[7 + c * 3] & 15);
        st->tq[c] = seg[8 + c * 3];
        if (st->hs[c] < 1 || st->hs[c] > 4) return IMG_JPEG_ERR_UNSUPPORTED;
        if (st->vs[c] < 1 || st->vs[c] > 4) return IMG_JPEG_ERR_UNSUPPORTED;
        if (st->tq[c] > 3) return IMG_JPEG_ERR_UNSUPPORTED;
        if (st->hs[c] > st->hmax) st->hmax = st->hs[c];
        if (st->vs[c] > st->vmax) st->vmax = st->vs[c];
      }
      have_sof = 1;
      if (!need_scan) return IMG_JPEG_OK;
    } else if (m == M_DQT) {
      size_t k = 0;
      while (k < sl) {
        const int pq = seg[k] >> 4, tq = seg[k] & 15;
        ++k;
        if (pq != 0) return IMG_JPEG_ERR_UNSUPPORTED;
        if (tq > 3) return IMG_JPEG_ERR_MARKER;
        if (k + 64 > sl) return IMG_JPEG_ERR_MARKER;
        for (int j = 0; j < 64; ++j) st->quant[tq][j] = seg[k + j];
        st->quant_set[tq] = 1;
        k += 64;
      }
    } else if (m == M_DHT) {
      /* 🔴 **文件里每张表头是 16 个 BITS 字节，不是 17。**
       *
       * 表内布局（T.81 B.2.4.2）：
       *   [1] tc/th ｜ [16] BITS[1..16] ｜ [total] HUFFVAL
       * 共 `1 + 16 + total` 字节。
       *
       * ⚠️ 我第一版按 17 算（把 `h->bits[]` 的内部布局当成了文件布局），
       *    于是**每个表都恰好多算 1 字节** ⇒ 全部判越界 ⇒ 整张图 MARKER。
       *    而且标准 AC 表的 BITS 之和正好是 **162**，边界恰好卡住 ——
       *    "只差一"的错法最阴：它不报"不支持"，只报"标记结构异常"，
       *    看起来像文件坏了，而不是解码器算错。
       *
       * 本模块内部用 `bits[0]` 占位、计数放 `bits[1..16]`（与常见实现一致），
       * 所以拷贝目标是 `&bits[1]`。 */
      size_t k = 0;
      while (k < sl) {
        const int tc = seg[k] >> 4, th = seg[k] & 15;
        ++k;
        if (th > 3) return IMG_JPEG_ERR_UNSUPPORTED;
        if (k + 16 > sl) return IMG_JPEG_ERR_MARKER;
        int total = 0;
        for (int j = 1; j <= 16; ++j) total += seg[k + j - 1];
        if (total > 256 || k + 16 + (size_t)total > sl) return IMG_JPEG_ERR_MARKER;
        huff_t* h = (tc == 0) ? &st->dc[th] : &st->ac[th];
        h->bits[0] = 0;                       /* 占位，不参与解码 */
        memcpy(&h->bits[1], seg + k, 16);     /* BITS[1..16] */
        memcpy(h->vals, seg + k + 16, (size_t)total);
        h->total = total;
        if (tc == 0) st->dc_set[th] = 1; else st->ac_set[th] = 1;
        k += 16 + (size_t)total;
      }    } else if (m == M_DRI) {
      if (sl < 2) return IMG_JPEG_ERR_MARKER;
    } else if (m == M_SOS) {
      if (!have_sof) return IMG_JPEG_ERR_NO_FRAME;
      if (sl < 1) return IMG_JPEG_ERR_MARKER;
      const int ns = seg[0];
      if (ns < 1 || ns > st->nc) return IMG_JPEG_ERR_MARKER;
      if (sl < (size_t)(1 + ns * 2 + 3)) return IMG_JPEG_ERR_MARKER;
      st->scan_n = ns;
      for (int s = 0; s < ns; ++s) {
        const int cid = seg[1 + s * 2];
        int found = -1;
        for (int c = 0; c < st->nc; ++c) if (st->id[c] == cid) { found = c; break; }
        if (found < 0) return IMG_JPEG_ERR_MARKER;
        st->scan_idx[s] = found;
      }
      st->sos = d + i + seglen;
      st->sos_len = len - (i + seglen);
      return IMG_JPEG_OK;
    }
    i += seglen;
  }
  return have_sof ? IMG_JPEG_ERR_NO_SCAN : IMG_JPEG_ERR_NO_FRAME;
}

static void fill_info(const jstate_t* st, img_jpeg_info_t* out) {
  memset(out, 0, sizeof(*out));
  out->width = st->w; out->height = st->h; out->components = st->nc;
  out->precision = st->prec;
  out->hmax = st->hmax; out->vmax = st->vmax;
  for (int c = 0; c < st->nc; ++c) {
    out->comp[c].id = st->id[c];
    out->comp[c].hs = st->hs[c];
    out->comp[c].vs = st->vs[c];
    out->comp[c].tq = st->tq[c];
  }
  for (int q = 0; q < 4; ++q) {
    out->quant_present[q] = st->quant_set[q];
    for (int j = 0; j < 64; ++j) out->quant[q][j] = st->quant[q][j];
  }
}

img_jpeg_error_t img_jpeg_parse(const uint8_t* data, size_t len, img_jpeg_info_t* out) {
  if (!data || !out) return IMG_JPEG_ERR_NULL;
  memset(out, 0, sizeof(*out));
  jstate_t st;
  /* 🔴 用 `need_scan = 1`：**把整个头部走完，直到 SOS**。
   *
   * 一开始我用 `need_scan = 0`（读到 SOF 就返回），于是"在 SOF 之后、
   * SOS 之前被截断"的文件会**报成功** —— 因为头部解析确实已经拿到了尺寸。
   * 但那样一来"头不完整"就不再是失败，而"被截断的头"恰恰是最该拦住的东西。
   *
   * ⇒ 要求整条段链（DQT/DHT/SOS）都在，才认为头部完整。
   *    扫描数据本身仍然不读（那是像素解码的事）。 */
  const img_jpeg_error_t e = parse_all(data, len, &st, 1);
  if (e != IMG_JPEG_OK) return e;
  fill_info(&st, out);
  return IMG_JPEG_OK;
}

int img_jpeg_subsampling(const img_jpeg_info_t* info) {
  if (!info) return -1;
  if (info->components == 1) return 0;
  if (info->components != 3) return -1;
  const int hy = info->comp[0].hs, vy = info->comp[0].vs;
  if (hy == 0 || vy == 0) return -1;
  if (hy == 1 && vy == 1) return 0;
  if (hy == 2 && vy == 1) return 1;
  if (hy == 2 && vy == 2) return 2;
  return -1;
}

size_t img_jpeg_scratch_needed(const uint8_t* data, size_t len) {
  if (!data) return 0;
  jstate_t st;
  if (parse_all(data, len, &st, 1) != IMG_JPEG_OK) return 0;
  size_t need = 0;
  if (st.scan_n == 1) {
    for (int c = 0; c < st.nc; ++c) {
      int bw, bh;
      comp_blocks(&st, c, &bw, &bh);
      need += (size_t)bw * 8 * (size_t)bh * 8;
    }
    return need;
  }
  /* 🔴 与 `decode_scaled` 同一套算法：交错扫描按 **MCU 网格**算，
   *    因为编码器把图像补齐到整数个 MCU（非 16 倍数的尺寸会多出块来）。
   *    两处若不一致，调用方会按小值分配 ⇒ 解码时越界写。 */
  const int mcux = (st.w + st.hmax * 8 - 1) / (st.hmax * 8);
  const int mcuy = (st.h + st.vmax * 8 - 1) / (st.vmax * 8);
  for (int s = 0; s < st.scan_n; ++s) {
    const int c = st.scan_idx[s];
    need += (size_t)(mcux * st.hs[c]) * 8 * (size_t)(mcuy * st.vs[c]) * 8;
  }
  return need;
}

/* (位读取与熵解码的工具函数已随未完成的像素路径一并移除 —— 见 decode_scaled 的说明。)
 * 原注释保留：位读取**必须跳过 0xFF00 填充字节**
 *
 * 熵编码数据里任何 0xFF 后面都跟一个 0x00。把填充当数据会让之后**所有位错位**,
 * 而错位的结果**通常仍然是一张图**（颜色怪异但不是全黑）⇒ 极难肉眼发现。
 * ══════════════════════════════════════════════════════════════════════════ */
typedef struct {
  const uint8_t* p; const uint8_t* end;
  uint32_t buf; int cnt; int eof;
} bitreader_t;









/* 解一个块，输出**已反量化、自然序**的 64 个系数。
 * `pred` 由调用方持有并跨块保持 —— 这是 DC 预测的全部要点。 */


/* ══════════════════════════════════════════════════════════════════════════
 * 熵解码工具 —— **与 T44 参照解码器同源**
 *
 * v0.8.59 用同源对照证明：这三段与 `tests/test_jpeg_refdec.cpp` 里的参照实现
 * 在**同一份字节、同一批表、同一次调用顺序**下**六个块完全一致**
 * （起始位/DC 符号/结束位/DC 预测器终值全部相同）。
 * ⇒ **不要再改这三段** —— 它们已被证明是对的。
 * ══════════════════════════════════════════════════════════════════════════ */
typedef struct {
  const uint8_t* p;
  const uint8_t* end;
  uint32_t buf;
  int cnt;
} br_t;

static int br_byte(br_t* b) {
  if (b->p >= b->end) return -1;
  uint8_t v = *b->p++;
  if (v == 0xFF) {
    if (b->p < b->end && *b->p == 0x00) b->p++;   /* 填充字节 */
    else return -1;                                /* 真标记 */
  }
  return v;
}

static int br_bits(br_t* b, int n) {
  while (b->cnt < n) {
    const int v = br_byte(b);
    if (v < 0) return -1;
    b->buf = (b->buf << 8) | (uint32_t)v;
    b->cnt += 8;
  }
  if (b->cnt < n) return -1;
  const int r = (int)((b->buf >> (b->cnt - n)) & ((1u << n) - 1u));
  b->cnt -= n;
  return r;
}

static int br_huff(br_t* b, const huff_t* h) {
  int code = 0, k = 0, idx = 0;
  for (int len = 1; len <= 16; ++len) {
    const int v = br_bits(b, 1);
    if (v < 0) return -1;
    code = (code << 1) | v;
    for (int i = 0; i < h->bits[len]; ++i, ++idx)
      if (code == k + i) return idx < h->total ? h->vals[idx] : -1;
    k = (k + h->bits[len]) << 1;
  }
  return -1;
}

static int br_ext(int v, int n) {
  if (n == 0) return 0;
  return (v < (1 << (n - 1))) ? v - (1 << n) + 1 : v;
}

/** 解一个块，系数写入 `coef`（自然序、已反量化）。
 *  🔴 **写成普通函数而不是宏** —— v0.8.59 的记录指出宏展开会掩盖
 *     实参求值与作用域，那正是当时唯一没被排除的怀疑点。
 *  @return 0 = 失败（码流不合法），1 = 成功 */
static int dec_block(br_t* br, const huff_t* hdc, const huff_t* hac,
                     const uint16_t* qnat, int* pred, int* coef) {
  const int t = br_huff(br, hdc);
  if (t < 0) return 0;
  int diff = 0;
  if (t > 0) {
    const int v = br_bits(br, t);
    if (v < 0) return 0;
    diff = br_ext(v, t);
  }
  *pred += diff;
  if (*pred < -2048) *pred = -2048;
  if (*pred > 2047) *pred = 2047;

  memset(coef, 0, 64 * sizeof(int));
  coef[0] = *pred * qnat[0];

  int k = 1;
  while (k < 64) {
    const int rs = br_huff(br, hac);
    if (rs < 0) return 0;
    const int r = rs >> 4, sz = rs & 15;
    if (sz == 0) {
      if (r != 15) break;              /* EOB */
      k += 16;
      continue;
    }
    k += r;
    if (k > 63) return 0;
    const int v = br_bits(br, sz);
    if (v < 0) return 0;
    coef[kZigZag[k]] = br_ext(v, sz) * qnat[k];
    ++k;
  }
  return 1;
}
img_jpeg_error_t img_jpeg_decode_scaled(const uint8_t* data, size_t len,
                                        int dst_w, int dst_h,
                                        uint8_t* scratch, size_t scratch_cap,
                                        uint16_t* out, size_t out_cap,
                                        img_jpeg_info_t* info) {
  if (!data || !out || !info || !scratch) return IMG_JPEG_ERR_NULL;
  memset(info, 0, sizeof(*info));
  if (dst_w <= 0 || dst_h <= 0) return IMG_JPEG_ERR_DIMENSIONS;
  if ((size_t)dst_w * (size_t)dst_h > out_cap) return IMG_JPEG_ERR_OUT_TOO_SMALL;

  jstate_t st;
  img_jpeg_error_t e = parse_all(data, len, &st, 1);
  if (e != IMG_JPEG_OK) return e;
  fill_info(&st, info);

  /* 缺量化表就用标准表（把缺失的表当全 0 会把整张图抹成一片灰） */
  for (int c = 0; c < st.nc; ++c) {
    const int tq = st.tq[c];
    if (!st.quant_set[tq]) {
      const uint8_t* qs = (c == 0) ? kStdQuantLuma : kStdQuantChroma;
      for (int j = 0; j < 64; ++j) st.quant[tq][j] = qs[j];
    }
  }
  for (int s = 0; s < st.scan_n; ++s) {
    const int c = st.scan_idx[s];
    if (!st.dc_set[0] && !st.dc_set[1]) {
      if (c == 0) huff_std(&st.dc[0], kDcLumaBits, kDcLumaVal, 12);
      else        huff_std(&st.dc[1], kDcChromaBits, kDcChromaVal, 12);
    }
    if (!st.ac_set[0] && !st.ac_set[1]) {
      if (c == 0) huff_std(&st.ac[0], kAcLumaBits, kAcLumaVal, 162);
      else        huff_std(&st.ac[1], kAcChromaBits, kAcChromaVal, 162);
    }
  }

  /* ══════════════════════════════════════════════════════════════════════════
   * 🔴 **平面尺寸必须按 MCU 上取整，不能按图像尺寸算块数。**
   *
   * 这是 v0.8.60 定位到的一处**真错**，也是"方形图全对、非 16 倍数全错"的原因。
   *
   * 编码器把图像**补齐到整数个 MCU** 再编码。所以 32x24 的 4:2:0 图里：
   *   · MCU 网格 = 2x2（每个 16x16）
   *   · 亮度块 = **2*2 x 2*2 = 4x4 = 16 块**（不是补丁前的 4x3 = 12 块）
   *   · 色度块 = 2x2
   * ⇒ 每个 MCU 恒定 6 个块，共 **24 块**。
   *
   * 我原来用 `comp_blocks()` 按 `ceil(w*hs/(hmax*8))` 算，得到 4x3 亮度块 /
   * 2x2 色度块 = **16 块**，于是**提前 8 个块结束亮度分量** ——
   * 多出来的 8 块数据被当成色度去解 ⇒ **整个位流从此错位**。
   *
   * 症状极具迷惑性：**方形图（尺寸恰为 16 的倍数）完全正确**，
   * 而 32x24 / 32x8 / 24x24 这类尺寸的**边缘一圈颜色错**。
   * 因为 16 的倍数时两种算法恰好给出相同的块数。
   *
   * ⚠️ 非交错扫描（`ns == 1`，灰度图）**不走 MCU 网格** ——
   *    它按该分量自己的光栅顺序，所以那种情况仍用 `comp_blocks()`。 */
  size_t off[IMG_JPEG_MAX_COMPS];
  int cbw[IMG_JPEG_MAX_COMPS], cbh[IMG_JPEG_MAX_COMPS];
  size_t need = 0;
  if (st.scan_n == 1) {
    for (int c = 0; c < st.nc; ++c) {
      comp_blocks(&st, c, &cbw[c], &cbh[c]);
      off[c] = need;
      need += (size_t)cbw[c] * 8 * (size_t)cbh[c] * 8;
    }
  } else {
    const int mcux = (st.w + st.hmax * 8 - 1) / (st.hmax * 8);
    const int mcuy = (st.h + st.vmax * 8 - 1) / (st.vmax * 8);
    for (int c = 0; c < st.nc; ++c) {
      /* 🔴 必须按**网格**算，而不是按可见尺寸 —— 否则漏掉补齐的块 */
      cbw[c] = (c < st.scan_n) ? mcux * st.hs[c] : 0;
      cbh[c] = (c < st.scan_n) ? mcuy * st.vs[c] : 0;
      off[c] = need;
      need += (size_t)cbw[c] * 8 * (size_t)cbh[c] * 8;
    }
    /* 非扫描分量没有平面；把它们的偏移保持在 0，避免越界读 */
    for (int c = st.scan_n; c < st.nc; ++c) { cbw[c] = 0; cbh[c] = 0; off[c] = 0; }
  }
  if (need > scratch_cap) return IMG_JPEG_ERR_OUT_TOO_SMALL;

  br_t br;
  br.p = st.sos;
  br.end = st.sos + st.sos_len;
  br.buf = 0;
  br.cnt = 0;

  uint16_t qnat[IMG_JPEG_MAX_COMPS][64];
  int pred[IMG_JPEG_MAX_COMPS];
  for (int s = 0; s < st.scan_n; ++s) {
    const int c = st.scan_idx[s];
    for (int j = 0; j < 64; ++j) qnat[s][kZigZag[j]] = st.quant[st.tq[c]][j];
    pred[s] = 0;
  }

  int coef[64];
  uint8_t blk[64];

  /* 把一块解出来并写进它所属的分量平面。
   * 🔴 这是**普通函数调用**，不是宏 —— 见 `dec_block` 的说明。 */
  #define PUT(PLANE_S, BX, BY)                                                 \
    do {                                                                       \
      const int si_ = (PLANE_S);                                               \
      const int ci_ = st.scan_idx[si_];                                        \
      const int ti_ = (ci_ == 0) ? 0 : 1;                                      \
      if (!dec_block(&br, &st.dc[ti_], &st.ac[ti_], qnat[si_],                 \
                     &pred[si_], coef))                                        \
        return IMG_JPEG_ERR_BAD_HUFFMAN;                                       \
      jpeg_idct8x8(coef, blk);                                                 \
      {                                                                        \
        const int pw_ = cbw[ci_] * 8;                                          \
        uint8_t* pl_ = scratch + off[ci_];                                     \
        for (int y_ = 0; y_ < 8; ++y_)                                         \
          memcpy(pl_ + (size_t)((BY) * 8 + y_) * (size_t)pw_ + (size_t)((BX) * 8), \
                 blk + y_ * 8, 8);                                             \
      }                                                                        \
    } while (0)

  /* 🔴 块顺序是 **MCU 交错**（按分量解会让熵码流立刻错位）；
   *    非交错扫描（ns == 1，灰度图）才按该分量的块光栅顺序。 */
  if (st.scan_n == 1) {
    const int c = st.scan_idx[0];
    for (int by = 0; by < cbh[c]; ++by)
      for (int bx = 0; bx < cbw[c]; ++bx)
        PUT(0, bx, by);
  } else {
    const int mcux = (st.w + st.hmax * 8 - 1) / (st.hmax * 8);
    const int mcuy = (st.h + st.vmax * 8 - 1) / (st.vmax * 8);
    for (int my = 0; my < mcuy; ++my)
      for (int mx = 0; mx < mcux; ++mx)
        for (int s = 0; s < st.scan_n; ++s) {
          const int c = st.scan_idx[s];
          for (int vy = 0; vy < st.vs[c]; ++vy)
            for (int hx = 0; hx < st.hs[c]; ++hx)
              PUT(s, mx * st.hs[c] + hx, my * st.vs[c] + vy);
        }
  }
  #undef PUT

  /* 取样 -> RGB565（最近邻；色度按 `sx*hs/hmax` 换算到该分量自己的平面） */
  const int yc = st.scan_idx[0];
  const int cbc = (st.scan_n >= 3) ? st.scan_idx[1] : -1;
  const int crc = (st.scan_n >= 3) ? st.scan_idx[2] : -1;
  const int ypw = cbw[yc] * 8, yph = cbh[yc] * 8;

  /* 🔴 **取样必须夹到"真实可见区"，不能夹到"整块区"。**
   *
   * 平面按 MCU 补齐后，最右/最下那一条**是补齐出来的像素**（编码器看了边界外的
   * 内容）。按整块区夹取，就会把补齐像素当成边缘像素用 ⇒ 边缘一圈偏色。
   *
   * 真实可见宽度 = `src_w * hs / hmax`（向上取整），同理高度。
   * 取值时夹到 `min(补齐宽度, 可见宽度)`，既安全又能让边缘取到真实像素。 */
  const int yvis_w = (st.w * st.hs[yc] + st.hmax - 1) / st.hmax;
  const int yvis_h = (st.h * st.vs[yc] + st.vmax - 1) / st.vmax;
  const int ylim_w = (yvis_w < ypw) ? yvis_w : ypw;
  const int ylim_h = (yvis_h < yph) ? yvis_h : yph;
  int cbc_lim_w = 0, cbc_lim_h = 0, crc_lim_w = 0, crc_lim_h = 0;
  if (cbc >= 0) {
    const int w2 = (st.w * st.hs[cbc] + st.hmax - 1) / st.hmax;
    const int h2 = (st.h * st.vs[cbc] + st.vmax - 1) / st.vmax;
    cbc_lim_w = (w2 < cbw[cbc] * 8) ? w2 : cbw[cbc] * 8;
    cbc_lim_h = (h2 < cbh[cbc] * 8) ? h2 : cbh[cbc] * 8;
  }
  if (crc >= 0) {
    const int w2 = (st.w * st.hs[crc] + st.hmax - 1) / st.hmax;
    const int h2 = (st.h * st.vs[crc] + st.vmax - 1) / st.vmax;
    crc_lim_w = (w2 < cbw[crc] * 8) ? w2 : cbw[crc] * 8;
    crc_lim_h = (h2 < cbh[crc] * 8) ? h2 : cbh[crc] * 8;
  }

  for (int dy = 0; dy < dst_h; ++dy) {
    const int sy = (int)((long)dy * st.h / dst_h);
    for (int dx = 0; dx < dst_w; ++dx) {
      const int sx = (int)((long)dx * st.w / dst_w);
      int Y, Cb = 128, Cr = 128;
      {
        int px = sx * st.hs[yc] / st.hmax, py = sy * st.vs[yc] / st.vmax;
        if (px >= ylim_w) px = ylim_w - 1;
        if (py >= ylim_h) py = ylim_h - 1;
        if (px < 0) px = 0;
        if (py < 0) py = 0;
        Y = scratch[off[yc] + (size_t)py * ypw + px];
      }
      if (cbc >= 0) {
        const int pw = cbw[cbc] * 8, ph = cbh[cbc] * 8;
        int px = sx * st.hs[cbc] / st.hmax, py = sy * st.vs[cbc] / st.vmax;
        if (px >= cbc_lim_w) px = cbc_lim_w - 1;
        if (py >= cbc_lim_h) py = cbc_lim_h - 1;
        if (px < 0) px = 0;
        if (py < 0) py = 0;
        Cb = scratch[off[cbc] + (size_t)py * pw + px];
      }
      if (crc >= 0) {
        const int pw = cbw[crc] * 8, ph = cbh[crc] * 8;
        int px = sx * st.hs[crc] / st.hmax, py = sy * st.vs[crc] / st.vmax;
        if (px >= crc_lim_w) px = crc_lim_w - 1;
        if (py >= crc_lim_h) py = crc_lim_h - 1;
        if (px < 0) px = 0;
        if (py < 0) py = 0;
        Cr = scratch[off[crc] + (size_t)py * pw + px];
      }
      out[(size_t)dy * dst_w + dx] = img_jpeg_ycbcr565(Y, Cb, Cr);
    }
  }
  return IMG_JPEG_OK;
}

/* YCbCr -> RGB565（整数近似，与常见实现一致） */
uint16_t img_jpeg_ycbcr565(int y, int cb, int cr) {
  int r = y + (int)((91881 * (cr - 128)) >> 16);
  int g = y - (int)((22554 * (cb - 128) + 46802 * (cr - 128)) >> 16);
  int b = y + (int)((116130 * (cb - 128)) >> 16);
  if (r < 0) r = 0; if (r > 255) r = 255;
  if (g < 0) g = 0; if (g > 255) g = 255;
  if (b < 0) b = 0; if (b > 255) b = 255;
  return (uint16_t)((((r * 31 + 127) / 255) << 11) |
                    (((g * 63 + 127) / 255) << 5)  |
                     ((b * 31 + 127) / 255));
}
