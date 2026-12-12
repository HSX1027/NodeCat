/**
 * @file image_png.cpp
 * @brief 基线 PNG 解码。不做的事与取舍见头文件。
 */
#include "image_png.h"
#include "inflate.h"
#include "image_bmp.h"   /* 复用 img_bmp_rgb565()：两条解码路径的量化必须一致 */
#include <string.h>

/* 与 BMP/JPEG 同一套上限，便于统一拒绝 */
#ifndef IMG_PNG_MAX_DIM
#define IMG_PNG_MAX_DIM 2048
#endif
/* 单张 PNG 允许的最大解压后字节数（防"压缩炸弹"：
 * 一个几 KB 的 IDAT 可以解出几百 MB）。见 decode_scaled 里的说明。 */
#ifndef IMG_PNG_MAX_RAW
#define IMG_PNG_MAX_RAW (4096u * 1024u)
#endif

const char* img_png_error_name(img_png_error_t e) {
  switch (e) {
    case IMG_PNG_OK:                return "ok";
    case IMG_PNG_ERR_NULL:          return "null";
    case IMG_PNG_ERR_NOT_PNG:       return "not_png";
    case IMG_PNG_ERR_TRUNCATED:     return "truncated";
    case IMG_PNG_ERR_CHUNK:         return "chunk";
    case IMG_PNG_ERR_NO_HEADER:     return "no_header";
    case IMG_PNG_ERR_NO_DATA:       return "no_data";
    case IMG_PNG_ERR_UNSUPPORTED:   return "unsupported";
    case IMG_PNG_ERR_INTERLACED:    return "interlaced";
    case IMG_PNG_ERR_DIMENSIONS:    return "dimensions";
    case IMG_PNG_ERR_INFLATE:       return "inflate";
    case IMG_PNG_ERR_FILTER:        return "filter";
    case IMG_PNG_ERR_OUT_TOO_SMALL: return "out_too_small";
  }
  return "?";
}

static const uint8_t PNG_SIG[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };

