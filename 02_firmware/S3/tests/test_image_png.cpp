/**
 * @file test_image_png.cpp
 * @brief PNG 解码与 DEFLATE 解压的宿主机测试。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 素材是**真 PNG**，不是合成的字节流
 * ══════════════════════════════════════════════════════════════════════════
 * `tests/assets/png/` 下的图由 Python 的 `zlib` 生成（见本文件末尾的说明），
 * 覆盖 5 种颜色类型、4 种位深、5 种行过滤器，以及两种**必须被拒**的形态。
 *
 * ⚠️ 为什么不用合成字节：v0.8.58 我在**合成**的字节流上连写错三条断言，
 *    而实现是对的 —— **合成数据测试的是"我以为的格式"，不是"真的格式"**。
 *    真 PNG 由独立实现（Python zlib）产生，所以能验到我这边的错。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 断言的两条主线
 * ══════════════════════════════════════════════════════════════════════════
 * ① **不变量**（不依赖参考实现）：
 *    · 纯色图必须解成那个颜色；
 *    · **5 种行过滤器对同一份像素必须解出逐字节相同的结果** ——
 *      这条特别有力：它把"过滤器实现"与"像素计算"**解耦**，
 *      任何一处错都会让五张图不一致。
 *    · 灰度渐变必须中性、单调；
 *    · 1 位图的黑必须是**黑**（0），白必须是**白**（255）——
 *      不把 1/2/4 位展开到 0..255 的话，最亮只有 1，整张近黑。
 *
 * ② **失败面**：隔行、16 位、坏 Adler-32、scratch 不足、
 *    输出缓冲不足 —— 每一种都必须**明确失败**，而不是解出半张图。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
#include <fstream>
#include <string>

#include "image_png.h"
#include "inflate.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static std::vector<uint8_t> load(const char* rel) {
  std::ifstream f(rel, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)),
                               std::istreambuf_iterator<char>());
}

struct Rgb { int r, g, b; };
static Rgb unpack(uint16_t px) {
  Rgb c;
  c.r = ((px >> 11) & 31) * 255 / 31;
  c.g = ((px >> 5) & 63) * 255 / 63;
  c.b = (px & 31) * 255 / 31;
  return c;
}


int main() {
  printf("=== PNG 解码 / DEFLATE 解压 ===\n\n");
  const char* A = "02_firmware/S3/tests/assets/png/";

  /* ---- 1. 真实素材：头部解析 ---- */
  printf("[1] 头部解析\n");
  {
    struct T { const char* n; int w, h, depth, color; };
    T ts[] = {
      { "rgb8_32x24.png",   32, 24, 8, 2 },
      { "rgba8_16x16.png",  16, 16, 8, 6 },
      { "gray8_64x64.png",  64, 64, 8, 0 },
      { "pal8_32x32.png",   32, 32, 8, 3 },
      { "pal4_16x16.png",   16, 16, 4, 3 },
      { "gray1_16x16.png",  16, 16, 1, 0 },
      { "graya8_16x16.png", 16, 16, 8, 4 },
    };
    int bad = 0;
    for (size_t i = 0; i < sizeof(ts)/sizeof(ts[0]); ++i) {
      char p[256]; snprintf(p, sizeof(p), "%s%s", A, ts[i].n);
      const std::vector<uint8_t> d = load(p);
      img_png_info_t in;
      const img_png_error_t e = img_png_parse(d.data(), d.size(), &in);
      if (e != IMG_PNG_OK || in.width != ts[i].w || in.height != ts[i].h ||
          in.bit_depth != ts[i].depth || (int)in.color != ts[i].color) {
        ++bad;
        printf("       [diag] %s -> %s %dx%d d=%d c=%d\n", ts[i].n, img_png_error_name(e),
               in.width, in.height, in.bit_depth, (int)in.color);
      }
    }
    check(bad == 0, "**七张图的尺寸/位深/颜色类型都解析正确**");
  }

  /* ---- 2. 🔴 五种行过滤器必须解出**逐字节相同**的结果 ---- */
  printf("\n[2] 五种行过滤器（同一份像素）\n");
  {
    std::vector<uint16_t> ref;
    int mismatch = 0, failed = 0;
    for (int ft = 0; ft < 5; ++ft) {
      char p[256]; snprintf(p, sizeof(p), "%s%srgb8_24x24_f%d.png", A, "", ft);
      const std::vector<uint8_t> d = load(p);
      img_png_info_t in;
      if (img_png_parse(d.data(), d.size(), &in) != IMG_PNG_OK) { ++failed; continue; }
      const size_t need = img_png_scratch_needed(d.data(), d.size());
      std::vector<uint8_t> sc(need ? need : 1, 0);
      std::vector<uint16_t> px((size_t)in.width * in.height);
      img_png_info_t di;
      const img_png_error_t e = img_png_decode_scaled(d.data(), d.size(), in.width, in.height,
                                                      sc.data(), sc.size(), px.data(), px.size(), &di);
      if (e != IMG_PNG_OK) {
        ++failed;
        printf("       [diag] filter %d -> %s\n", ft, img_png_error_name(e));
        continue;
      }
      if (ref.empty()) ref = px;
      else if (memcmp(ref.data(), px.data(), ref.size() * sizeof(uint16_t)) != 0) {
        ++mismatch;
        printf("       [diag] filter %d 解出的像素与 filter 0 不同\n", ft);
      }
    }
    check(failed == 0, "五种过滤器都能解开");
    /* 🔴 这条是本组最有价值的一条：它把"过滤器实现"与"像素计算"**解耦** ——
     *    任何一处写错，五张图就不可能逐字节相同。 */
    check(mismatch == 0, "**五种过滤器解出逐字节相同的结果**（过滤与像素计算都正确）");
  }

  /* ---- 3. 纯色图：必须解成那个颜色 ---- */
  printf("\n[3] 纯色与合成\n");
  {
    const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/png/rgb8_32x24.png");
    img_png_info_t in;
    img_png_parse(d.data(), d.size(), &in);
    const size_t need = img_png_scratch_needed(d.data(), d.size());
    std::vector<uint8_t> sc(need, 0);
    std::vector<uint16_t> px((size_t)in.width * in.height);
    img_png_info_t di;
    const img_png_error_t e = img_png_decode_scaled(d.data(), d.size(), in.width, in.height,
                                                    sc.data(), sc.size(), px.data(), px.size(), &di);
    check(e == IMG_PNG_OK, "RGB8 纯色图解码成功");
    long maxd = 0; double sum = 0;
    for (size_t k = 0; k < px.size(); ++k) {
      const Rgb c = unpack(px[k]);
      const long dd = labs(c.r - 200) + labs(c.g - 40) + labs(c.b - 60);
      if (dd > maxd) maxd = dd;
      sum += (double)dd;
    }
    printf("       [info] 平均偏差 %.1f，最大 %ld（源 200,40,60）\n", sum / px.size(), maxd);
    /* PNG 是**无损**的：偏差应该只来自 RGB565 量化。 */
    check(maxd <= 9, "**PNG 无损 ⇒ 偏差只来自 RGB565 量化**（最大 ≤ 9）");
  }
  {
    /* Alpha 合成：左半不透明红，右半 50% 红叠白 */
    const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/png/rgba8_16x16.png");
    img_png_info_t in;
    img_png_parse(d.data(), d.size(), &in);
    const size_t need = img_png_scratch_needed(d.data(), d.size());
    std::vector<uint8_t> sc(need, 0);
    std::vector<uint16_t> px((size_t)in.width * in.height);
    img_png_info_t di;
    const img_png_error_t e = img_png_decode_scaled(d.data(), d.size(), in.width, in.height,
                                                    sc.data(), sc.size(), px.data(), px.size(), &di);
    check(e == IMG_PNG_OK, "RGBA 图解码成功");
    const Rgb left  = unpack(px[0]);                    /* 不透明 */
    const Rgb right = unpack(px[in.width - 1]);         /* 50% 叠白 */
    printf("       [info] 左（alpha=255）=(%d,%d,%d)  右（alpha=128）=(%d,%d,%d)\n",
           left.r, left.g, left.b, right.r, right.g, right.b);
    check(left.r > 180 && left.g < 70, "**不透明处保持原色**");
    /* 50% 红叠白：R=(200*128+255*127)/255≈227, G=(40*128+255*127)/255≈147 */
    check(right.r > left.r - 6 && right.g > left.g + 60,
          "**50% 透明处被合成到白底**（而不是被当成不透明）");
  }

  /* ---- 4. 灰度：中性 + 渐变 + 位深展开 ---- */
  printf("\n[4] 灰度与位深展开\n");
  {
    const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/png/gray8_64x64.png");
    img_png_info_t in;
    img_png_parse(d.data(), d.size(), &in);
    const size_t need = img_png_scratch_needed(d.data(), d.size());
    std::vector<uint8_t> sc(need, 0);
    std::vector<uint16_t> px((size_t)in.width * in.height);
    img_png_info_t di;
    const img_png_error_t e = img_png_decode_scaled(d.data(), d.size(), in.width, in.height,
                                                    sc.data(), sc.size(), px.data(), px.size(), &di);
    check(e == IMG_PNG_OK, "Gray8 渐变解码成功");
    long maxc = 0;
    for (size_t k = 0; k < px.size(); ++k) {
      const Rgb c = unpack(px[k]);
      const int mx = c.r > c.g ? (c.r > c.b ? c.r : c.b) : (c.g > c.b ? c.g : c.b);
      const int mn = c.r < c.g ? (c.r < c.b ? c.r : c.b) : (c.g < c.b ? c.g : c.b);
      if (mx - mn > maxc) maxc = mx - mn;
    }
    printf("       [info] 灰度最大彩度 = %ld\n", maxc);
    check(maxc <= 8, "**灰度图完全中性**（GRAY 走的是 r=g=b）");
    int nonmono = 0, prev = -1;
    for (int i = 0; i < 64; ++i) {
      const Rgb c = unpack(px[(size_t)i * 64 + i]);
      const int Y = (c.r + c.g + c.b) / 3;
      if (prev >= 0 && Y < prev - 4) ++nonmono;
      prev = Y;
    }
    check(nonmono == 0, "**沿对角线亮度不减**（渐变方向正确）");
  }
  {
    /* 1 位图：左半黑（0）、右半白（255）。
     * 🔴 不把 1/2/4 位展开到 0..255 的话，白会变成 1 ⇒ 整张近黑。 */
    const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/png/gray1_16x16.png");
    img_png_info_t in;
    img_png_parse(d.data(), d.size(), &in);
    const size_t need = img_png_scratch_needed(d.data(), d.size());
    std::vector<uint8_t> sc(need, 0);
    std::vector<uint16_t> px((size_t)in.width * in.height);
    img_png_info_t di;
    const img_png_error_t e = img_png_decode_scaled(d.data(), d.size(), in.width, in.height,
                                                    sc.data(), sc.size(), px.data(), px.size(), &di);
    check(e == IMG_PNG_OK, "Gray1 解码成功");
    const Rgb black = unpack(px[0]);                 /* x=0 -> 0 */
    const Rgb white = unpack(px[in.width - 1]);      /* x=15 -> 1 */
    printf("       [info] 1 位图：黑=(%d,%d,%d) 白=(%d,%d,%d)\n",
           black.r, black.g, black.b, white.r, white.g, white.b);
    check(black.r < 12 && black.g < 12 && black.b < 12, "**1 位的 0 解成黑**");
    check(white.r > 240 && white.g > 240 && white.b > 240,
          "**1 位的 1 解成白（255），不是 1**（位深必须展开到 0..255）");
  }
  {
    /* 4 位调色板：索引打包在一行内，两个像素共用一个字节。
     * 索引按 (x/2 + y/8) % 2 交替 —— 首像素索引 0 = (200,40,60)。 */
    const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/png/pal4_16x16.png");
    img_png_info_t in;
    img_png_parse(d.data(), d.size(), &in);
    check(in.palette_entries == 2, "4 位调色板图报告 2 项");
    const size_t need = img_png_scratch_needed(d.data(), d.size());
    std::vector<uint8_t> sc(need, 0);
    std::vector<uint16_t> px((size_t)in.width * in.height);
    img_png_info_t di;
    const img_png_error_t e = img_png_decode_scaled(d.data(), d.size(), in.width, in.height,
                                                    sc.data(), sc.size(), px.data(), px.size(), &di);
    check(e == IMG_PNG_OK, "4 位调色板解码成功");
    const Rgb p0 = unpack(px[0]);
    printf("       [info] 4 位调色板首像素 = (%d,%d,%d)，期望 (200,40,60)\n", p0.r, p0.g, p0.b);
    check(labs(p0.r - 200) + labs(p0.g - 40) + labs(p0.b - 60) <= 9,
          "**4 位调色板索引取对**（位打包在一行内）");
    /* 相邻两个像素必须不同 —— 若把"每字节一个索引"写错，它们会相同 */
    const Rgb p1 = unpack(px[1]);
    check(p0.r != p1.r || p0.g != p1.g || p0.b != p1.b,
          "**相邻两像素索引不同**（打包没被当成每字节一个）");
  }

  /* ---- 5. 🔴 必须明确拒绝的形态 ---- */
  printf("\n[5] 必须明确拒绝\n");
  {
    const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/png/interlaced_16x16.png");
    img_png_info_t in;
    const img_png_error_t e = img_png_parse(d.data(), d.size(), &in);
    printf("       [info] 隔行 -> %s\n", img_png_error_name(e));
    /* 🔴 **必须是"隔行不支持"这个具体错误**，而不是笼统的失败 ——
     *    否则用户不知道该"换工具重存"还是"文件坏了"。 */
    check(e == IMG_PNG_ERR_INTERLACED, "**隔行扫描 -> 明确报 interlaced**（不猜、不错解）");
  }
  {
    const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/png/rgb16_8x8.png");
    img_png_info_t in;
    const img_png_error_t e = img_png_parse(d.data(), d.size(), &in);
    printf("       [info] 16 位/通道 -> %s\n", img_png_error_name(e));
    check(e == IMG_PNG_ERR_UNSUPPORTED, "**16 位/通道 -> 明确报 unsupported**（不静默截断）");
  }
  {
    const std::vector<uint8_t> d0 = load("02_firmware/S3/tests/assets/png/rgb8_32x24.png");
    check(img_png_parse(d0.data(), d0.size(), nullptr) == IMG_PNG_ERR_NULL, "info=nullptr -> NULL");
    check(img_png_parse(nullptr, 0, nullptr) == IMG_PNG_ERR_NULL, "data=nullptr -> NULL");
    const uint8_t notpng[8] = { 0xFF, 0xD8, 0xFF, 0xE0, 0, 0, 0, 0 };
    img_png_info_t in;
    check(img_png_parse(notpng, sizeof(notpng), &in) == IMG_PNG_ERR_NOT_PNG,
          "**JPEG 头 -> NOT_PNG**（不是含混的解析失败）");
  }
  {
    /* scratch 差一点点：必须明确拒绝，不越界写 */
    std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/png/rgb8_32x24.png");
    img_png_info_t in;
    img_png_parse(d.data(), d.size(), &in);
    const size_t need = img_png_scratch_needed(d.data(), d.size());
    std::vector<uint8_t> sc(need - 1, 0);
    std::vector<uint16_t> px((size_t)in.width * in.height);
    img_png_info_t di;
    const img_png_error_t e = img_png_decode_scaled(d.data(), d.size(), in.width, in.height,
                                                    sc.data(), sc.size(), px.data(), px.size(), &di);
    check(e == IMG_PNG_ERR_OUT_TOO_SMALL, "**scratch 少 1 字节 -> OUT_TOO_SMALL**（不越界写）");

    std::vector<uint8_t> sc2(need, 0);
    uint16_t small[4];
    check(img_png_decode_scaled(d.data(), d.size(), in.width, in.height,
                                sc2.data(), sc2.size(), small, 4, &di)
          == IMG_PNG_ERR_OUT_TOO_SMALL, "输出缓冲不足 -> OUT_TOO_SMALL");
  }
  {
    /* 坏掉的 Adler-32 必须被抓住 —— 只靠 DEFLATE 自身可能解出"看似合理的垃圾" */
    std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/png/rgb8_32x24.png");
    img_png_info_t in;
    img_png_parse(d.data(), d.size(), &in);
    const size_t need = img_png_scratch_needed(d.data(), d.size());
    /* 把最后一个 IDAT 的末尾字节翻掉（那里正是 zlib 的 Adler-32 高字节附近） */
    /* 🔴 **扫描所有 IDAT 数据字节，而不是猜一个偏移量。**
     *
     *    我第一版写的是"翻掉 `d.size() - 12`" —— 那是**结构字节**（IEND 的 CRC），
     *    结果报 `truncated`（段结构坏了），**不是** `inflate`。
     *    而断言写的是 `IMG_PNG_ERR_INFLATE` ⇒ 红。
     *
     *    ⇒ **"报错了"不等于"报的是我预期的那种错"**：不同的错误指向不同的
     *      修复动作（换文件 vs 改解码器），所以断言必须钉到**具体错误**。
     *
     *    这里遍历 IDAT 数据区（从第 41 字节起，见素材说明），
     *    要求**至少有一个**字节的篡改能让解码以 `INFLATE` 失败 ——
     *    也就是"压缩数据本身被校验住了"。 */
    int caught_inflate = 0, caught_other = 0, caught_ok = 0;
    char first_other[32] = {0};
    for (size_t i = 41; i + 12 < d.size() && caught_inflate == 0; ++i) {
      std::vector<uint8_t> m = d;
      m[i] ^= 0x01;
      std::vector<uint8_t> sc(need, 0);
      std::vector<uint16_t> px((size_t)in.width * in.height);
      img_png_info_t di;
      const img_png_error_t e = img_png_decode_scaled(m.data(), m.size(), in.width, in.height,
                                                      sc.data(), sc.size(), px.data(), px.size(), &di);
      if (e == IMG_PNG_ERR_INFLATE) ++caught_inflate;
      else if (e == IMG_PNG_OK) ++caught_ok;
      else { ++caught_other; if (!first_other[0]) snprintf(first_other, sizeof(first_other), "%s", img_png_error_name(e)); }
      if (caught_inflate) printf("       [info] 篡改第 %u 字节 -> inflate 失败\n", (unsigned)i);
    }
    printf("       [info] 扫描结果：inflate=%d other=%d ok=%d（首个其它错=%s）\n",
           caught_inflate, caught_other, caught_ok, first_other[0] ? first_other : "-");
    check(caught_inflate > 0,
          "**篡改的压缩数据 -> INFLATE 失败**（Adler-32 / DEFLATE 校验住了）");
  }

  /* ---- 6. 缩放：解到一半尺寸仍是同一个颜色 ---- */
  printf("\n[6] 缩放\n");
  {
    const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/png/rgb8_32x24.png");
    img_png_info_t in;
    img_png_parse(d.data(), d.size(), &in);
    const size_t need = img_png_scratch_needed(d.data(), d.size());
    std::vector<uint8_t> sc(need, 0);
    std::vector<uint16_t> px(16 * 12);
    img_png_info_t di;
    const img_png_error_t e = img_png_decode_scaled(d.data(), d.size(), 16, 12,
                                                    sc.data(), sc.size(), px.data(), px.size(), &di);
    check(e == IMG_PNG_OK, "缩放到一半尺寸可解码");
    const Rgb m = unpack(px[px.size() / 2 + 4]);
    check(labs(m.r - 200) + labs(m.g - 40) + labs(m.b - 60) <= 12,
          "**缩略后仍是同一个颜色**（取样没有取错位置）");
  }

  /* ---- 7. DEFLATE：存储块 / 固定块 / 动态块 + zlib 校验 ---- */
  printf("\n[7] DEFLATE 与 zlib\n");
  {
    /* 手工造一个**存储块**（BTYPE=0）：最容易写的块类型，
     * 也是动态块跑通之后最容易被忽略的那条路径。 */
    static const uint8_t stored[16] = {
      0x01, 0x05, 0x00, 0xFA, 0xFF,           /* BFINAL=1,BTYPE=00, LEN=5, NLEN=~5 */
      'H', 'e', 'l', 'l', 'o',
      0, 0, 0, 0, 0, 0
    };
    uint8_t out[32];
    size_t got = 0;
    const inflate_status_t st = inflate_raw(stored, 10, out, sizeof(out), &got);
    check(st == INFLATE_OK && got == 5 && memcmp(out, "Hello", 5) == 0,
          "**存储块（BTYPE=0）解出 \"Hello\"**");
    /* NLEN 与 LEN 不互补必须被拒 */
    static const uint8_t badnlen[16] = { 0x01, 0x05, 0x00, 0x00, 0x00, 'H','e','l','l','o' };
    check(inflate_raw(badnlen, 10, out, sizeof(out), &got) == INFLATE_ERR_BAD_LENGTH,
          "**LEN/NLEN 不互补 -> BAD_LENGTH**");
    /* BTYPE=3 是保留值 */
    static const uint8_t res3[8] = { 0x07, 0, 0, 0, 0, 0, 0, 0 };
    check(inflate_raw(res3, sizeof(res3), out, sizeof(out), &got) == INFLATE_ERR_BAD_BLOCK,
          "**BTYPE=3（保留）-> BAD_BLOCK**");
    check(inflate_raw(nullptr, 0, out, sizeof(out), &got) == INFLATE_ERR_NULL,
          "in=nullptr -> NULL");
    check(inflate_raw(stored, 0, out, sizeof(out), &got) == INFLATE_ERR_TRUNCATED,
          "空输入 -> TRUNCATED");
  }
  {
    /* Adler-32 的已知值：zlib 规范里 "Wikipedia" 的 Adler-32 是 0x11E60398 */
    static const uint8_t s[] = "Wikipedia";
    const uint32_t a = inflate_adler32(s, 9);
    printf("       [info] adler32(\"Wikipedia\") = 0x%08X（规范值 0x11E60398）\n", a);
    check(a == 0x11E60398u, "**Adler-32 与规范值一致**");
    check(inflate_adler32(nullptr, 0) == 1u, "空串的 Adler-32 = 1");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
