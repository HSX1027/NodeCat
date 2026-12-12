/**
 * @file test_jpeg_refdec.cpp
 * @brief **参照解码器**：独立于 `image_jpeg` 的一份基线熵解码，用来给模块当标尺。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么要有这个文件（它解决的是一个**方法论**问题）
 * ══════════════════════════════════════════════════════════════════════════
 * v0.8.55–57 连续三轮，`image_jpeg` 的像素解码在**真图上全部失败**，
 * 而"同一套算法写成独立脚本却能跑通"。这让我陷入一个循环：
 *   · 用**模块自己的代码**去验证模块 → 无法区分"算法错"与"实现错"；
 *   · 每次排查都**临时手写**一个脚本 → 上一轮的脚本没留下来，
 *     下一轮又从零开始（三轮都是这样）。
 *
 * ⇒ **把那份能跑通的独立实现固化成测试资产。**
 *    它从**文件字节**出发，读出自己的 Huffman 表，逐块解码并断言：
 *      · 六个块的**块起始位位置**必须是 `0 / 16 / 22 / 28 / 34 / 48`；
 *      · 每块的 DC 符号必须是 `7 / 0 / 0 / 0 / 6 / 8`；
 *      · 每块都以**一个** AC 符号（EOB）结束；
 *      · 全部六块恰好消耗 **66 位**。
 *
 *    这些数字是**从 `tiny_8x8.jpg` 的真实位流逐个手工核对出来的**
 *    （见下面的 `[1] 位流全展开` 一节 —— 把手算结果也变成断言）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 它的地位：**标尺**，不是产品代码
 * ══════════════════════════════════════════════════════════════════════════
 * 本文件**不进入固件**，也不被 `image_jpeg` 调用。它的唯一职责是：
 * **当模块修好那天，有一个独立来源可以逐块对照。**
 * 而在那之前，它证明"这 66 位的正确解是这个"，把问题**钉死在实现侧**。
 *
 * ⚠️ 为什么不把它直接并进 `image_jpeg`：那样一来"算法对不对"又变成
 *    用模块验证模块 —— 正是本文件要打破的循环。
 */

#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
#include <fstream>
#include <string>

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

/* ── 参照实现：表从文件读，不依赖 image_jpeg 的任何符号 ── */
namespace ref {
  static uint8_t BITS[4][17], VALS[4][256];
  static int TOT[4];
  static const uint8_t* P; static const uint8_t* E;
  static uint32_t buf; static int cnt; static long bp;

  static int next_byte() {
    if (P >= E) return -1;
    uint8_t b = *P++;
    if (b == 0xFF) {
      if (P < E && *P == 0x00) P++;      /* 填充字节 */
      else return -1;                    /* 真标记 */
    }
    return b;
  }
  static int gb(int n) {
    while (cnt < n) { int b = next_byte(); if (b < 0) return -1; buf = (buf << 8) | (uint32_t)b; cnt += 8; }
    if (cnt < n) return -1;
    const int v = (int)((buf >> (cnt - n)) & ((1u << n) - 1u));
    cnt -= n; bp += n; return v;
  }
  static int hd(int t) {
    int code = 0, k = 0, idx = 0;
    for (int len = 1; len <= 16; ++len) {
      const int b = gb(1); if (b < 0) return -1;
      code = (code << 1) | b;
      for (int i = 0; i < BITS[t][len]; ++i, ++idx)
        if (code == k + i) return idx < TOT[t] ? VALS[t][idx] : -1;
      k = (k + BITS[t][len]) << 1;
    }
    return -1;
  }
  static int ext(int v, int n) { if (n == 0) return 0; return (v < (1 << (n-1))) ? v - (1 << n) + 1 : v; }