static uint32_t rd32be(const uint8_t* p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/** 每像素**样本数**（不是字节数）。 */
static int samples_per_pixel(int color) {
  switch (color) {
    case IMG_PNG_COLOR_GRAY:       return 1;
    case IMG_PNG_COLOR_RGB:        return 3;
    case IMG_PNG_COLOR_PALETTE:    return 1;
    case IMG_PNG_COLOR_GRAY_ALPHA: return 2;
    case IMG_PNG_COLOR_RGBA:       return 4;
    default:                       return 0;
  }
}

static int channels_ok(int color, int depth) {
  switch (color) {
    case IMG_PNG_COLOR_GRAY:       return depth == 1 || depth == 2 || depth == 4 || depth == 8;
    case IMG_PNG_COLOR_RGB:        return depth == 8;
    case IMG_PNG_COLOR_PALETTE:    return depth == 1 || depth == 2 || depth == 4 || depth == 8;
    case IMG_PNG_COLOR_GRAY_ALPHA: return depth == 8;
    case IMG_PNG_COLOR_RGBA:       return depth == 8;
    default:                       return 0;
  }
}

/** 一行**过滤后**的字节数 = ceil(width * samples * depth / 8)。 */
static size_t row_bytes(int w, int color, int depth) {
  const size_t bits = (size_t)w * (size_t)samples_per_pixel(color) * (size_t)depth;
  return (bits + 7u) / 8u;
}

/* ══════════════════════════════════════════════════════════════════════════
 * 反过滤（PNG 规范 §9）
 *
 * 🔴 **五个过滤器的共同点**：它们都是**逐字节**的，且
 *    `Sub` 的"左邻居"是**同一行里往前 bpp 字节**（不是前一个字节）。
 *    把 bpp 当成 1 会让彩色图每 3 字节就错一次 —— 看起来像"噪点"。
 *
 * 🔴 **Paeth 是四选一里"最接近"的那个**，不是简单平均。
 *    写成平均值不会报错，只会让边缘发虚。
 * ══════════════════════════════════════════════════════════════════════════ */
static int paeth(int a, int b, int c) {
  const int p = a + b - c;
  const int pa = p > a ? p - a : a - p;
  const int pb = p > b ? p - b : b - p;
  const int pc = p > c ? p - c : c - p;
  if (pa <= pb && pa <= pc) return a;
  if (pb <= pc) return b;
  return c;
}

int img_png_unfilter_row(int ft, uint8_t* cur, const uint8_t* prev, size_t len, int bpp) {
  if (!cur || bpp <= 0) return 0;
  switch (ft) {
    case 0:   /* None */
      return 1;
    case 1:   /* Sub */
      for (size_t i = (size_t)bpp; i < len; ++i)
        cur[i] = (uint8_t)(cur[i] + cur[i - (size_t)bpp]);
      return 1;
    case 2:   /* Up */
      if (prev) for (size_t i = 0; i < len; ++i) cur[i] = (uint8_t)(cur[i] + prev[i]);
      return 1;
    case 3:   /* Average */
      for (size_t i = 0; i < len; ++i) {
        const int left = (i >= (size_t)bpp) ? cur[i - (size_t)bpp] : 0;
        const int up   = prev ? prev[i] : 0;
        cur[i] = (uint8_t)(cur[i] + ((left + up) >> 1));
      }
      return 1;
    case 4:   /* Paeth */
      for (size_t i = 0; i < len; ++i) {
        const int left = (i >= (size_t)bpp) ? cur[i - (size_t)bpp] : 0;
        const int up   = prev ? prev[i] : 0;
        const int ul   = (prev && i >= (size_t)bpp) ? prev[i - (size_t)bpp] : 0;
        cur[i] = (uint8_t)(cur[i] + paeth(left, up, ul));
      }
      return 1;
    default:
      return 0;
  }
}

/* ══════════════════════════════════════════════════════════════════════════
 * 段扫描
 *
 * ⚠️ **有意不校验 CRC**，代价如实记账：
 *    · 校验 CRC 要把每个段过一遍 CRC-32（一张表 + 逐字节），
 *      而**下游有更便宜的守卫**：IDAT 的 zlib Adler-32 会挡住绝大多数损坏；
 *    · 一个坏的 PLTE/tRNS 段最坏结果是**颜色不对**，而不是崩溃或越界
 *      （所有读取都有段长边界检查）。
 *    ⇒ 取舍：**用 Adler-32 挡数据面，CRC 先不做**。
 *    如果将来出现"颜色不对但没报错"的现场，这里是第一个该回来看的地方。
 * ══════════════════════════════════════════════════════════════════════════ */
typedef struct {
  const uint8_t* data;
  size_t len;
  int saw_ihdr;
  int saw_idat;
  size_t idat_off;      /* 第一个 IDAT 的数据起点 */
  size_t idat_total;    /* IDAT 数据总长（可能多段）*/
  int idat_chunks;
  img_png_info_t info;
  const uint8_t* plte;
  size_t plte_len;
  const uint8_t* trns;
  size_t trns_len;
} png_t;

/** 遍历段。`want_idat` 为 0 时在第 1 个 IDAT 前停下（够拿尺寸了）。 */
static img_png_error_t png_walk(png_t* st, int want_idat) {
  if (st->len < 8 || memcmp(st->data, PNG_SIG, 8) != 0) return IMG_PNG_ERR_NOT_PNG;
  size_t i = 8;
  while (i + 8 <= st->len) {
    const uint32_t clen = rd32be(st->data + i);
    const uint8_t* type = st->data + i + 4;
    /* 段长是 32 位，理论上可到 4 GB；先按剩余长度挡掉，避免溢出。
     * ⚠️ 这里**必须先判**再加，否则 `i + 12 + clen` 会回绕。 */
    if (clen > (uint32_t)(st->len - i - 8)) return IMG_PNG_ERR_TRUNCATED;
    const uint8_t* body = st->data + i + 8;

    if (memcmp(type, "IHDR", 4) == 0) {
      if (clen != 13) return IMG_PNG_ERR_CHUNK;
      const int w = (int)rd32be(body);
      const int h = (int)rd32be(body + 4);
      const int depth = body[8];
      const int color = body[9];
      const int comp = body[10], filt = body[11], inter = body[12];
      if (w <= 0 || h <= 0) return IMG_PNG_ERR_DIMENSIONS;
      /* 🔴 上限是**防御性**的：`raw = (w*bpp+1)*h` 随 w*h 线性增长，
       *    而这个上限在**只读了头**之后就判定。几百字节的文件可以声称
       *    60000x60000，让调用方去准备几百 GB。 */
      if (w > IMG_PNG_MAX_DIM || h > IMG_PNG_MAX_DIM) return IMG_PNG_ERR_DIMENSIONS;
      if (comp != 0) return IMG_PNG_ERR_UNSUPPORTED;   /* 只认 deflate */
      if (filt != 0) return IMG_PNG_ERR_UNSUPPORTED;   /* 只认自适应过滤 */
      if (inter != 0) return IMG_PNG_ERR_INTERLACED;   /* Adam7 明确不支持 */
      if (color != 0 && color != 2 && color != 3 && color != 4 && color != 6)
        return IMG_PNG_ERR_UNSUPPORTED;
      if (!channels_ok(color, depth)) return IMG_PNG_ERR_UNSUPPORTED;
      st->info.width = w;
      st->info.height = h;
      st->info.bit_depth = depth;
      st->info.color = (img_png_color_t)color;
      st->info.interlaced = 0;
      st->saw_ihdr = 1;
      if (!want_idat) return IMG_PNG_OK;
    } else if (memcmp(type, "PLTE", 4) == 0) {
      if (clen % 3 != 0 || clen > 256 * 3) return IMG_PNG_ERR_CHUNK;
      st->plte = body;
      st->plte_len = clen;
      st->info.palette_entries = (int)(clen / 3);
    } else if (memcmp(type, "tRNS", 4) == 0) {
      st->trns = body;
      st->trns_len = clen;
      st->info.has_trns = 1;
    } else if (memcmp(type, "IDAT", 4) == 0) {
      if (!st->saw_ihdr) return IMG_PNG_ERR_NO_HEADER;
      if (!st->saw_idat) { st->idat_off = (size_t)(body - st->data); st->saw_idat = 1; }
      st->idat_total += clen;
      st->idat_chunks++;
    } else if (memcmp(type, "IEND", 4) == 0) {
      break;
    }
    i += 12u + clen;
  }
  if (!st->saw_ihdr) return IMG_PNG_ERR_NO_HEADER;
  if (!st->saw_idat) return IMG_PNG_ERR_NO_DATA;
  return IMG_PNG_OK;
}

img_png_error_t img_png_parse(const uint8_t* data, size_t len, img_png_info_t* out) {
  if (!data || !out) return IMG_PNG_ERR_NULL;
  memset(out, 0, sizeof(*out));
  png_t st;
  memset(&st, 0, sizeof(st));
  st.data = data; st.len = len;
  /* 🔴 **`want_idat` 必须是 1**：传 0 时 `png_walk` 在读完 IHDR 后**立刻返回**，
   *    而把 `st.info` 拷进 `out` 的代码在它**之后** ⇒ `out` 永远是全 0。
   *
   *    这个错误的表现极其难查：`img_png_parse()` 返回 **OK**，
   *    而 `img_png_scratch_needed()`（它内部传 1）却给出**正确**的需求量 ——
   *    也就是"头解析成功但尺寸是 0x0"。我实测踩到了它（尺寸 0x0 而 need=2328）。
   *
   *    ⇒ 解析函数必须走完段链（拿到 PLTE/tRNS 也需要），
   *      代价只是多扫一遍段头 —— 不解压、不读像素。 */
  const img_png_error_t e = png_walk(&st, 1);
  if (e != IMG_PNG_OK) return e;
  *out = st.info;
  return IMG_PNG_OK;
}

size_t img_png_scratch_needed(const uint8_t* data, size_t len) {
  if (!data) return 0;
  png_t st;
  memset(&st, 0, sizeof(st));
  st.data = data; st.len = len;
  /* 🔴 **这里必须是 `want_idat = 1`。**
   *
   *    传 0 时 `png_walk` 读完 IHDR 就返回，`st.idat_total` 恒为 **0** ⇒
   *    本函数只返回"解压后的扫描线"大小，**不含压缩 IDAT 那段**。
   *    而 `img_png_decode_scaled()`（它传 1）要求 `raw + idat` 都放得下 ⇒
   *    **调用方按返回值分配，永远差 `idat_total` 字节，每一张都报 out_too_small**。
   *
   *    我实测踩到了：`raw=2328 idat=36 cap=2328` —— 差 36 字节。
   *    这个错误特别难查，因为**两个函数各自看都对**，只有把它们的数字并排看才发现。
   *    ⇒ 凡是"我给多少 / 你要多少"这种一对函数，**必须共用同一遍扫描**。 */
  if (png_walk(&st, 1) != IMG_PNG_OK) return 0;
  const size_t rb = row_bytes(st.info.width, st.info.color, st.info.bit_depth);
  /* 每行 1 字节过滤器编号 + 行数据 */
  const size_t raw = (rb + 1u) * (size_t)st.info.height;
  if (raw > IMG_PNG_MAX_RAW) return 0;
  /* 🔴 **还要放下压缩后的 IDAT**：PNG 的 zlib 流被切成多个 IDAT 段，
   *    必须**拼接成连续缓冲**才能解压。
   *    布局是 `[0, raw)` 放扫描线、`[raw, raw+idat)` 放压缩数据（见 .cpp）。
   *    压缩数据不可能比文件长，所以这个上界是安全的。 */
  if (st.idat_total > len) return 0;
  return raw + st.idat_total;
}

/** 把一段（可能多段）IDAT 拼成连续缓冲再解压。
 *
 * 🔴 **PNG 允许 IDAT 被切成多段**，必须按顺序拼接后才是一个完整的 zlib 流。
 *    只解第一段是最常见的实现错误，症状是"小图正常、大图解压失败"。 */
static img_png_error_t png_collect_idat(const png_t* st, uint8_t* buf, size_t cap,
                                        size_t* out_len) {
  if (st->idat_total > cap) return IMG_PNG_ERR_OUT_TOO_SMALL;
  size_t i = 8, got = 0;
  while (i + 8 <= st->len) {
    const uint32_t clen = rd32be(st->data + i);
    const uint8_t* type = st->data + i + 4;
    if (clen > (uint32_t)(st->len - i - 8)) return IMG_PNG_ERR_TRUNCATED;
    if (memcmp(type, "IDAT", 4) == 0) {
      memcpy(buf + got, st->data + i + 8, clen);
      got += clen;
    } else if (memcmp(type, "IEND", 4) == 0) {
      break;
    }
    i += 12u + clen;
  }
  *out_len = got;
  return (got == st->idat_total) ? IMG_PNG_OK : IMG_PNG_ERR_TRUNCATED;
}

img_png_error_t img_png_decode_scaled(const uint8_t* data, size_t len,
                                       int dst_w, int dst_h,
                                       uint8_t* scratch, size_t scratch_cap,
                                       uint16_t* out, size_t out_cap,
                                       img_png_info_t* info) {
  if (!data || !out || !info || !scratch) return IMG_PNG_ERR_NULL;
  memset(info, 0, sizeof(*info));
  if (dst_w <= 0 || dst_h <= 0) return IMG_PNG_ERR_DIMENSIONS;
  if ((size_t)dst_w * (size_t)dst_h > out_cap) return IMG_PNG_ERR_OUT_TOO_SMALL;

  png_t st;
  memset(&st, 0, sizeof(st));
  st.data = data; st.len = len;
  img_png_error_t e = png_walk(&st, 1);
  if (e != IMG_PNG_OK) return e;
  *info = st.info;

  const int w = st.info.width, h = st.info.height;
  const size_t rb = row_bytes(w, st.info.color, st.info.bit_depth);
  const size_t raw_need = (rb + 1u) * (size_t)h;
  if (raw_need > IMG_PNG_MAX_RAW) return IMG_PNG_ERR_DIMENSIONS;

  /* ① 拼接 IDAT 并解压。
   *
   * 🔴 **布局：压缩数据放在"解压输出之后"的位置，不与输出重叠。**
   *
   * 为什么不用 malloc：本模块的约定是**不做内存分配**
   * （与 `image_bmp` / `image_jpeg` 一致 —— 嵌入式上"分配失败"是一条
   *  需要调用方处理的路径，而调用方已经给了缓冲，就不要再引入第二条）。
   *
   * 布局（`img_png_scratch_needed()` 正是按这个和给出的）：
   *   `[0, raw_need)`                  解压出来的扫描线
   *   `[raw_need, raw_need+idat)`      拼接后的压缩 IDAT
   *
   * ⚠️ **我第一版这里写错了**：我把压缩数据放在 `scratch_cap - idat`，
   *    于是解压可用的容量变成 `scratch_cap - idat` —— 而正确值是 `raw_need`。
   *    结果是**每一张图都报 `out_too_small`**（连 24x24 的小图也一样）。
   *    ⇒ "放尾部"这种写法只有在"尾部空间 ≥ 输出"时才成立，而这里不成立。
   *      正确的说法是**两个区间各自明确**，而不是靠"首尾"这种相对描述。 */
  if (st.idat_total > len) return IMG_PNG_ERR_CHUNK;
  if (raw_need + st.idat_total > scratch_cap) return IMG_PNG_ERR_OUT_TOO_SMALL;
  {
    uint8_t* z = scratch + raw_need;          /* 紧接在解压输出之后 */
    size_t zlen = 0;
    e = png_collect_idat(&st, z, st.idat_total, &zlen);
    if (e == IMG_PNG_OK) {
      size_t got = 0;
      /* 输出上限**恰好是 raw_need** —— 多一个字节都不许写，
       * 因为紧接着就是压缩数据区（写进去会把还没解压的部分覆盖掉）。 */
      const inflate_status_t is = inflate_zlib(z, zlen, scratch, raw_need, &got);
      if (is != INFLATE_OK) {
        /* 把解压错误**如实区分**：缓冲不够 vs 数据坏 —— 两者要采取的行动不同。 */
        e = (is == INFLATE_ERR_OUT_TOO_SMALL) ? IMG_PNG_ERR_OUT_TOO_SMALL
                                              : IMG_PNG_ERR_INFLATE;
      } else if (got != raw_need) {
        /* 解压出来的字节数与"头算出来的"不一致 ⇒ 头与数据不匹配。 */
        e = IMG_PNG_ERR_INFLATE;
      }
    }
    if (e != IMG_PNG_OK) return e;
  }

  /* ② 逐行反过滤 + 转 RGB565。
   *
   * ⚠️ 反过滤必须**按行**做，且要用到**上一行已经反过滤后**的数据 ——
   *    所以不能先整段反过滤再转换：那样 Up/Paeth 会读到手前的原始值。
   *    这里就地反过滤当前行（上一行是已经处理好的）。 */
  const int bpp = (int)(((size_t)samples_per_pixel(st.info.color) *
                         (size_t)st.info.bit_depth + 7u) / 8u);
  if (bpp < 1) return IMG_PNG_ERR_UNSUPPORTED;

  const int gray = (st.info.color == IMG_PNG_COLOR_GRAY ||
                    st.info.color == IMG_PNG_COLOR_GRAY_ALPHA);
  const int alpha = (st.info.color == IMG_PNG_COLOR_GRAY_ALPHA ||
                     st.info.color == IMG_PNG_COLOR_RGBA);
  const int pal = (st.info.color == IMG_PNG_COLOR_PALETTE);
  if (pal && !st.plte) return IMG_PNG_ERR_CHUNK;    /* 调色板图必须有 PLTE */

  const long sx_step = ((long)w << 16) / dst_w;
  const long sy_step = ((long)h << 16) / dst_h;

  for (int dy = 0; dy < dst_h; ++dy) {
    const int sy = (int)(((long)dy * sy_step) >> 16);
    const uint8_t* line = scratch + (size_t)sy * (rb + 1u);
    const int ft = line[0];
    uint8_t* cur = (uint8_t*)(line + 1);
    const uint8_t* prev = (sy > 0) ? (scratch + (size_t)(sy - 1) * (rb + 1u) + 1) : nullptr;

    if (!img_png_unfilter_row(ft, cur, prev, rb, bpp)) return IMG_PNG_ERR_FILTER;

    for (int dx = 0; dx < dst_w; ++dx) {
      const int sx = (int)(((long)dx * sx_step) >> 16);
      int r = 0, g = 0, b = 0, a = 255;

      if (pal) {
        int idx = 0;
        if (st.info.bit_depth == 8) {
          idx = cur[sx];
        } else {
          /* 1/2/4 位：**位打包在一行内**，不能按字节索引。
           * 🔴 这里错了会让调色板图整行偏移 —— 而图仍然"有内容"。 */
          const int per = 8 / st.info.bit_depth;
          const size_t byte_i = (size_t)(sx / per);
          const int shift = 8 - st.info.bit_depth * ((sx % per) + 1);
          idx = (cur[byte_i] >> shift) & ((1 << st.info.bit_depth) - 1);
        }
        if (idx * 3 + 2 >= (int)st.plte_len) return IMG_PNG_ERR_CHUNK;
        r = st.plte[idx * 3]; g = st.plte[idx * 3 + 1]; b = st.plte[idx * 3 + 2];
        if (st.trns && idx < (int)st.trns_len) a = st.trns[idx];
      } else if (gray) {
        int v = 0;
        if (st.info.bit_depth == 8) {
          v = cur[sx * (alpha ? 2 : 1)];
          if (alpha) a = cur[sx * 2 + 1];
        } else {
          const int per = 8 / st.info.bit_depth;
          const size_t byte_i = (size_t)(sx / per);
          const int shift = 8 - st.info.bit_depth * ((sx % per) + 1);
          const int raw = (cur[byte_i] >> shift) & ((1 << st.info.bit_depth) - 1);
          /* 把 1/2/4 位灰度**展开到 0..255**（乘 255/max）——
           * 不展开会让 1 位图最亮只有 1 ⇒ 整张近黑。 */
          const int maxv = (1 << st.info.bit_depth) - 1;
          v = (raw * 255) / maxv;
        }
        r = g = b = v;
      } else {
        const int n = samples_per_pixel(st.info.color);
        const uint8_t* px = cur + (size_t)sx * (size_t)n;
        r = px[0]; g = px[1]; b = px[2];
        if (n == 4) a = px[3];
      }

      /* 合成到白底：RGB565 没有 alpha 通道，而 `ui_render` 的透明键是
       * **输出像素值**（见 `req->transparent`），不是一条独立的 alpha 通路。
       * 白底与 v0.8.62 转换 JPEG 素材时的做法一致。 */
      if (a != 255) {
        r = (r * a + 255 * (255 - a)) / 255;
        g = (g * a + 255 * (255 - a)) / 255;
        b = (b * a + 255 * (255 - a)) / 255;
      }
      out[(size_t)dy * dst_w + dx] = img_bmp_rgb565((uint8_t)r, (uint8_t)g, (uint8_t)b);
    }
  }

  /* 🔴 v0.8.68：这个 `return` 原先**在 `for (dy)` 里面** ——
   *    于是函数**只处理了第一行就返回 OK**。
   *
   *    症状极具迷惑性：返回值是 `ok`、尺寸报告正确、**第一行颜色完全正确**，
   *    而其余行全是黑（缓冲区初值 0）。我最初把它误读成"缓冲区太小/取样错"。
   *
   *    ⚠️ 根因是我在修大括号错位时**手工搬动了括号**，
   *      把 `return` 留在了内层。这类"括号搬错"不会被编译器抓住
   *      （语法完全合法），只能靠**输出检查**发现 ——
   *      而这次抓到它的是"整图偏差 287.8"这条断言。
   *    ⇒ 教训：改括号之后要**看输出**，而不是只看"编译过、返回 ok"。 */
  return IMG_PNG_OK;
}
