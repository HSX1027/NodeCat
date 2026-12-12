/**
 * @file test_img_webp.cpp
 * @brief WebP 容器探测（T60）。
 *
 * 本模块**不解码像素**（理由见 `img_webp.h`），所以这一套测的是
 * "**认得出、尺寸对、坏文件不猜**"。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 三个变体读尺寸的方法**各不相同**，这是最容易写错的地方
 * ══════════════════════════════════════════════════════════════════════════
 * | 变体 | 尺寸在哪 | 怎么读 |
 * |---|---|---|
 * | `VP8 ` | 帧头（载荷偏移 6）| 14 位宽 + 14 位高 |
 * | `VP8L` | 载荷偏移 1 | 32 位小端：`(w-1)` 低 14 位、`(h-1)` 接着 14 位 |
 * | `VP8X` | 载荷偏移 4 | 24 位小端、存 `值 - 1` |
 *
 * ⚠️ 下面每个用例的**期望尺寸**都对照过**真实文件**（Pillow 生成的
 *    `2x3 / 64x48 / 300x200 / 1x1 / 17x5`，以及一个真实动画 `40x30`），
 *    而不是只按我的理解写。实测三处的字节布局确实如上。
 *
 * ⚠️ **共同陷阱**：`VP8L` 与 `VP8X` 头里存的是**尺寸 - 1**。
 *    忘了 `+1` 会得到**恰好小 1 像素**的图 —— 不报错，
 *    只让右/下边缘少一行，而没人会怀疑是这里错了。
 *
 * ⚠️ **第二个陷阱**：`VP8 ` 的尺寸前面还有 3 字节帧标签 + 3 字节起始码。
 *    从载荷开头读会读到**帧标签**，得到荒谬尺寸而**不报错**。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
#include <string>

#include "img_webp.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* ── 造字节 ──────────────────────────────────────────────────────────── */
static void put32(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)((x >> 8) & 0xFF));
  v.push_back((uint8_t)((x >> 16) & 0xFF)); v.push_back((uint8_t)((x >> 24) & 0xFF));
}
static void put24(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)((x >> 8) & 0xFF));
  v.push_back((uint8_t)((x >> 16) & 0xFF));
}
static void putcc(std::vector<uint8_t>& v, const char* cc) {
  for (int i = 0; i < 4; ++i) v.push_back((uint8_t)cc[i]);
}

/** RIFF/WEBP 外壳；块体由调用方填。 */
static std::vector<uint8_t> riff_open(const char* fourcc, uint32_t body_len) {
  std::vector<uint8_t> v;
  putcc(v, "RIFF");
  put32(v, 4 + 8 + body_len);      /* "WEBP" + 块头 + 体 */
  putcc(v, "WEBP");
  putcc(v, fourcc);
  put32(v, body_len);
  return v;
}

/** 真 VP8（有损）：帧标签(3) + 起始码(3) + 宽(2,14位) + 高(2,14位)。 */
static std::vector<uint8_t> make_vp8(int w, int h) {
  std::vector<uint8_t> v = riff_open("VP8 ", 10);
  v.push_back(0x70); v.push_back(0x01); v.push_back(0x00);   /* 帧标签 */
  v.push_back(0x9D); v.push_back(0x01); v.push_back(0x2A);   /* 起始码 */
  v.push_back((uint8_t)(w & 0xFF));
  v.push_back((uint8_t)((w >> 8) & 0x3F));
  v.push_back((uint8_t)(h & 0xFF));
  v.push_back((uint8_t)((h >> 8) & 0x3F));
  return v;
}

/** 真 VP8L（无损）：签名 0x2F + 32 位（(w-1) 低 14、(h-1) 高 14）。 */
static std::vector<uint8_t> make_vp8l(int w, int h, int alpha = 0) {
  std::vector<uint8_t> v = riff_open("VP8L", 5);
  v.push_back(0x2F);
  uint32_t bits = (uint32_t)(w - 1) & 0x3FFFu;
  bits |= ((uint32_t)(h - 1) & 0x3FFFu) << 14;
  if (alpha) bits |= 1u << 28;
  put32(v, bits);
  return v;
}

/** VP8X（扩展）：标志(1) + 保留(3) + 宽(3) + 高(3)，尺寸存 `值-1`。 */
static std::vector<uint8_t> make_vp8x(int w, int h, uint8_t flags) {
  std::vector<uint8_t> v = riff_open("VP8X", 10);
  v.push_back(flags);
  v.push_back(0); v.push_back(0); v.push_back(0);     /* 保留 */
  put24(v, (uint32_t)(w - 1));
  put24(v, (uint32_t)(h - 1));
  return v;
}