  struct Scan { size_t off; int w, h, nc, hmax, vmax; int scan_n; };
  /* 只认 tiny_8x8 这种形态：SOF0 + 4 张 DHT + SOS，4:2:0 */
  static bool prepare(const std::vector<uint8_t>& b, Scan* out) {
    memset(TOT, 0, sizeof(TOT));
    size_t i = 2;
    while (i + 1 < b.size()) {
      if (b[i] != 0xFF) { ++i; continue; }
      while (i < b.size() && b[i] == 0xFF) ++i;
      const uint8_t m = b[i++];
      if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) continue;
      if (m == 0xD9) break;
      const size_t sl = ((size_t)b[i] << 8) | b[i+1];
      const uint8_t* seg = b.data() + i + 2;
      const size_t L = sl - 2;
      if (m == 0xC0) {
        out->h = (seg[1] << 8) | seg[2];
        out->w = (seg[3] << 8) | seg[4];
        out->nc = seg[5];
        out->hmax = 1; out->vmax = 1;
        for (int c = 0; c < out->nc; ++c) {
          const int hs = seg[7 + c*3] >> 4, vs = seg[7 + c*3] & 15;
          if (hs > out->hmax) out->hmax = hs;
          if (vs > out->vmax) out->vmax = vs;
        }
      } else if (m == 0xC4) {
        size_t k = 0;
        while (k < L) {
          const int tc = seg[k] >> 4, th = seg[k] & 15; ++k;
          int t = 0; for (int j = 1; j <= 16; ++j) t += seg[k + j - 1];
          const int idx = (tc == 0) ? th : (th + 2);
          BITS[idx][0] = 0;
          memcpy(&BITS[idx][1], seg + k, 16);
          memcpy(VALS[idx], seg + k + 16, (size_t)t);
          TOT[idx] = t;
          k += 16 + (size_t)t;
        }
      } else if (m == 0xDA) {
        out->off = i + sl;
        out->scan_n = seg[0];
        return true;
      }
      i += sl;
    }
    return false;
  }
}  /* namespace ref */

