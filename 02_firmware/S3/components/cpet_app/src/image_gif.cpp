/**
 * @file image_gif.cpp
 * @brief GIF 解码（第一帧）。范围与取舍见头文件。
 */
#include "image_gif.h"
#include "image_bmp.h"     /* 复用 img_bmp_rgb565()：四条解码路径的量化必须一致 */
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define CPET_EXT_BSS EXT_RAM_BSS_ATTR
#else
#define CPET_EXT_BSS
#endif
#include <string.h>

#ifndef IMG_GIF_MAX_DIM
#define IMG_GIF_MAX_DIM 2048
#endif
/* 单张 GIF 允许的最大画布像素数。防"小文件声称巨大画布"：
 * 10 字节的逻辑屏就能说 65535x65535 ⇒ 调用方会去准备 4 GB。 */
#ifndef IMG_GIF_MAX_PIXELS
#define IMG_GIF_MAX_PIXELS (4u * 1024u * 1024u)
#endif

const char* img_gif_error_name(img_gif_error_t e) {
  switch (e) {
    case IMG_GIF_OK:              return "ok";
    case IMG_GIF_ERR_NULL:        return "null";
    case IMG_GIF_ERR_NOT_GIF:     return "not_gif";
    case IMG_GIF_ERR_TRUNCATED:   return "truncated";
    case IMG_GIF_ERR_BAD_HEADER:  return "bad_header";
    case IMG_GIF_ERR_NO_IMAGE:    return "no_image";
    case IMG_GIF_ERR_NO_PALETTE:  return "no_palette";
    case IMG_GIF_ERR_BAD_LZW:     return "bad_lzw";
    case IMG_GIF_ERR_DIMENSIONS:  return "dimensions";
    case IMG_GIF_ERR_SHORT_PIXELS: return "short_pixels";
    case IMG_GIF_ERR_OUT_TOO_SMALL: return "out_too_small";
  }
  return "?";
}

