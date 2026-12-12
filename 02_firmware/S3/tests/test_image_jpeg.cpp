/**
 * @file test_image_jpeg.cpp
 * @brief `image_jpeg`：JPEG **头部解析**，用**真图**逐项验证。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这组用例用的是"真图"而不是手写字节
 * ══════════════════════════════════════════════════════════════════════════
 * `image_bmp` 的用例是**手写字节流**（BMP 头简单，手写能覆盖到坏头）。
 * JPEG 不同：段结构、量化表、采样因子都由**编码器**写进去，
 * 手写的话"我写的"和"我解析的"来自同一个理解 —— **自证**。
 *
 * ⇒ 这里用 **System.Drawing 在宿主上现生成的真 JPEG**（见 assets/）：
 *    · 尺寸是我指定的，编码器写进 SOF；
 *    · 采样因子由编码器决定（4:2:0）；
 *    · 量化表随**质量参数**变化 —— quality=100 时标准表**全是 1**，
 *      这是一个**不依赖我实现的客观锚点**。
 *
 * ⚠️ 本轮**不做像素解码**（理由见 `image_jpeg.h`）：
 *    我写得出熵解码 + 反 DCT，但**证明不了像素是对的**，
 *    而解错一张图比不显示更糟。所以这里只验证"能被客观核对"的部分。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include "image_jpeg.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static std::vector<uint8_t> load(const char* rel) {
  std::vector<uint8_t> v;
  std::ifstream f(rel, std::ios::binary);
  if (!f) return v;
  f.seekg(0, std::ios::end);
  const std::streamoff n = f.tellg();
  f.seekg(0, std::ios::beg);
  v.resize((size_t)n);
  f.read((char*)v.data(), n);
  return v;
}

/* 在字节流里独立找 SOF0 并读字段 —— **不复用被测代码**，
 * 这样"解析结果对不对"有两个独立来源。 */
struct RawSof { int found; int prec, w, h, nc; size_t off; };
static RawSof raw_sof0(const std::vector<uint8_t>& b) {
  RawSof r; memset(&r, 0, sizeof(r)); r.found = 0;
  for (size_t i = 0; i + 9 < b.size(); ++i) {
    if (b[i] == 0xFF && b[i + 1] == 0xC0) {
      r.found = 1; r.off = i;
      r.prec = b[i + 4];
      r.h = (b[i + 5] << 8) | b[i + 6];
      r.w = (b[i + 7] << 8) | b[i + 8];
      r.nc = b[i + 9];
      return r;
    }
  }
  return r;
}

/* 独立查某个标记是否存在 */
static bool has_marker(const std::vector<uint8_t>& b, uint8_t m) {
  for (size_t i = 0; i + 1 < b.size(); ++i)
    if (b[i] == 0xFF && b[i + 1] == m) return true;
  return false;
}

