/**
 * @file test_image_gif.cpp
 * @brief GIF 解码（第一帧）的宿主机测试（T52）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 素材是**真 GIF**（Python 独立实现的 LZW 编码器生成），不是合成字节
 * ══════════════════════════════════════════════════════════════════════════
 * v0.8.58 我在**合成**字节流上连写错三条断言，而实现是对的 ——
 * **合成数据测试的是"我以为的格式"，不是"真的格式"**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 断言的两条主线
 * ══════════════════════════════════════════════════════════════════════════
 * ① **不变量**：
 *    · 纯色图必须解成那个颜色；
 *    · **隔行与非隔行对同一份像素必须解出逐字节相同的结果** ——
 *      这条把"行序处理"与"像素计算"**解耦**，任何一处错都会让两张图不一致。
 *      它对应 PNG 那组里最有价值的那条（五种过滤器必须一致）；
 *    · 渐变图（需要 9/10 位码长增长）必须与源索引逐点对上 ——
 *      **码长增长时机写错时，前半张对、后半张错**，肉眼很难判断。
 *
 * ② **失败面与"如实报告"**：
 *    · 动画 GIF **只解第一帧**，且 `animated` 必须为 1 ——
 *      **静默地只显示第一帧是最坏的做法**，用户会以为解码坏了；
 *    · 坏 LZW / 截断 / 无调色板都必须明确失败；
 *    · scratch 不足必须 `OUT_TOO_SMALL`，不越界写。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
#include <fstream>

#include "image_gif.h"
#include "image_bmp.h"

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


static img_gif_error_t run(const char* path, std::vector<uint16_t>* px,
                           img_gif_info_t* info, size_t scratch_cap = 0) {
  const std::vector<uint8_t> d = load(path);
  if (d.size() < 16) return IMG_GIF_ERR_TRUNCATED;
  img_gif_info_t in;
  const img_gif_error_t pe = img_gif_parse(d.data(), d.size(), &in);
  if (pe != IMG_GIF_OK) return pe;
  const size_t need = img_gif_scratch_needed(d.data(), d.size());
  std::vector<uint8_t> sc(scratch_cap ? scratch_cap : need, 0);
  px->assign((size_t)in.width * (size_t)in.height, 0);
  return img_gif_decode_scaled(d.data(), d.size(), in.width, in.height,
                               sc.data(), sc.size(), px->data(), px->size(), info);
}

int main() {
  printf("=== GIF 解码（第一帧，T52）===\n\n");
  const char* A = "02_firmware/S3/tests/assets/gif/";

  /* ---- 1. 头部 ---- */
  printf("[1] 头部解析\n");
  {
    struct T { const char* n; int w, h; };
    const T ts[] = {
      { "flat_16x16.gif",    16, 16 },
      { "split_16x16.gif",   16, 16 },
      { "grad_64x64.gif",    64, 64 },
      { "anim_16x16.gif",    16, 16 },
    };
    int bad = 0;
    for (size_t i = 0; i < sizeof(ts)/sizeof(ts[0]); ++i) {
      char p[256]; snprintf(p, sizeof(p), "%s%s", A, ts[i].n);
      const std::vector<uint8_t> d = load(p);
      img_gif_info_t in;
      const img_gif_error_t e = img_gif_parse(d.data(), d.size(), &in);
      if (e != IMG_GIF_OK || in.width != ts[i].w || in.height != ts[i].h) {
        ++bad;
        printf("       [diag] %s -> %s %dx%d\n", ts[i].n, img_gif_error_name(e), in.width, in.height);
      }
    }
    check(bad == 0, "四张图的逻辑屏尺寸都解析正确");
  }

  /* ---- 2. 纯色 ---- */
  printf("\n[2] 纯色\n");
  {
    std::vector<uint16_t> px; img_gif_info_t in;
    const img_gif_error_t e = run("02_firmware/S3/tests/assets/gif/flat_16x16.gif", &px, &in);
    check(e == IMG_GIF_OK, "纯色图解码成功");
    if (e == IMG_GIF_OK) {
      const Rgb c0 = unpack(px[0]);
      long maxd = 0;
      for (size_t k = 0; k < px.size(); ++k) {
        const Rgb c = unpack(px[k]);
        const long d = labs(c.r - 200) + labs(c.g - 40) + labs(c.b - 60);
        if (d > maxd) maxd = d;
      }
      printf("       [info] 首像素 (%d,%d,%d)，最大偏差 %ld（源 200,40,60）\n",
             c0.r, c0.g, c0.b, maxd);
      check(maxd <= 9, "**纯色图整幅一致**（偏差只来自 RGB565 量化）");
    }
  }

  /* ---- 3. 🔴 隔行与非隔行必须一致 ---- */
  printf("\n[3] 隔行\n");
  {
    std::vector<uint16_t> a, b; img_gif_info_t ia, ib;
    const img_gif_error_t ea = run("02_firmware/S3/tests/assets/gif/split_16x16.gif", &a, &ia);
    const img_gif_error_t eb = run("02_firmware/S3/tests/assets/gif/split_16x16_i.gif", &b, &ib);
    printf("       [info] 非隔行 %s（interlaced=%d），隔行 %s（interlaced=%d）\n",
           img_gif_error_name(ea), ia.interlaced, img_gif_error_name(eb), ib.interlaced);
    check(ea == IMG_GIF_OK && eb == IMG_GIF_OK, "两张都解码成功");
    check(ib.interlaced == 1, "隔行那张报告 interlaced=1");
    check(ia.interlaced == 0, "非隔行那张报告 interlaced=0");
    /* 🔴 承重：同一份像素、两种行序 ⇒ 必须逐字节相同。
     *    这条把"行序处理"与"像素计算"解耦，任一处错都会让两张不一致。 */
    check(a.size() == b.size() && memcmp(a.data(), b.data(), a.size() * 2) == 0,
          "**隔行与非隔行解出逐字节相同的结果**（行序处理正确）");
    /* 并且左右两半确实是不同颜色 —— 否则上面那条在"整幅同色"时也成立 */
    if (a.size() >= 16) {
      const Rgb l = unpack(a[8 * 16 + 2]);
      const Rgb r = unpack(a[8 * 16 + 13]);
      printf("       [info] 左半 (%d,%d,%d) 右半 (%d,%d,%d)\n", l.r, l.g, l.b, r.r, r.g, r.b);
      check(l.r > 150 && l.r > l.g + 60, "左半是调色板第 0 项的红");
      check(r.b > 150 && r.b > r.r + 60, "右半是调色板第 1 项的蓝");
    }
  }

  /* ---- 4. 🔴 渐变图：码长增长 ---- */
  printf("\n[4] 码长增长（渐变图）\n");
  {
    std::vector<uint16_t> px; img_gif_info_t in;
    const img_gif_error_t e = run("02_firmware/S3/tests/assets/gif/grad_64x64.gif", &px, &in);
    check(e == IMG_GIF_OK, "64x64 渐变图解码成功（需要 9/10 位码长）");
    if (e == IMG_GIF_OK) {
      /* 源索引 = (x*4+y)%4，调色板 4 项互不相同 ⇒ 逐点核对索引等价于核对颜色。
       * ⚠️ **码长增长时机写错时，前半张对、后半张错** ——
       *    所以这里必须查**整个**画面，而不是只看前几行。 */
      int mismatch = 0, checked = 0;
      for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
          const int want = (x * 4 + y) % 4;
          const Rgb c = unpack(px[(size_t)y * 64 + x]);
          /* 逐项反查：这一像素更像哪一项？ */
          int best = -1; long bestd = 1L << 30;
          for (int k = 0; k < 4; ++k) {
            static const int P[4][3] = { {200,40,60}, {0,128,255}, {255,255,255}, {0,0,0} };
            const long d = labs(c.r - P[k][0]) + labs(c.g - P[k][1]) + labs(c.b - P[k][2]);
            if (d < bestd) { bestd = d; best = k; }
          }
          ++checked;
          if (best != want) {
            if (++mismatch <= 3) {
              printf("       [diag] (%d,%d) 期望索引 %d 实得 %d\n", x, y, want, best);
            }
          }
        }
      }
      printf("       [info] 核对 %d 点，错 %d 点\n", checked, mismatch);
      check(mismatch == 0, "**全画面 4096 点逐点索引正确**（含后半张）");
    }
  }

  /* ---- 5. 🔴 动画：只解第一帧，且必须**如实报告** ---- */
  printf("\n[5] 动画\n");
  {
    std::vector<uint16_t> px; img_gif_info_t in;
    const img_gif_error_t e = run("02_firmware/S3/tests/assets/gif/anim_16x16.gif", &px, &in);
    check(e == IMG_GIF_OK, "多帧 GIF 仍能解码（取第一帧）");
    printf("       [info] frames_seen=%d animated=%d\n", in.frames_seen, in.animated);
    /* 🔴 承重：**必须报告它是动画**。
     *    静默地只显示第一帧是最坏的做法 —— 用户会以为解码坏了，
     *    而真相是"我们故意只解一帧"。 */
    check(in.animated == 1, "**如实报告 animated=1**（不是假装它是静态图）");
    check(in.frames_seen >= 2, "frames_seen >= 2（文件里确实不止一帧）");
    /* 第一帧的内容仍要正确 */
    if (e == IMG_GIF_OK && px.size() >= 16) {
      const Rgb l = unpack(px[8 * 16 + 2]);
      check(l.r > 150 && l.r > l.g + 60, "**第一帧的内容正确**（左半是红）");
    }
  }

  /* ---- 6. LZW 单独验 ---- */
  printf("\n[6] LZW\n");
  {
    /* 造一段最小的 LZW：min_code_size=2（clear=4, end=5），
     * 只发一个 clear、一个字面量 0、一个 end。 */
    /* clear(4)=100b, lit(0)=000b, end(5)=101b，按 LSB-first 打包：
     * 3 位一组 ⇒ 位序 4,0,5 -> 字节： 100 000 101 -> 0b10100000 | 剩 1 位
     * 逐位算：code 4 = 100 -> bits 0..2 = 0,0,1
     *          code 0 = 000 -> bits 3..5 = 0,0,0
     *          code 5 = 101 -> bits 6..8 = 1,0,1
     * 字节0 = bit0..7 = 0,0,1,0,0,0,1,0 = 0b01000100 = 0x44
     * 字节1 = bit8    = 1 -> 0x01
     */
    const uint8_t stream[2] = { 0x44, 0x01 };
    uint8_t out[8] = {0};
    size_t got = 0;
    const img_gif_error_t e = img_gif_lzw_decode(stream, sizeof(stream), 2, out, sizeof(out), &got);
    printf("       [info] 手写码流 -> %s，解出 %u 个索引\n", img_gif_error_name(e), (unsigned)got);
    check(e == IMG_GIF_OK, "手写的最小码流能解");
    check(got == 1 && out[0] == 0, "**解出恰好一个字面量 0**");

    /* 边界 */
    check(img_gif_lzw_decode(nullptr, 0, 2, out, sizeof(out), &got) == IMG_GIF_ERR_NULL,
          "data=nullptr -> NULL");
    check(img_gif_lzw_decode(stream, sizeof(stream), 1, out, sizeof(out), &got) == IMG_GIF_ERR_BAD_LZW,
          "**min_code_size=1 被拒**（GIF 规范不允许）");
    check(img_gif_lzw_decode(stream, sizeof(stream), 9, out, sizeof(out), &got) == IMG_GIF_ERR_BAD_LZW,
          "min_code_size=9 被拒");
    /* 截断（只剩 1 字节，凑不出 9 位） */
    check(img_gif_lzw_decode(stream, 1, 2, out, sizeof(out), &got) == IMG_GIF_ERR_BAD_LZW,
          "**截断的码流被拒**（不是解出半段）");
  }

  /* ---- 7. 失败面 ---- */
  printf("\n[7] 失败面\n");
  {
    const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/gif/split_16x16.gif");
    img_gif_info_t in;
    check(img_gif_parse(nullptr, 0, &in) == IMG_GIF_ERR_NULL, "data=nullptr -> NULL");
    check(img_gif_parse(d.data(), d.size(), nullptr) == IMG_GIF_ERR_NULL, "out=nullptr -> NULL");
    /* ⚠️ 缓冲要**够长**（>= 13）才走得到签名判断 —— 我原来只给了 8 字节，
     *    于是先撞上 `TRUNCATED`，而断言期望 `NOT_GIF`。
     *    **是测试的输入不成立，不是实现错了。** */
    uint8_t notgif[16] = {0};
    memcpy(notgif, "\x89PNG\r\n\x1a\n", 8);
    check(img_gif_parse(notgif, sizeof(notgif), &in) == IMG_GIF_ERR_NOT_GIF,
          "**PNG 头 -> NOT_GIF**（不是含混的失败）");
    /* 篡改签名第 5 字节 */
    {
      std::vector<uint8_t> bad = d;
      bad[4] = 'X';
      check(img_gif_parse(bad.data(), bad.size(), &in) == IMG_GIF_ERR_NOT_GIF,
            "**签名第 5 字节被改 -> NOT_GIF**（87a/89a 之外都拒）");
    }
    /* 87a 也要认 */
    {
      std::vector<uint8_t> v87 = d;
      v87[4] = '7';
      check(img_gif_parse(v87.data(), v87.size(), &in) == IMG_GIF_OK,
            "**GIF87a 签名也认**（只差一个字符）");
    }
  }

  /* ---- 8. scratch 纪律 ---- */
  printf("\n[8] scratch\n");
  {
    const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/gif/split_16x16.gif");
    img_gif_info_t in;
    const size_t need = img_gif_scratch_needed(d.data(), d.size());
    printf("       [info] scratch 需求 = %u 字节（16x16）\n", (unsigned)need);
    check(need == 256, "**scratch 需求 = 画布像素数**（索引每像素 1 字节）");

    /* 少 1 字节必须明确拒绝，不越界写 */
    std::vector<uint8_t> sc(need - 1, 0);
    std::vector<uint16_t> px(16 * 16, 0);
    img_gif_info_t di;
    const img_gif_error_t e = img_gif_decode_scaled(d.data(), d.size(), 16, 16,
                                                    sc.data(), sc.size(), px.data(), px.size(), &di);
    check(e == IMG_GIF_ERR_OUT_TOO_SMALL, "**scratch 少 1 字节 -> OUT_TOO_SMALL**（不越界写）");

    /* 输出缓冲不足 */
    std::vector<uint8_t> sc2(need, 0);
    uint16_t small[4];
    check(img_gif_decode_scaled(d.data(), d.size(), 16, 16, sc2.data(), sc2.size(),
                                small, 4, &di) == IMG_GIF_ERR_OUT_TOO_SMALL,
          "输出缓冲不足 -> OUT_TOO_SMALL");
    /* 非法目标尺寸 */
    check(img_gif_decode_scaled(d.data(), d.size(), 0, 16, sc2.data(), sc2.size(),
                                px.data(), px.size(), &di) == IMG_GIF_ERR_DIMENSIONS,
          "dst_w=0 -> DIMENSIONS");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