static uint16_t rd16le(const uint8_t* p) {
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

/* ══════════════════════════════════════════════════════════════════════════
 * LZW（GIF 变体）
 *
 * 🔴 **本函数是照一个已被独立验证过的参考实现逐句改写的**，不是我自己
 *    从零推的。原因值得留档：我从零写的那版在这一个函数上连错**三次**，
 *    三次都表现为"解出的索引数偏少"（16x16 只出 172/256）+
 *    `short_pixels`，而三次我都去改"看起来可疑"的地方：
 *      ① 用字面量的码写了字典表（踩掉刚分配的项）；
 *      ② 为"补漏"而在这里抢先定义了一项（多算一次）；
 *      ③ 以为"字面量必须能当父链的根"而给字面量写 `prefix[code]=code`。
 *    **三次都没有先去核对"那段代码里的变量此刻是谁"** ——
 *    而真凶是定义新项时用了 `prev_code`，它**在读码后就被更新成本码**了，
 *    于是每一项的前缀都指向自己，父链根本不增长。
 *
 *    ⇒ 教训：**症状（"数据不足"）与真凶（变量别名）在不同的地方时，
 *      逐个"看起来可疑处"地改是无效的**；要先让步进可观测
 *      （打印父链内容、打印 `clen`），再改。
 *
 * 现在严格照参考实现的结构写，几个要点：
 * ① **位序 LSB-first**（与 PNG/DEFLATE 同，与 JPEG 反）。
 * ② `clear` = 2^min_code_size，`end` = clear+1，首项 = clear+2。
 * ③ 字典项用"父码 + 末字符"，**字面量的父码记为 `-1`**（= 链的终点）。
 *    用 `-1` 而不是"码值 < clear"当终点：后者要求字面量自己也要在表里
 *    有条目，而那是③那次错误的来源。
 * ④ **自引用码（KwKwK）**：码字 == 下一个待分配的项时，内容 =
 *    `old 串 + old 的首字符`。它是**合法**的，漏掉会把好文件判成损坏。
 * ⑤ 新项 = `old 串 + 本串首字符`，**在读下一个码之前**定义；
 *    "本串首字符"是**沿父链走到底**的那个字节。
 * ⑥ 码长在项数达到 2^bits 时 +1（上限 12）。
 *    ⚠️ 如实记账：本组素材上这条**没有区分度**（16x16 用不到 10 位，
 *       64x64 只到 10 位），`>=` 与 `>` 在现有用例上结果相同。
 * ══════════════════════════════════════════════════════════════════════════ */
#define GIF_LZW_MAX_BITS 12
#define GIF_LZW_MAX_CODE (1 << GIF_LZW_MAX_BITS)      /* 4096 */

/* 字典三张表（静态，不占栈；共约 12 KB）。
 * `pfx` 用**有符号**：`-1` 表示"这是字面量，父链到此结束"。
 * 用"父码 + 末字符"而不是存字符串：存字符串会在 4096 项 ×
 * 每项最长 4096 字节时爆内存。 */
static CPET_EXT_BSS int16_t s_lzw_pfx[GIF_LZW_MAX_CODE];
static CPET_EXT_BSS uint8_t s_lzw_sfx[GIF_LZW_MAX_CODE];
/* 展开一条串用的临时栈：最坏是一条链走满 4096 项，再补一个根。 */
static CPET_EXT_BSS uint8_t s_lzw_stack[GIF_LZW_MAX_CODE + 1];

img_gif_error_t img_gif_lzw_decode(const uint8_t* data, size_t len,
                                   int min_code_size,
                                   uint8_t* out, size_t max_out, size_t* out_len) {
  if (out_len) *out_len = 0;
  if (!data || !out) return IMG_GIF_ERR_NULL;
  /* GIF 规定 min_code_size 2..8（1 技术上可行但规范不允许，9+ 是写坏了）。 */
  if (min_code_size < 2 || min_code_size > 8) return IMG_GIF_ERR_BAD_LZW;

  const int clear_code = 1 << min_code_size;
  const int end_code   = clear_code + 1;

  /* 字面量：父 = -1（链的终点），末字符 = 自己。 */
  for (int i = 0; i < clear_code; ++i) {
    s_lzw_pfx[i] = -1;
    s_lzw_sfx[i] = (uint8_t)i;
  }

  int next_code = clear_code + 2;
  int code_bits = min_code_size + 1;
  int old_code = -1;
  size_t bitpos = 0;
  size_t written = 0;

  for (;;) {
    /* --- 读一个 `code_bits` 位的码（LSB-first）--- */
    if (bitpos + (size_t)code_bits > len * 8u) return IMG_GIF_ERR_BAD_LZW;
    uint32_t code = 0;
    for (int i = 0; i < code_bits; ++i) {
      const size_t bp = bitpos + (size_t)i;
      code |= (uint32_t)((data[bp >> 3] >> (bp & 7u)) & 1u) << i;
    }
    bitpos += (size_t)code_bits;

    if (code == (uint32_t)clear_code) {
      next_code = clear_code + 2;
      code_bits = min_code_size + 1;
      old_code = -1;
      continue;
    }
    if (code == (uint32_t)end_code) break;

    const int in_code = (int)code;
    /* 码字只能落在"已定义"或"正好下一个待定义"上，否则是坏流。 */
    if (in_code > next_code) return IMG_GIF_ERR_BAD_LZW;
    if (in_code == next_code && old_code < 0) return IMG_GIF_ERR_BAD_LZW;

    if (in_code == next_code) {
      /* ④ 自引用（KwKwK）：内容 = old 串 + old 的首字符。 */
      int sp = 0;
      for (int c = old_code; c >= 0; c = s_lzw_pfx[c]) {
        if (sp >= GIF_LZW_MAX_CODE) return IMG_GIF_ERR_BAD_LZW;
        s_lzw_stack[sp++] = s_lzw_sfx[c];
      }
      if (sp == 0) return IMG_GIF_ERR_BAD_LZW;
      const uint8_t first = s_lzw_stack[sp - 1];
      if (sp >= GIF_LZW_MAX_CODE) return IMG_GIF_ERR_BAD_LZW;
      s_lzw_stack[sp++] = first;              /* 再补一个首字符 */
      if (next_code < GIF_LZW_MAX_CODE) {
        s_lzw_pfx[next_code] = (int16_t)old_code;
        s_lzw_sfx[next_code] = first;
        ++next_code;
      }
      for (int i = sp - 1; i >= 0; --i) {
        if (written < max_out) out[written] = s_lzw_stack[i];
        ++written;
      }
    } else {
      int sp = 0;
      for (int c = in_code; c >= 0; c = s_lzw_pfx[c]) {
        if (sp >= GIF_LZW_MAX_CODE) return IMG_GIF_ERR_BAD_LZW;
        s_lzw_stack[sp++] = s_lzw_sfx[c];
      }
      if (sp == 0) return IMG_GIF_ERR_BAD_LZW;
      const uint8_t first = s_lzw_stack[sp - 1];
      for (int i = sp - 1; i >= 0; --i) {
        if (written < max_out) out[written] = s_lzw_stack[i];
        ++written;
      }
      /* ⑤ 新项 = old 串 + 本串首字符（`old_code`，**不是** `in_code`）。 */
      if (old_code >= 0 && next_code < GIF_LZW_MAX_CODE) {
        s_lzw_pfx[next_code] = (int16_t)old_code;
        s_lzw_sfx[next_code] = first;
        ++next_code;
      }
    }
    old_code = in_code;

    /* ⑥ 码长增长。 */
    if (next_code >= (1 << code_bits) && code_bits < GIF_LZW_MAX_BITS) ++code_bits;

    /* 坏流防线：输出远超上限说明码流在无限扩张。 */
    if (written > max_out + (size_t)GIF_LZW_MAX_CODE) return IMG_GIF_ERR_BAD_LZW;
  }

  if (out_len) *out_len = written;
  return IMG_GIF_OK;
}

/* ══════════════════════════════════════════════════════════════════════════
 * 头部 / 图像描述符扫描
 * ══════════════════════════════════════════════════════════════════════════ */
#define GIF_MAX_PALETTE 256

typedef struct {
  const uint8_t* data;
  size_t len;

  int sw, sh;                       /* 逻辑屏（画布）*/
  uint8_t gct[GIF_MAX_PALETTE * 3];
  int gct_entries;
  int gct_sorted;                   /* 仅供诊断，不参与解码 */

  int fx, fy, fw, fh;               /* 第一帧的图像描述符 */
  int interlaced;
  uint8_t lct[GIF_MAX_PALETTE * 3];
  int lct_entries;

  int min_code_size;
  const uint8_t* lzw;               /* 指向 LZW 数据（子块已拼接前的位置）*/
  size_t lzw_off;                   /* 在 data 里的偏移 */
  int frames_seen;
} gif_t;

/** 读一串子块（GIF 的数据都是"长度字节 + 数据"重复，直到 0 长度）。
 *  返回**拼接后**的总长，并记录起始偏移。 */
static img_gif_error_t gif_scan_subblocks(const uint8_t* d, size_t len, size_t* pos,
                                          size_t* total) {
  *total = 0;
  size_t p = *pos;
  for (;;) {
    if (p >= len) return IMG_GIF_ERR_TRUNCATED;
    const uint8_t n = d[p++];
    if (n == 0) break;
    if (p + n > len) return IMG_GIF_ERR_TRUNCATED;
    *total += n;
    p += n;
  }
  *pos = p;
  return IMG_GIF_OK;
}

/** 把子块拼接进 `dst`（容量 `cap`），返回实际写入字节数。 */
static size_t gif_join_subblocks(const uint8_t* d, size_t len, size_t start,
                                 uint8_t* dst, size_t cap) {
  size_t p = start, w = 0;
  for (;;) {
    if (p >= len) break;
    const uint8_t n = d[p++];
    if (n == 0) break;
    if (p + n > len) break;
    for (uint8_t i = 0; i < n; ++i) {
      if (w < cap) dst[w] = d[p + i];
      ++w;
    }
    p += n;
  }
  return (w < cap) ? w : cap;
}

/** 扫描到**第一个图像描述符**，填好 `g`。 */
static img_gif_error_t gif_walk(gif_t* g, int want_pixels) {
  const uint8_t* d = g->data;
  const size_t len = g->len;
  if (len < 13) return IMG_GIF_ERR_TRUNCATED;
  /* 签名：87a 与 89a 都认（只差第 5 个字符） */
  if (memcmp(d, "GIF8", 4) != 0) return IMG_GIF_ERR_NOT_GIF;
  if (!((d[4] == '7' && d[5] == 'a') || (d[4] == '9' && d[5] == 'a'))) {
    return IMG_GIF_ERR_NOT_GIF;
  }

  g->sw = (int)rd16le(d + 6);
  g->sh = (int)rd16le(d + 8);
  if (g->sw <= 0 || g->sh <= 0) return IMG_GIF_ERR_BAD_HEADER;
  /* 🔴 上限在**只读了 13 字节**之后就判：一个 13 字节的文件可以声称
   *    65535x65535（≈43 亿像素）⇒ 调用方会去准备 8 GB。
   *    这与 PNG/JPEG 的同一条防御一致。 */
  if (g->sw > IMG_GIF_MAX_DIM || g->sh > IMG_GIF_MAX_DIM) return IMG_GIF_ERR_DIMENSIONS;
  if ((size_t)g->sw * (size_t)g->sh > IMG_GIF_MAX_PIXELS) return IMG_GIF_ERR_DIMENSIONS;

  const uint8_t packed = d[10];
  size_t p = 13;
  if (packed & 0x80u) {
    g->gct_entries = 1 << ((packed & 0x07u) + 1);
    g->gct_sorted = (packed & 0x08u) ? 1 : 0;
    const size_t need = (size_t)g->gct_entries * 3u;
    if (p + need > len) return IMG_GIF_ERR_TRUNCATED;
    memcpy(g->gct, d + p, need);
    p += need;
  }

  for (;;) {
    if (p >= len) return IMG_GIF_ERR_NO_IMAGE;
    const uint8_t block = d[p++];

    if (block == 0x2Cu) {                        /* 图像描述符 */
      if (p + 9 > len) return IMG_GIF_ERR_TRUNCATED;
      g->fx = (int)rd16le(d + p);
      g->fy = (int)rd16le(d + p + 2);
      g->fw = (int)rd16le(d + p + 4);
      g->fh = (int)rd16le(d + p + 6);
      const uint8_t ipacked = d[p + 8];
      g->interlaced = (ipacked & 0x40u) ? 1 : 0;
      p += 9;
      if (g->fw <= 0 || g->fh <= 0) return IMG_GIF_ERR_BAD_HEADER;
      /* 帧可以超出逻辑屏（少见但合法），但**不能离谱** */
      if (g->fw > IMG_GIF_MAX_DIM || g->fh > IMG_GIF_MAX_DIM) return IMG_GIF_ERR_DIMENSIONS;

      if (ipacked & 0x80u) {                     /* 局部调色板 */
        g->lct_entries = 1 << ((ipacked & 0x07u) + 1);
        const size_t need = (size_t)g->lct_entries * 3u;
        if (p + need > len) return IMG_GIF_ERR_TRUNCATED;
        memcpy(g->lct, d + p, need);
        p += need;
      }
      if (!(packed & 0x80u) && g->lct_entries == 0) return IMG_GIF_ERR_NO_PALETTE;

      if (!want_pixels) {
        g->frames_seen = 1;
        return IMG_GIF_OK;
      }
      if (p >= len) return IMG_GIF_ERR_TRUNCATED;
      g->min_code_size = d[p++];
      g->lzw_off = p;
      {
        size_t pos = p, total = 0;
        const img_gif_error_t e = gif_scan_subblocks(d, len, &pos, &total);
        if (e != IMG_GIF_OK) return e;
        /* 后面还有没有第二个图像描述符？扫一遍为 `animated` 提供事实。
         * ⚠️ **不解析**它们，只是看有没有 —— 目的是"如实告诉用户
         *    只显示了第一帧"，而不是假装它是一张静态图。 */
        size_t q = pos;
        while (q < len) {
          const uint8_t b = d[q];
          if (b == 0x3Bu) break;                 /* trailer */
          if (b == 0x2Cu) { g->frames_seen = 2; break; }
          /* 跳过扩展块 */
          ++q;
          if (q >= len) break;
          size_t dummy = 0;
          if (gif_scan_subblocks(d, len, &q, &dummy) != IMG_GIF_OK) break;
        }
        if (g->frames_seen == 0) g->frames_seen = 1;
      }
      return IMG_GIF_OK;
    }

    if (block == 0x21u) {                        /* 扩展块：整块跳过 */
      if (p >= len) return IMG_GIF_ERR_TRUNCATED;
      ++p;                                       /* 标签字节 */
      size_t dummy = 0;
      const img_gif_error_t e = gif_scan_subblocks(d, len, &p, &dummy);
      if (e != IMG_GIF_OK) return e;
      continue;
    }

    if (block == 0x3Bu) return IMG_GIF_ERR_NO_IMAGE;   /* trailer，没图 */
    /* 认不出的块：**停下**而不是猜长度 —— 猜错会一路错位到文件尾，
     * 而错误信息会指向"没有图像"，指向错的方向。 */
    return IMG_GIF_ERR_BAD_HEADER;
  }
}



/* ══════════════════════════════════════════════════════════════════════════
 * 公开接口
 * ══════════════════════════════════════════════════════════════════════════ */

size_t img_gif_scratch_needed(const uint8_t* data, size_t len) {
  if (!data) return 0;
  gif_t g;
  memset(&g, 0, sizeof(g));
  g.data = data; g.len = len;
  if (gif_walk(&g, 0) != IMG_GIF_OK) return 0;
  /* 索引缓冲按**画布**算（每像素 1 字节），不是按这一帧 ——
   * 因为解出来的索引要先铺到画布坐标上。 */
  return (size_t)g.sw * (size_t)g.sh;
}

img_gif_error_t img_gif_parse(const uint8_t* data, size_t len, img_gif_info_t* out) {
  if (!data || !out) return IMG_GIF_ERR_NULL;
  memset(out, 0, sizeof(*out));
  gif_t g;
  memset(&g, 0, sizeof(g));
  g.data = data; g.len = len;
  const img_gif_error_t e = gif_walk(&g, 0);
  if (e != IMG_GIF_OK) return e;
  out->width = g.sw;
  out->height = g.sh;
  out->frame_w = g.fw;
  out->frame_h = g.fh;
  out->frame_x = g.fx;
  out->frame_y = g.fy;
  out->interlaced = g.interlaced;
  out->palette_entries = g.lct_entries ? g.lct_entries : g.gct_entries;
  out->frames_seen = g.frames_seen;
  out->animated = (g.frames_seen > 1) ? 1 : 0;
  return IMG_GIF_OK;
}

/* 隔行的行序（GIF 规范）：分四趟，步长 8/8/4/2，起始 0/4/2/1。
 * ⚠️ 这不是"某几行被跳过"，而是**整帧的行按这个顺序排列** ——
 *    按顺序直接铺会得到一张"条带错位"的图，而它**看起来像有内容**。 */
static int gif_interlace_row(int pass_index, int fh) {
  int row = 0;
  static const int start[4] = { 0, 4, 2, 1 };
  static const int step[4]  = { 8, 8, 4, 2 };
  for (int pass = 0; pass < 4; ++pass) {
    for (int y = start[pass]; y < fh; y += step[pass]) {
      if (row == pass_index) return y;
      ++row;
    }
  }
  return -1;
}

img_gif_error_t img_gif_decode_scaled(const uint8_t* data, size_t len,
                                      int dst_w, int dst_h,
                                      uint8_t* scratch, size_t scratch_cap,
                                      uint16_t* out, size_t out_cap,
                                      img_gif_info_t* info) {
  if (!data || !out || !info || !scratch) return IMG_GIF_ERR_NULL;
  memset(info, 0, sizeof(*info));
  if (dst_w <= 0 || dst_h <= 0) return IMG_GIF_ERR_DIMENSIONS;
  if ((size_t)dst_w * (size_t)dst_h > out_cap) return IMG_GIF_ERR_OUT_TOO_SMALL;

  gif_t g;
  memset(&g, 0, sizeof(g));
  g.data = data; g.len = len;
  img_gif_error_t e = gif_walk(&g, 1);
  if (e != IMG_GIF_OK) return e;

  info->width = g.sw;  info->height = g.sh;
  info->frame_w = g.fw; info->frame_h = g.fh;
  info->frame_x = g.fx; info->frame_y = g.fy;
  info->interlaced = g.interlaced;
  info->palette_entries = g.lct_entries ? g.lct_entries : g.gct_entries;
  info->frames_seen = g.frames_seen;
  info->animated = (g.frames_seen > 1) ? 1 : 0;

  const size_t need = (size_t)g.sw * (size_t)g.sh;
  if (need > scratch_cap) return IMG_GIF_ERR_OUT_TOO_SMALL;

  /* ① 拼接 LZW 数据并解出**这一帧**的索引（frame_w × frame_h）。 */
  const size_t frame_px = (size_t)g.fw * (size_t)g.fh;
  if (frame_px > scratch_cap) return IMG_GIF_ERR_OUT_TOO_SMALL;
  {
    /* LZW 压缩数据也要一块缓冲。放在 scratch 的**尾部**会与解压输出重叠 ——
     * 与 PNG 那次同一教训：**两个区间各自明确，而不是靠"首尾"这种相对描述**。
     * 这里用一块静态缓冲（GIF 的 LZW 数据通常远小于像素数）。 */
    static CPET_EXT_BSS uint8_t lzwbuf[64 * 1024];
    size_t lzwlen = gif_join_subblocks(g.data, g.len, g.lzw_off, lzwbuf, sizeof(lzwbuf));
    if (lzwlen == 0) return IMG_GIF_ERR_BAD_LZW;
    size_t got = 0;
    /* 解到 scratch 的**前** frame_px 字节里（索引）。 */
    e = img_gif_lzw_decode(lzwbuf, lzwlen, g.min_code_size, scratch, frame_px, &got);
    if (e != IMG_GIF_OK) return e;
    if (got < frame_px) {
      /* 索引不足一帧 —— **如实报错**，而不是用残留数据补。
       * 补出来的图"有内容但错位"，比明确失败更难查。 */
      return IMG_GIF_ERR_SHORT_PIXELS;
    }
  }

  /* ② 按调色板转 RGB565，并铺到画布坐标上。
   *
   * ⚠️ 缩放**发生在画布坐标**上：先按目的尺寸取样画布，再查表。
   *    若反过来（先缩这一帧再贴），帧偏移会算错。 */
  const uint8_t* pal = g.lct_entries ? g.lct : g.gct;
  const int pal_n = g.lct_entries ? g.lct_entries : g.gct_entries;

  /* 把帧索引**按隔行重排**成正常的行序，就地做（原地重排需要额外缓冲，
   * 所以这里只是"读的时候换行号"）。 */
  for (int dy = 0; dy < dst_h; ++dy) {
    /* 画布坐标 -> 源画布行 */
    const int cy = (int)(((long)dy * (long)g.sh) / dst_h);
    for (int dx = 0; dx < dst_w; ++dx) {
      const int cx = (int)(((long)dx * (long)g.sw) / dst_w);

      /* 画布坐标是否落在这一帧内？不在就不动（保持调用方给的底色）。 */
      if (cx < g.fx || cy < g.fy || cx >= g.fx + g.fw || cy >= g.fy + g.fh) continue;

      const int lx = cx - g.fx;              /* 帧内坐标 */
      const int ly_raw = cy - g.fy;

      /* 隔行：第 ly_raw 个**存储行**对应第几**显示行** */
      int ly = ly_raw;
      if (g.interlaced) {
        ly = gif_interlace_row(ly_raw, g.fh);
        if (ly < 0) continue;
      }

      const size_t idx = (size_t)ly * (size_t)g.fw + (size_t)lx;
      if (idx >= frame_px) continue;
      const unsigned ci = scratch[idx];
      if ((int)ci >= pal_n) {
        /* 索引超出调色板 —— 码流与调色板不一致。
         * **跳过这个像素**而不是取模：取模会画出一个"看似合理"的错色。 */
        continue;
      }
      const uint8_t r = pal[ci * 3 + 0];
      const uint8_t gg = pal[ci * 3 + 1];
      const uint8_t b = pal[ci * 3 + 2];
      out[(size_t)dy * dst_w + dx] = img_bmp_rgb565(r, gg, b);
    }
  }
  return IMG_GIF_OK;
}
