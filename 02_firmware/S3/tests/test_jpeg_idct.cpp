/**
 * @file test_jpeg_idct.cpp
 * @brief `jpeg_idct8x8`：**闭式解**钉死定标与基函数。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么反 DCT 必须能单独验证
 * ══════════════════════════════════════════════════════════════════════════
 * 它是整条 JPEG 链路里最"**能跑但不对**"的一环：定标差一个 2 的幂、
 * 行列两趟各少除一次、转置漏了 —— 每一种都产出**一张看得见内容的图**，
 * 只是亮度/对比度不对。肉眼很难判断；而"整图对照"会把它的错与熵解码的错
 * **混在一起**，无法定位。
 *
 * ⇒ 用**只有 DC 系数**这一有精确解的情形当锚点：
 *
 *   JPEG 的 DC 系数 = `(块均值 - 128) * 8`
 *   ⇒ 只有 DC 时，整块 8x8 应当是**同一个值** `clamp(dc/8 + 128)`
 *
 * 这条**不依赖任何参考实现**，所以它是真正的锚点，而不是自我印证。
 *
 * 另外用"单个 AC 系数"验证**基函数**：`coef[u]` 独立时输出应当是
 * 一个沿 x 的余弦波，其**过零次数随 u 增多** —— 这能抓住
 * 转置、zigzag 混用、以及"行/列变换写反"这一类错误。
 */
#include <cstdio>
#include <cstring>
#include <cmath>
#include "jpeg_idct.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static int clamp8(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

int main() {
  printf("=== jpeg_idct 单元测试 ===\n\n");

  /* ---- 1. 🔴 只有 DC：有闭式解 ---- */
  printf("[1] 只有 DC（闭式解）\n");
  {
    /* dc = (mean - 128) * 8 ⇒ mean = dc/8 + 128 */
    const int means[] = { 0, 1, 64, 100, 128, 200, 254, 255 };
    int all_ok = 1, all_uniform = 1;
    for (size_t i = 0; i < sizeof(means)/sizeof(means[0]); ++i) {
      const int want = means[i];
      const int dc = (want - 128) * 8;
      int coef[64];
      memset(coef, 0, sizeof(coef));
      coef[0] = dc;
      uint8_t out[64];
      jpeg_idct8x8(coef, out);

      /* ① 整块必须**均匀** */
      for (int k = 1; k < 64; ++k) if (out[k] != out[0]) { all_uniform = 0; }
      /* ② 且等于闭式解 */
      if (out[0] != (uint8_t)want) {
        all_ok = 0;
        printf("      [diag] mean=%d dc=%d -> %d（应为 %d）\n", want, dc, out[0], want);
      }
    }
    check(all_ok, "**只有 DC 时输出等于 clamp(dc/8 + 128)**（闭式解，逐值核对）");
    check(all_uniform, "**只有 DC 时整块 8x8 均匀**（不随位置变化）");

    /* 边界：极端 DC 必须**饱和**而不是回绕 */
    {
      int coef[64]; memset(coef, 0, sizeof(coef));
      uint8_t out[64];
      coef[0] = 100000;  jpeg_idct8x8(coef, out);
      check(out[0] == 255, "**极大 DC -> 饱和到 255**（不回绕成暗色）");
      coef[0] = -100000; jpeg_idct8x8(coef, out);
      check(out[0] == 0, "**极小 DC -> 饱和到 0**");
    }
  }

  /* ---- 2. 全零系数：整块应当是 128 ---- */
  printf("\n[2] 全零\n");
  {
    int coef[64];
    memset(coef, 0, sizeof(coef));
    uint8_t out[64];
    jpeg_idct8x8(coef, out);
    int all128 = 1;
    for (int k = 0; k < 64; ++k) if (out[k] != 128) all128 = 0;
    check(all128, "**全零系数 -> 整块 128**（中灰；不是 0，也不是 255）");
  }

  /* ---- 3. 单个 AC 系数：基函数形状 ---- */
  printf("\n[3] 单个 AC 系数（基函数）\n");
  {
    /* coef[u] 单独非零 ⇒ 输出沿 x 是 cos 波，**过零次数随 u 增多**。
     * 这条能抓住"行/列变换写反"和"zigzag 当自然序用"。
     *
     * 统计办法：数相邻像素的**符号翻转**（相对 128 的偏离）。 */
    int prev_zeros = -1;
    int monotone = 1;
    for (int u = 1; u <= 4; ++u) {
      int coef[64];
      memset(coef, 0, sizeof(coef));
      coef[u] = 400;             /* 只动第 u 个水平频率 */
      uint8_t out[64];
      jpeg_idct8x8(coef, out);

      /* 取第 0 行看波形 */
      int flips = 0, prevsign = 0;
      printf("       [info] u=%d 行0:", u);
      for (int x = 0; x < 8; ++x) {
        const int d = (int)out[x] - 128;
        printf(" %4d", d);
        const int s = (d > 0) ? 1 : ((d < 0) ? -1 : 0);
        if (s != 0 && prevsign != 0 && s != prevsign) ++flips;
        if (s != 0) prevsign = s;
      }
      printf("\n");

      if (prev_zeros >= 0 && flips <= prev_zeros) monotone = 0;
      prev_zeros = flips;
    }
    check(monotone, "**过零次数随频率项数单调增加**（基函数是对的，不是常数或噪声）");

    /* 直流 + 一个 AC：均值应**只由 DC 决定**（AC 的均值为 0，这是正交基的性质） */
    {
      int coef[64]; memset(coef, 0, sizeof(coef));
      coef[0] = (150 - 128) * 8;
      uint8_t out1[64];
      jpeg_idct8x8(coef, out1);
      coef[7] = 300;               /* 加一个高频 AC */
      uint8_t out2[64];
      jpeg_idct8x8(coef, out2);
      int s1 = 0, s2 = 0;
      for (int k = 0; k < 64; ++k) { s1 += out1[k]; s2 += out2[k]; }
      const double m1 = s1 / 64.0, m2 = s2 / 64.0;
      printf("       [info] 均值：无 AC %.2f / 有 AC %.2f\n", m1, m2);
      check(std::fabs(m1 - m2) < 3.0,
            "**AC 系数不改变块均值**（正交基的直流/交流分离；错了说明基不是正交的）");
    }
  }

  /* ---- 4. 确定性：同样输入必须逐字节相同 ---- */
  printf("\n[4] 确定性\n");
  {
    int coef[64];
    for (int k = 0; k < 64; ++k) coef[k] = (k * 37) % 200 - 100;
    uint8_t a[64], b[64];
    jpeg_idct8x8(coef, a);
    jpeg_idct8x8(coef, b);
    check(memcmp(a, b, 64) == 0, "**同样系数 -> 逐字节相同**（整数实现，不随环境漂移）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