int main() {
  printf("=== image_jpeg 单元测试 ===\n\n");

  const char* kA = "02_firmware/S3/tests/assets/gray_16x16_q90.jpg";
  const char* kB = "02_firmware/S3/tests/assets/solid_32x24_q90.jpg";
  const char* kC = "02_firmware/S3/tests/assets/gray_64x64_q50.jpg";

  const std::vector<uint8_t> a = load(kA);
  const std::vector<uint8_t> b = load(kB);
  const std::vector<uint8_t> c = load(kC);

  printf("[0] 素材\n");
  printf("       [info] %s = %u B\n", kA, (unsigned)a.size());
  printf("       [info] %s = %u B\n", kB, (unsigned)b.size());
  printf("       [info] %s = %u B\n", kC, (unsigned)c.size());
  check(a.size() > 100 && b.size() > 100 && c.size() > 100,
        "**三张真图都读到了**（缺失会让下面的断言全部失去意义）");
  if (a.empty() || b.empty() || c.empty()) {
    printf("\n!! 素材缺失，后续断言无法进行\n");
    return 1;
  }

  /* ---- 1. 尺寸/分量与"独立读出的 SOF0"一致 ---- */
  printf("\n[1] 与独立读出的 SOF0 对照\n");
  {
    struct { const char* name; const std::vector<uint8_t>* d; } cases[] = {
      { kA, &a }, { kB, &b }, { kC, &c },
    };
    for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
      const RawSof raw = raw_sof0(*cases[i].d);
      check(raw.found == 1, "素材里确实有 SOF0");
      img_jpeg_info_t info;
      const img_jpeg_error_t e = img_jpeg_parse(cases[i].d->data(), cases[i].d->size(), &info);
      char what[160];
      snprintf(what, sizeof(what), "%s: 解析结果 = %s", cases[i].name, img_jpeg_error_name(e));
      check(e == IMG_JPEG_OK, what);
      if (e != IMG_JPEG_OK) continue;

      snprintf(what, sizeof(what), "**尺寸一致**（%dx%d）", raw.w, raw.h);
      check(info.width == raw.w && info.height == raw.h, what);
      snprintf(what, sizeof(what), "**分量数一致**（%d）", raw.nc);
      check(info.components == raw.nc, what);
      snprintf(what, sizeof(what), "精度 = 8（实测 %d）", info.precision);
      check(info.precision == 8, what);
      check(info.components >= 1 && info.components <= 3, "分量数在支持范围内");
    }
  }

  /* ---- 2. 采样因子与子采样形态 ---- */
  printf("\n[2] 子采样\n");
  {
    img_jpeg_info_t info;
    img_jpeg_parse(b.data(), b.size(), &info);
    printf("       [info] 采样因子: Y=%dx%d Cb=%dx%d Cr=%dx%d hmax=%d vmax=%d\n",
           info.comp[0].hs, info.comp[0].vs,
           info.comp[1].hs, info.comp[1].vs,
           info.comp[2].hs, info.comp[2].vs,
           info.hmax, info.vmax);
    check(info.hmax >= 1 && info.hmax <= 4, "**hmax 在合法范围**（不是 0 也不是野值）");
    check(info.vmax >= 1 && info.vmax <= 4, "vmax 在合法范围");
    /* 亮度分量必须用最大采样因子（否则色度比亮度还密，不合理） */
    check(info.comp[0].hs == info.hmax && info.comp[0].vs == info.vmax,
          "**亮度分量的采样因子等于 hmax/vmax**（Y 必须是采样基准）");
    const int ss = img_jpeg_subsampling(&info);
    printf("       [info] 子采样判据 = %d\n", ss);
    check(ss == 0 || ss == 1 || ss == 2,
          "**子采样形态可判定**（0=4:4:4 1=4:2:2 2=4:2:0，不是 -1）");
    check(img_jpeg_subsampling(nullptr) == -1, "nullptr -> -1（不崩）");

    /* 手工构造三种形态，断言判据本身 */
    img_jpeg_info_t t;
    memset(&t, 0, sizeof(t));
    t.components = 1;
    check(img_jpeg_subsampling(&t) == 0, "**灰度（1 分量）-> 4:4:4**（无子采样）");
    t.components = 3;
    t.comp[0].hs = 1; t.comp[0].vs = 1;
    check(img_jpeg_subsampling(&t) == 0, "1x1 -> 4:4:4");
    t.comp[0].hs = 2; t.comp[0].vs = 1;
    check(img_jpeg_subsampling(&t) == 1, "2x1 -> 4:2:2");
    t.comp[0].hs = 2; t.comp[0].vs = 2;
    check(img_jpeg_subsampling(&t) == 2, "2x2 -> 4:2:0");
    t.comp[0].hs = 3; t.comp[0].vs = 1;
    check(img_jpeg_subsampling(&t) == -1, "**3x1 -> -1（罕见形态不猜）**");
    t.components = 3; t.comp[0].hs = 0; t.comp[0].vs = 0;
    check(img_jpeg_subsampling(&t) == -1, "**采样因子为 0 -> -1**（不除零）");
  }

  /* ---- 3. 🔴 量化表：与"质量参数"这一客观锚点对照 ---- */
  printf("\n[3] 量化表\n");
  {
    img_jpeg_info_t q90, q50;
    img_jpeg_parse(b.data(), b.size(), &q90);
    img_jpeg_parse(c.data(), c.size(), &q50);

    const bool has_dqt = has_marker(b, 0xDB);
    printf("       [info] 文件里%s DQT 段\n", has_dqt ? "有" : "没有");
    check(q90.quant_present[0] == 1 || !has_dqt,
          "**quant_present 与文件里有没有 DQT 一致**（这是解码方必须区分的）");
    if (q90.quant_present[0]) {
      printf("       [info] q90 luma: [0]=%u [1]=%u [63]=%u\n",
             (unsigned)q90.quant[0][0], (unsigned)q90.quant[0][1],
             (unsigned)q90.quant[0][63]);
      check(q90.quant[0][0] >= 1, "**所有量化值 >= 1**（0 会让反量化把整张图抹成一片灰）");
      int all_ge1 = 1;
      for (int t = 0; t < 4; ++t) {
        if (!q90.quant_present[t]) continue;
        for (int j = 0; j < 64; ++j) if (q90.quant[t][j] == 0) all_ge1 = 0;
      }
      check(all_ge1, "**每张出现的表里都没有 0**");

      /* 🔴 顺序判据：标准 JPEG 量化表沿 **zigzag 序**递增（低频小、高频大）。
       *    若我把表按自然序错读，第一个与最后一个的关系通常不成立 ——
       *    这是一条**不依赖我实现**的客观检查。 */
      check(q90.quant[0][0] < q90.quant[0][63],
            "**按 zigzag 序读：第 0 项 < 第 63 项**（标准表由低频到高频递增）");
    }

    /* 质量越低 -> 量化值越大。这是"表真的来自文件"的强证据。 */
    if (q90.quant_present[0] && q50.quant_present[0]) {
      printf("       [info] q90[0]=%u  q50[0]=%u\n",
             (unsigned)q90.quant[0][0], (unsigned)q50.quant[0][0]);
      check(q50.quant[0][0] > q90.quant[0][0],
            "**质量 50 的量化值大于质量 90 的**（证明表随文件变化，不是常量）");
    }
  }

  /* ---- 4. 🔴 拒绝：每一种都要给**自己的**错误码 ---- */
  printf("\n[4] 拒绝与错误码\n");
  {
    img_jpeg_info_t info;

    check(img_jpeg_parse(nullptr, 0, &info) == IMG_JPEG_ERR_NULL, "data=nullptr -> NULL");
    check(img_jpeg_parse(b.data(), b.size(), nullptr) == IMG_JPEG_ERR_NULL, "out=nullptr -> NULL");

    /* 不是 JPEG：PNG 头 */
    const uint8_t png[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    check(img_jpeg_parse(png, sizeof(png), &info) == IMG_JPEG_ERR_NOT_JPEG,
          "**PNG 头 -> NOT_JPEG**（不是含混的'解析失败'）");

    /* 太短 */
    const uint8_t two[2] = { 0xFF, 0xD8 };
    check(img_jpeg_parse(two, sizeof(two), &info) == IMG_JPEG_ERR_TRUNCATED,
          "只有 SOI -> TRUNCATED");

    /* 截断的真图。
     *
     * ⚠️ 我第一版断言的是"**任何**截断都必须失败"，实测**假红**：
     *    截到 633/646 字节时仍报成功。原因不是实现错 ——
     *    本模块**只读头**，而这张图的 SOS 段在很早的位置，
     *    所以"丢了扫描数据"对头部解析来说**确实没什么可失败的**。
     *    断言写错了对象（它假设的是"整图解码器"的行为）。
     *
     * ⇒ 改成断言**两条真实性质**：
     *    ① 在 SOS **之前**截断 ⇒ 必须失败（那时头确实不完整）；
     *    ② 在 SOS **之后**截断 ⇒ 要么失败，要么成功且**参数与完整图一致** ——
     *       绝不允许"成功但给出错的数据"。 */
    size_t sos_off = b.size();
    for (size_t i = 0; i + 1 < b.size(); ++i)
      if (b[i] == 0xFF && b[i + 1] == 0xDA) { sos_off = i; break; }
    printf("       [info] SOS 段在第 %u 字节（共 %u）\n",
           (unsigned)sos_off, (unsigned)b.size());

    int before_ok = 1, after_consistent = 1;
    for (size_t cut = 4; cut < b.size(); cut += 7) {
      img_jpeg_info_t ti;
      const img_jpeg_error_t e = img_jpeg_parse(b.data(), cut, &ti);
      if (cut < sos_off) {
        if (e == IMG_JPEG_OK) { before_ok = 0; printf("       [diag] SOS 前截到 %u 仍报成功\n", (unsigned)cut); break; }
      } else if (e == IMG_JPEG_OK) {
        /* 成功就必须与完整图给同样的尺寸 —— 不能"成功但错" */
        if (ti.width != 32 || ti.height != 24) {
          after_consistent = 0;
          printf("       [diag] 截到 %u 报成功但尺寸 %dx%d\n", (unsigned)cut, ti.width, ti.height);
          break;
        }
      }
    }
    check(before_ok, "**SOS 之前截断 -> 一定失败**（头确实不完整）");
    check(after_consistent,
          "**SOS 之后截断若报成功，参数必须与完整图一致**（不允许成功但给错数据）");

    /* 渐进式：把 SOF0 的标记改成 SOF2，必须给出**专属**错误码 */
    {
      std::vector<uint8_t> prog = b;
      const RawSof raw = raw_sof0(prog);
      check(raw.found == 1, "找到 SOF0 用于改造");
      if (raw.found) {
        prog[raw.off + 1] = 0xC2;     /* SOF0 -> SOF2 */
        check(img_jpeg_parse(prog.data(), prog.size(), &info) == IMG_JPEG_ERR_PROGRESSIVE,
              "**渐进式 -> PROGRESSIVE**（专属错误码，不是笼统失败）");
        prog[raw.off + 1] = 0xC3;     /* SOF3：无损/算术 */
        check(img_jpeg_parse(prog.data(), prog.size(), &info) == IMG_JPEG_ERR_UNSUPPORTED,
              "**SOF3 -> UNSUPPORTED**（另一套熵解码，明确拒绝）");
      }
    }

    /* 精度非 8：改 SOF 的精度字节 */
    {
      std::vector<uint8_t> p12 = b;
      const RawSof raw = raw_sof0(p12);
      if (raw.found) {
        p12[raw.off + 4] = 12;
        check(img_jpeg_parse(p12.data(), p12.size(), &info) == IMG_JPEG_ERR_UNSUPPORTED,
              "**12 位精度 -> UNSUPPORTED**");
      }
    }

    /* 尺寸为 0 */
    {
      std::vector<uint8_t> z = b;
      const RawSof raw = raw_sof0(z);
      if (raw.found) {
        z[raw.off + 7] = 0; z[raw.off + 8] = 0;
        check(img_jpeg_parse(z.data(), z.size(), &info) == IMG_JPEG_ERR_DIMENSIONS,
              "**宽 0 -> DIMENSIONS**（不是崩或当成 1）");
      }
    }

    /* 段长非法（0 或 1）：必须报 MARKER，而不是死循环或越界 */
    {
      std::vector<uint8_t> bad = b;
      /* 在 APP0 处把段长改成 1 */
      for (size_t i = 2; i + 3 < bad.size(); ++i) {
        if (bad[i] == 0xFF && bad[i+1] == 0xE0) { bad[i+2] = 0; bad[i+3] = 1; break; }
      }
      const img_jpeg_error_t e = img_jpeg_parse(bad.data(), bad.size(), &info);
      check(e != IMG_JPEG_OK, "**段长 = 1 -> 明确失败**（不死循环、不越界）");
    }

    /* 每种错误码都有名字，且互不重复 */
    {
      const img_jpeg_error_t all[] = {
        IMG_JPEG_OK, IMG_JPEG_ERR_NULL, IMG_JPEG_ERR_NOT_JPEG, IMG_JPEG_ERR_TRUNCATED,
        IMG_JPEG_ERR_MARKER, IMG_JPEG_ERR_PROGRESSIVE, IMG_JPEG_ERR_UNSUPPORTED,
        IMG_JPEG_ERR_DIMENSIONS, IMG_JPEG_ERR_NO_FRAME, IMG_JPEG_ERR_NO_SCAN
      };
      int dup = 0, unknown = 0;
      for (size_t i = 0; i < sizeof(all)/sizeof(all[0]); ++i) {
        const char* n = img_jpeg_error_name(all[i]);
        if (strcmp(n, "?") == 0) ++unknown;
        for (size_t j = i + 1; j < sizeof(all)/sizeof(all[0]); ++j)
          if (strcmp(n, img_jpeg_error_name(all[j])) == 0) ++dup;
      }
      check(unknown == 0, "**十种错误码都有名字**（没有 ?）");
      check(dup == 0, "**十种错误码互不重复**（日志才能区分）");
    }
  }

  /* ---- 5. 确定性 ---- */
  printf("\n[5] 确定性\n");
  {
    img_jpeg_info_t x, y;
    const img_jpeg_error_t e1 = img_jpeg_parse(b.data(), b.size(), &x);
    const img_jpeg_error_t e2 = img_jpeg_parse(b.data(), b.size(), &y);
    check(e1 == e2, "同样输入 -> 同样结论");
    check(memcmp(&x, &y, sizeof(x)) == 0, "**结果逐字节相同**");
  }

  /* ---- 6. 🔴 像素解码：**已可用**，用不依赖参考实现的**客观不变量**验证 ----
   *
   * v0.8.55–59 这里一直是"如实拒绝"。v0.8.60 修好之后，本节改为**真解码 + 不变量**。
   *
   * 两条不变量都**不依赖任何参考解码器**，所以不是自我印证：
   *
   *   ① **纯色图**：素材是用 `System.Drawing` 填的纯色 (200,40,60)。
   *      ⇒ 每个解码像素都要**接近那个颜色**。JPEG 有损，但"接近"与"另一个色"分得很开。
   *
   *   ② **灰度图**：源图 R=G=B。⇒ 解码后必须**中性**（R≈G≈B）。
   *      这一条对**色度上采样错位**极其敏感：4:2:0 一旦错位，灰度图会渗出彩色，
   *      而彩色在有损灰度图里是**绝对不该出现**的。
   *
   * ③ **尺寸不是 16 的倍数**（32x24 等）：这是 v0.8.60 修掉的**真错** ——
   *    编码器把图像补齐到整数个 MCU，按可见尺寸算块数会**少算**，
   *    于是位流提前错位。所以这组尺寸必须单独钉住。 */
  printf("\n[6] 像素解码（客观不变量）\n");
  {
    struct Rgb { int r, g, b; };
    auto unpack = [](uint16_t px) -> Rgb {
      Rgb c;
      c.r = ((px >> 11) & 31) * 255 / 31;
      c.g = ((px >> 5) & 63) * 255 / 63;
      c.b = (px & 31) * 255 / 31;
      return c;
    };

    /* ① 纯色图：必须接近 (200,40,60) */
    {
      struct Case { const char* path; int w, h; } cases[] = {
        { "02_firmware/S3/tests/assets/tiny_8x8.jpg",       8,  8 },
        { "02_firmware/S3/tests/assets/solid_32x24_q90.jpg", 32, 24 },
        { "02_firmware/S3/tests/assets/tiny_24x24.jpg",     24, 24 },
        { "02_firmware/S3/tests/assets/tiny_32x32.jpg",     32, 32 },
      };
      int all_ok = 1;
      for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
        const std::vector<uint8_t> d = load(cases[i].path);
        if (d.size() < 100) { all_ok = 0; printf("      [diag] %s 缺失\n", cases[i].path); continue; }
        img_jpeg_info_t inf;
        const size_t need = img_jpeg_scratch_needed(d.data(), d.size());
        std::vector<uint8_t> scratch(need ? need : 1, 0);
        std::vector<uint16_t> px((size_t)cases[i].w * cases[i].h);
        const img_jpeg_error_t e = img_jpeg_decode_scaled(
            d.data(), d.size(), cases[i].w, cases[i].h, scratch.data(), scratch.size(),
            px.data(), px.size(), &inf);
        if (e != IMG_JPEG_OK) {
          all_ok = 0;
          printf("      [diag] %s -> %s\n", cases[i].path, img_jpeg_error_name(e));
          continue;
        }
        long maxd = 0; double sum = 0;
        for (size_t k = 0; k < px.size(); ++k) {
          const Rgb c = unpack(px[k]);
          const long dd = labs(c.r - 200) + labs(c.g - 40) + labs(c.b - 60);
          if (dd > maxd) maxd = dd;
          sum += (double)dd;
        }
        const double avg = sum / (double)px.size();
        printf("      [info] %-46s avg=%5.1f max=%ld\n", cases[i].path, avg, maxd);
        /* 容差 30/像素（RGB 三分量和）：纯色图上正常解码远小于此，
         * 而"解错"通常是数百。 */
        if (avg > 30.0 || maxd > 60) { all_ok = 0; }
      }
      check(all_ok, "**四张纯色图都解到 (200,40,60) 附近**（含非 16 倍数的 32x24 / 24x24）");
    }

    /* ② 灰度图：必须中性 */
    {
      struct Case { const char* path; int w, h; } cases[] = {
        { "02_firmware/S3/tests/assets/grad64_q85.jpg",    64, 64 },
        { "02_firmware/S3/tests/assets/gray_64x64_q50.jpg", 64, 64 },
      };
      int all_neutral = 1;
      for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
        const std::vector<uint8_t> d = load(cases[i].path);
        img_jpeg_info_t inf;
        const size_t need = img_jpeg_scratch_needed(d.data(), d.size());
        std::vector<uint8_t> scratch(need ? need : 1, 0);
        std::vector<uint16_t> px((size_t)cases[i].w * cases[i].h);
        const img_jpeg_error_t e = img_jpeg_decode_scaled(
            d.data(), d.size(), cases[i].w, cases[i].h, scratch.data(), scratch.size(),
            px.data(), px.size(), &inf);
        if (e != IMG_JPEG_OK) { all_neutral = 0; continue; }
        long maxc = 0; double sumc = 0;
        for (size_t k = 0; k < px.size(); ++k) {
          const Rgb c = unpack(px[k]);
          const int mx = c.r > c.g ? (c.r > c.b ? c.r : c.b) : (c.g > c.b ? c.g : c.b);
          const int mn = c.r < c.g ? (c.r < c.b ? c.r : c.b) : (c.g < c.b ? c.g : c.b);
          if (mx - mn > maxc) maxc = mx - mn;
          sumc += (double)(mx - mn);
        }
        printf("      [info] %-46s mean chroma=%4.1f max=%ld\n",
               cases[i].path, sumc / (double)px.size(), maxc);
        /* 🔴 最有价值的一条：源图 R=G=B，任何明显颜色都只可能来自
         *    色度上采样错位或 YCbCr 解错。 */
        if (maxc > 24) all_neutral = 0;
      }
      check(all_neutral, "**灰度图解码后仍然中性**（色度没有渗出颜色 ⇒ 上采样没错位）");
    }

    /* ③ 灰度渐变必须单调（源图沿对角线变亮） */
    {
      const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/grad64_q85.jpg");
      img_jpeg_info_t inf;
      const size_t need = img_jpeg_scratch_needed(d.data(), d.size());
      std::vector<uint8_t> scratch(need ? need : 1, 0);
      std::vector<uint16_t> px(64 * 64);
      const img_jpeg_error_t e = img_jpeg_decode_scaled(
          d.data(), d.size(), 64, 64, scratch.data(), scratch.size(),
          px.data(), px.size(), &inf);
      check(e == IMG_JPEG_OK, "渐变图解码成功");
      int nonmono = 0, prev = -1;
      for (int i = 0; i < 64; ++i) {
        const Rgb c = unpack(px[(size_t)i * 64 + i]);
        const int Y = (c.r + c.g + c.b) / 3;
        if (prev >= 0 && Y < prev - 12) ++nonmono;
        prev = Y;
      }
      const Rgb a = unpack(px[0]), z = unpack(px[63 * 64 + 63]);
      printf("      [info] 角落 (0,0)=(%d,%d,%d)  (63,63)=(%d,%d,%d)\n",
             a.r, a.g, a.b, z.r, z.g, z.b);
      check(nonmono == 0, "**沿对角线亮度不减**（渐变方向正确，不是反的/乱的）");
      check(a.r < 40 && a.g < 40 && a.b < 40, "**左上角接近黑**");
      check(z.r > 200 && z.g > 200 && z.b > 200, "**右下角接近白**");
    }

    /* ④ 缩放：解到一半尺寸仍是同一个颜色 */
    {
      const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/solid_32x24_q90.jpg");
      img_jpeg_info_t inf;
      const size_t need = img_jpeg_scratch_needed(d.data(), d.size());
      std::vector<uint8_t> scratch(need ? need : 1, 0);
      std::vector<uint16_t> px(16 * 12);
      const img_jpeg_error_t e = img_jpeg_decode_scaled(
          d.data(), d.size(), 16, 12, scratch.data(), scratch.size(),
          px.data(), px.size(), &inf);
      check(e == IMG_JPEG_OK, "缩放到一半尺寸可解码");
      const Rgb m = unpack(px[px.size() / 2 + 4]);
      printf("      [info] 缩略中心 = (%d,%d,%d)\n", m.r, m.g, m.b);
      check(labs(m.r - 200) + labs(m.g - 40) + labs(m.b - 60) < 60,
            "**缩略后仍是同一个颜色**（取样没有取错位置）");
    }

    /* ⑤ 缓冲区不足必须**明确失败**，不能越界写 */
    {
      const std::vector<uint8_t> d = load("02_firmware/S3/tests/assets/solid_32x24_q90.jpg");
      img_jpeg_info_t inf;
      uint8_t tiny_scratch[16];
      std::vector<uint16_t> px(32 * 24);
      check(img_jpeg_decode_scaled(d.data(), d.size(), 32, 24,
                                   tiny_scratch, sizeof(tiny_scratch),
                                   px.data(), px.size(), &inf)
            == IMG_JPEG_ERR_OUT_TOO_SMALL,
            "**scratch 不足 -> OUT_TOO_SMALL**（不越界写）");
      std::vector<uint8_t> scratch(img_jpeg_scratch_needed(d.data(), d.size()), 0);
      uint16_t small[4];
      check(img_jpeg_decode_scaled(d.data(), d.size(), 32, 24,
                                   scratch.data(), scratch.size(),
                                   small, 4, &inf)
            == IMG_JPEG_ERR_OUT_TOO_SMALL, "输出缓冲不足 -> OUT_TOO_SMALL");
      check(img_jpeg_decode_scaled(nullptr, 0, 32, 24, scratch.data(),
                                   scratch.size(), px.data(), px.size(), &inf)
            == IMG_JPEG_ERR_NULL, "data=nullptr -> NULL");
      check(img_jpeg_decode_scaled(d.data(), d.size(), 32, 24, nullptr, 0,
                                   px.data(), px.size(), &inf)
            == IMG_JPEG_ERR_NULL, "scratch=nullptr -> NULL");
    }
  }
  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