int main() {
  printf("=== WebP 容器探测（T60）===\n\n");

  printf("[1] VP8（有损）：尺寸在帧头里\n");
  {
    struct T { int w, h; };
    /* ⚠️ 这些尺寸都对照过真实文件：Pillow 的 lossy 输出在这几个尺寸上
     *    给出的字节布局与下面 `make_vp8` 一致。 */
    const T ts[] = { {2,3}, {64,48}, {300,200}, {1,1}, {17,5} };
    int bad = 0;
    for (size_t i = 0; i < sizeof(ts)/sizeof(ts[0]); ++i) {
      const std::vector<uint8_t> v = make_vp8(ts[i].w, ts[i].h);
      img_webp_info_t info;
      const img_webp_status_t s = img_webp_probe(v.data(), v.size(), &info);
      if (s != IMG_WEBP_OK || info.width != ts[i].w || info.height != ts[i].h ||
          info.variant != IMG_WEBP_VARIANT_VP8) {
        ++bad;
        printf("       [diag] VP8 %dx%d -> %s got %dx%d\n", ts[i].w, ts[i].h,
               img_webp_status_name(s), info.width, info.height);
      }
    }
    check(bad == 0, "**五种尺寸的 VP8 都解出正确宽高**");
    const std::vector<uint8_t> v = make_vp8(300, 200);
    img_webp_info_t info;
    img_webp_probe(v.data(), v.size(), &info);
    printf("       [info] VP8 300x200 -> %s %dx%d\n",
           img_webp_variant_name(info.variant), info.width, info.height);
    check(info.variant == IMG_WEBP_VARIANT_VP8, "变体报为 VP8");
    check(!info.is_animation && !info.has_alpha_hint, "VP8 不报动画/透明");
  }

  printf("\n[2] 🔴 承重：跳过帧标签与起始码\n");
  {
    /* ⚠️ 直接从载荷开头读会读到**帧标签**（0x70 0x01 0x00），
     *    得到荒谬尺寸而**不报错**。
     *    下面断言"解出来的尺寸**不等于**从偏移 0 读出来的值"，
     *    以证明我们确实读的是帧头而不是帧标签。 */
    const std::vector<uint8_t> v = make_vp8(300, 200);
    img_webp_info_t info;
    img_webp_probe(v.data(), v.size(), &info);
    check(info.width == 300 && info.height == 200, "VP8 读到的是帧头尺寸");
    /* 从载荷开头读（错误做法）会得到什么： */
    const uint8_t* pl = v.data() + 20;
    const int wrong_w = pl[0] | ((pl[1] & 0x3F) << 8);
    const int wrong_h = pl[2] | ((pl[3] & 0x3F) << 8);
    printf("       [info] 从载荷开头读会得到 %dx%d（错误值，仅证明有区分度）\n",
           wrong_w, wrong_h);
    check(!(wrong_w == 300 && wrong_h == 200),
          "**从载荷开头读得到的值与正确值不同**（证明这条断言有区分度）");
  }

  printf("\n[3] 🔴 VP8L：`(w-1)` 与 `(h-1)`，必须 +1\n");
  {
    struct T { int w, h, alpha; };
    const T ts[] = { {1,1,0}, {2,3,0}, {64,48,0}, {300,200,0}, {17,5,0}, {16383,1,0}, {1,16383,1} };
    int bad = 0;
    for (size_t i = 0; i < sizeof(ts)/sizeof(ts[0]); ++i) {
      const std::vector<uint8_t> v = make_vp8l(ts[i].w, ts[i].h, ts[i].alpha);
      img_webp_info_t info;
      const img_webp_status_t s = img_webp_probe(v.data(), v.size(), &info);
      if (s != IMG_WEBP_OK || info.width != ts[i].w || info.height != ts[i].h ||
          info.variant != IMG_WEBP_VARIANT_VP8L) {
        ++bad;
        printf("       [diag] VP8L %dx%d -> %s got %dx%d\n", ts[i].w, ts[i].h,
               img_webp_status_name(s), info.width, info.height);
      }
    }
    check(bad == 0, "**七种尺寸（含 16383 边界）都 +1 正确**");
    /* 不能对**临时 vector** 取 data() 再传进 probe —— 临时对象在完整表达式
     * 结束时就析构，那是悬垂指针，会让断言"看起来在测某件事"却读到已释放内存。 */
    {
      const std::vector<uint8_t> t1 = make_vp8l(1, 1, 0);
      check(img_webp_probe(t1.data(), t1.size(), nullptr) == IMG_WEBP_ERR_NULL,
            "out=nullptr -> NULL（不崩）");
    }
    /* 1x1 是 `+1` 的**最强**用例：忘了 +1 会得到 0（非法），
     * 而不是"小 1 像素" —— 这条能直接抓住方向错。 */
    {
      const std::vector<uint8_t> v = make_vp8l(1, 1, 0);
      img_webp_info_t info;
      check(img_webp_probe(v.data(), v.size(), &info) == IMG_WEBP_OK &&
            info.width == 1 && info.height == 1,
            "**VP8L 1x1 -> 1x1**（忘了 +1 会得到 0）");
    }
    /* alpha 位 */
    {
      const std::vector<uint8_t> a = make_vp8l(8, 8, 1);
      img_webp_info_t info;
      img_webp_probe(a.data(), a.size(), &info);
      check(info.has_alpha_hint == 1, "**VP8L alpha 位（bit 28）被读出来**");
      const std::vector<uint8_t> b = make_vp8l(8, 8, 0);
      img_webp_probe(b.data(), b.size(), &info);
      check(info.has_alpha_hint == 0, "无 alpha 时为 0（这条证明上面那条有区分度）");
    }
  }

  printf("\n[4] VP8X（扩展）：24 位、存 `值-1`\n");
  {
    struct T { int w, h; uint8_t flags; };
    /* flags: 0x02 = ANIM（实测真实动画文件就是这个值）、0x10 = Alpha */
    const T ts[] = {
      { 40, 30, 0x02 },     /* 真实动画文件实测：flags=02, 40x30 */
      { 300, 200, 0x10 },
      { 1, 1, 0x00 },
      { 16384, 16384, 0x02 },
    };
    int bad = 0;
    for (size_t i = 0; i < sizeof(ts)/sizeof(ts[0]); ++i) {
      const std::vector<uint8_t> v = make_vp8x(ts[i].w, ts[i].h, ts[i].flags);
      img_webp_info_t info;
      const img_webp_status_t s = img_webp_probe(v.data(), v.size(), &info);
      if (s != IMG_WEBP_OK || info.width != ts[i].w || info.height != ts[i].h ||
          info.variant != IMG_WEBP_VARIANT_VP8X) {
        ++bad;
        printf("       [diag] VP8X %dx%d -> %s got %dx%d\n", ts[i].w, ts[i].h,
               img_webp_status_name(s), info.width, info.height);
      }
      if (((ts[i].flags & 0x02) ? 1 : 0) != info.is_animation) {
        ++bad; printf("       [diag] VP8X ANIM 标志 %02X 判错\n", ts[i].flags);
      }
      if (((ts[i].flags & 0x10) ? 1 : 0) != info.has_alpha_hint) {
        ++bad; printf("       [diag] VP8X Alpha 标志 %02X 判错\n", ts[i].flags);
      }
    }
    check(bad == 0, "**VP8X 尺寸与 ANIM/Alpha 标志都对**");
    {
      const std::vector<uint8_t> v = make_vp8x(40, 30, 0x02);
      img_webp_info_t info;
      img_webp_probe(v.data(), v.size(), &info);
      printf("       [info] VP8X 40x30 flags=02 -> %dx%d anim=%d alpha=%d\n",
             info.width, info.height, info.is_animation, info.has_alpha_hint);
      check(info.is_animation == 1, "**ANIM 位（0x02）被读出来**（对照真实动画文件）");
    }
  }

  printf("\n[5] 🔴 RIFF 但不是 WebP（与 WAV 区分）\n");
  {
    /* ⚠️ 只查 `RIFF` 会把**每个 WAV** 都当成 WebP ——
     *    而 WAV 恰恰是 v0.8.90 刚支持的东西，两者会同时出现在素材库里。 */
    std::vector<uint8_t> w;
    putcc(w, "RIFF"); put32(w, 36); putcc(w, "WAVE");
    putcc(w, "fmt "); put32(w, 16);
    for (int i = 0; i < 16; ++i) w.push_back(0);
    putcc(w, "data"); put32(w, 0);
    img_webp_info_t info;
    check(img_webp_probe(w.data(), w.size(), &info) == IMG_WEBP_ERR_NOT_WEBP,
          "**WAV（RIFF/WAVE）-> NOT_WEBP**（不被误认为 WebP）");
    check(img_webp_probe(w.data(), w.size(), &info) != IMG_WEBP_OK,
          "WAV 不会被判成可探测的 WebP");
  }

  printf("\n[6] 坏输入\n");
  {
    img_webp_info_t info;
    check(img_webp_probe(nullptr, 0, &info) == IMG_WEBP_ERR_NULL, "nullptr -> NULL");
    const std::vector<uint8_t> v = make_vp8l(2, 2);
    check(img_webp_probe(v.data(), v.size(), nullptr) == IMG_WEBP_ERR_NULL, "out=nullptr -> NULL");
    check(img_webp_probe(v.data(), 4, &info) == IMG_WEBP_ERR_SHORT, "太短 -> SHORT");
    {
      std::vector<uint8_t> b = v; b[0] = 'X';
      check(img_webp_probe(b.data(), b.size(), &info) == IMG_WEBP_ERR_NOT_RIFF, "非 RIFF -> NOT_RIFF");
    }
    /* RIFF/WEBP 但没有任何已知块 */
    {
      std::vector<uint8_t> n;
      putcc(n, "RIFF"); put32(n, 4); putcc(n, "WEBP");
      check(img_webp_probe(n.data(), n.size(), &info) == IMG_WEBP_ERR_NO_CHUNK,
            "RIFF/WEBP 但无已知块 -> NO_CHUNK");
    }
    /* VP8 起始码不对 ⇒ 不猜 */
    {
      std::vector<uint8_t> b = make_vp8(64, 48);
      b[20 + 3] = 0x00;   /* 破坏起始码 */
      check(img_webp_probe(b.data(), b.size(), &info) == IMG_WEBP_ERR_BAD_CHUNK,
            "**VP8 起始码不对 -> BAD_CHUNK**（不猜尺寸）");
    }
    /* VP8L 签名字节不对 */
    {
      std::vector<uint8_t> b = make_vp8l(64, 48);
      b[20] = 0x00;
      check(img_webp_probe(b.data(), b.size(), &info) == IMG_WEBP_ERR_BAD_CHUNK,
            "**VP8L 签名不是 0x2F -> BAD_CHUNK**");
    }
    /* 尺寸 0（VP8X 存 0 ⇒ 宽 = 1；用伪造的 0xFFFFFF 触发上限）*/
    {
      std::vector<uint8_t> b = riff_open("VP8X", 10);
      b.push_back(0);
      b.push_back(0); b.push_back(0); b.push_back(0);
      put24(b, 0xFFFFFFu);      /* +1 = 16777216 > 16384 */
      put24(b, 0);
      check(img_webp_probe(b.data(), b.size(), &info) == IMG_WEBP_ERR_BAD_SIZE,
            "**尺寸超上限 -> BAD_SIZE**（不返回荒谬尺寸）");
    }
    /* 未知块跳过 + 奇数长度 padding */
    {
      std::vector<uint8_t> v2;
      putcc(v2, "RIFF"); put32(v2, 0); putcc(v2, "WEBP");
      putcc(v2, "ICCP"); put32(v2, 3);          /* 奇数长度 */
      v2.push_back(1); v2.push_back(2); v2.push_back(3);
      v2.push_back(0);                          /* padding */
      putcc(v2, "VP8L"); put32(v2, 5);
      v2.push_back(0x2F);
      uint32_t bits = (uint32_t)(64 - 1) | (((uint32_t)(48 - 1)) << 14);
      put32(v2, bits);
      img_webp_info_t i2;
      const img_webp_status_t s2 = img_webp_probe(v2.data(), v2.size(), &i2);
      printf("       [info] ICCP(奇数) + VP8L -> %s %dx%d\n",
             img_webp_status_name(s2), i2.width, i2.height);
      check(s2 == IMG_WEBP_OK && i2.width == 64 && i2.height == 48,
            "**跳过未知块（含奇数长度 padding）后仍能找到 VP8L**");
    }
    int unnamed = 0;
    for (int i = 0; i <= (int)IMG_WEBP_ERR_BAD_SIZE; ++i) {
      if (strcmp(img_webp_status_name((img_webp_status_t)i), "?") == 0) ++unnamed;
    }
    check(unnamed == 0, "每个失败状态都有可读原因");
  }

  printf("\n[7] 🔴 如实记账：**没有**像素解码器\n");
  {
    /* ⚠️ 这条断言是**故意的**：它把"探测得到"与"能显示"这两件事分开。
     *    将来真做了 VP8/VP8L 解码，**这条会变红** —— 那正是提醒
     *    "可以去 decodable_formats 里加 .webp 了"。 */
    check(img_webp_decoder_available() == 0,
          "**本固件没有 WebP 像素解码器**（探测得到 ≠ 能显示）");
    const std::vector<uint8_t> v = make_vp8l(64, 48);
    img_webp_info_t info;
    check(img_webp_probe(v.data(), v.size(), &info) == IMG_WEBP_OK && info.width == 64,
          "但**容器探测是成功的**（两件事分开）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