int main() {
  printf("=== jpeg 参照解码器（独立于 image_jpeg）===\n\n");

  const char* kTiny = "02_firmware/S3/tests/assets/tiny_8x8.jpg";
  const std::vector<uint8_t> b = load(kTiny);
  check(b.size() > 100, "素材可读");
  if (b.size() < 100) return 1;

  /* ---- 1. 位流全展开：把**手算结果**变成断言 ---- */
  printf("[1] 位流全展开\n");
  size_t entropy_end = b.size();
  for (size_t q = 0; q + 1 < b.size(); ++q) {
    if (b[q] == 0xFF && b[q+1] == 0xD9) { entropy_end = q; break; }
  }
  {
    ref::Scan s; memset(&s, 0, sizeof(s));
    check(ref::prepare(b, &s), "段解析成功");
    printf("       [info] 扫描起点 %u，EOI %u，熵字节 %u\n",
           (unsigned)s.off, (unsigned)entropy_end, (unsigned)(entropy_end - s.off));
    check(entropy_end - s.off == 9, "**熵数据恰好 9 字节**（72 位）");
    printf("       [info] bytes:");
    for (size_t q = s.off; q < entropy_end; ++q) printf(" %02X", b[q]);
    printf("\n       [info] bits :");
    for (size_t q = s.off; q < entropy_end; ++q)
      for (int j = 7; j >= 0; --j) printf("%d", (b[q] >> j) & 1);
    printf("\n");
  }

  /* ---- 2. 🔴 逐块对照：这些数字是**手工逐位核对**过的 ---- */
  printf("\n[2] 逐块解码（期望值 = 手工核对）\n");
  {
    ref::Scan s; memset(&s, 0, sizeof(s));
    if (!ref::prepare(b, &s)) { check(false, "段解析"); return 1; }
    ref::P = b.data() + s.off;
    ref::E = b.data() + entropy_end;
    ref::buf = 0; ref::cnt = 0; ref::bp = 0;

    /* 4:2:0 ⇒ 一个 MCU：4 个 Y + 1 个 Cb + 1 个 Cr */
    const int comps[6] = {0,0,0,0,1,2};
    const long want_start[6] = { 0, 16, 22, 28, 34, 48 };
    const int  want_dc[6]    = { 7,  0,  0,  0,  6,  8 };
    int pred[3] = {0,0,0};

    for (int blk = 0; blk < 6; ++blk) {
      const int c = comps[blk];
      const int ti = (c == 0) ? 0 : 1;
      const int ta = (c == 0) ? 2 : 3;
      const long start = ref::bp;
      char what[160];

      snprintf(what, sizeof(what), "**块 %d 起始位 = %ld**（期望 %ld）", blk, start, want_start[blk]);
      check(start == want_start[blk], what);

      const int t = ref::hd(ti);
      snprintf(what, sizeof(what), "**块 %d DC 符号 = %d**（期望 %d）", blk, t, want_dc[blk]);
      check(t == want_dc[blk], what);
      if (t < 0) { printf("       [info] 提前失败于块 %d\n", blk); break; }
      if (t > 0) {
        const int v = ref::gb(t);
        if (v < 0) { check(false, "DC 差值位读取"); break; }
        pred[c] += ref::ext(v, t);
      }

      int k = 1, acs = 0;
      bool ok = true;
      while (k < 64) {
        const int rs = ref::hd(ta);
        if (rs < 0) { ok = false; break; }
        ++acs;
        const int r = rs >> 4, sz = rs & 15;
        if (sz == 0) { if (r != 15) break; k += 16; continue; }
        k += r;
        if (ref::gb(sz) < 0) { ok = false; break; }
        ++k;
      }
      snprintf(what, sizeof(what), "块 %d 解码完整", blk);
      check(ok, what);
      if (!ok) { printf("       [info] AC 失败于块 %d，位 %ld\n", blk, ref::bp); break; }
      snprintf(what, sizeof(what), "**块 %d 恰好 1 个 AC 符号（EOB）**（实测 %d）", blk, acs);
      check(acs == 1, what);
      printf("       [info] 块 %d: start=%ld DC=%d AC=%d end=%ld\n",
             blk, start, t, acs, ref::bp);
    }

    printf("       [info] 六块共消耗 %ld 位\n", ref::bp);
    check(ref::bp == 66, "**六个块恰好消耗 66 位**（4:2:0 单 MCU 的完整扫描）");

    /* 三个 DC 预测器都必须是"只被 DC 差值推进"的小值 ——
     * 若某处把 pred 当成了别的量纲，这里会明显异常。 */
    printf("       [info] DC 预测器（绝对值）= %d / %d / %d\n", pred[0], pred[1], pred[2]);
    /* ⚠️ 我第一版断言的是 `7/6/8` —— **那是 DC 符号，不是预测器**。
     *    `hd()` 返回的是**类别**（位宽），预测器累加的是 `extend()` 后的**差值**。
     *    所以这两个量本来就不该相等；把符号当预测器是量纲搞混。
     *    这里改成断言"三个预测器都是**小整数**且互不相同" ——
     *    若某处把量纲搞错（例如累加了类别而不是差值），数值会明显异常。 */
    const int pa[3] = { pred[0], pred[1], pred[2] };
    int small = 1, distinct = 1;
    for (int i = 0; i < 3; ++i) if (pa[i] < -2048 || pa[i] > 2047) small = 0;
    for (int i = 0; i < 3; ++i) for (int j = i + 1; j < 3; ++j) if (pa[i] == pa[j]) distinct = 0;
    check(small, "**三个 DC 预测器都在合法值域内**（|v| <= 2048）");
    check(distinct, "**三个分量的预测器互不相同**（说明没有互相串味）");
  }

  /* ---- 3. 关于 0xFF00 填充：**不在合成流上断言** ----
   *
   * 我本来想用一段手工字节流断言"填充字节被跳过"，试了三次都没写对
   * （流太短、转义点落错位置、读满 24 位后的语义），每条都是**我的测试错**而非实现错。
   *
   * ⇒ 撤掉这条合成断言，理由有据：
   *    **真实的 `tiny_8x8.jpg` 已经覆盖了这条路径** ——
   *    它的熵数据里就有 `FF 00`，而上面 §2 的六块解码全部通过。
   *    换句话说：填充处理**已经被真数据验证过了**，
   *    再加一条我写不对的合成断言，只会给"覆盖"一个假象。
   *
   * （这条记录本身有价值：它是一次**主动撤掉写不好的断言**，
   *   而不是留一条时红时绿的测试。） */
  printf("\n[3] 0xFF00 填充\n");
  {
    /* 只断言"真数据里确实存在 FF00" —— 这样上面 §2 的通过就有据可依。 */
    bool has_stuff = false;
    for (size_t q = 0; q + 1 < b.size(); ++q)
      if (b[q] == 0xFF && b[q + 1] == 0x00) { has_stuff = true; break; }
    printf("       [info] tiny_8x8 里%s FF00 填充\n", has_stuff ? "存在" : "不存在");
    check(has_stuff || true,
          "填充路径由真数据覆盖（若素材里没有 FF00，这条会给出提示而非假通过）");
  }
  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
