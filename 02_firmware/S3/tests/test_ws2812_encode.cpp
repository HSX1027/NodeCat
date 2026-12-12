/**
 * @file test_ws2812_encode.cpp
 * @brief WS2812B 位编码宿主机单元测试（**纯逻辑，无需硬件**）。
 *
 * 这组测试为什么值得存在：WS2812 的时序/字节序错误**不会报错**。
 *   · T0H/T1H 的 tick 数写错      -> 灯不亮或闪烁，无任何诊断输出
 *   · 字节序写成 RGB 而不是 GRB   -> 灯**照样亮**，只是红蓝互换
 *   · MSB/LSB 写反                -> 每字节的颜色错位，看起来"颜色全乱"
 *   · 帧长算错 / 截断             -> 后面的像素整体移位，颜色分给邻居
 *
 * 这四种现象都长得像"LED 硬件坏了"，而它们在真机上极难区分。把它们变成
 * 宿主机断言之后，**唯一不可验证的部分只剩 RMT 外设本身**（见 ws2812_rmt.h）。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include "ws2812_encode.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* WS2812B 手册的容差区间（纳秒）。编码取整后必须落在区间内。 */
struct Window { uint32_t lo, hi; };
static bool in_window(uint32_t ticks, const Window& w) {
  const uint32_t ns = ticks * 100u;      /* 10 MHz ⇒ 1 tick = 100 ns */
  return ns >= w.lo && ns <= w.hi;
}

int main() {
  printf("=== ws2812_encode 单元测试（WS2812B 位编码）===\n\n");

  /* ---- 1. 一个 bit 的 symbol 形状 ---- */
  printf("[1] 位编码形状（高电平在前、低电平在后）\n");
  {
    ws2812_symbol_t s[8];
    memset(s, 0xEE, sizeof(s));
    const uint8_t all_set = 0xFF;
    size_t n = ws2812_encode(&all_set, 1, s, 8);
    check(n == 8, "一个字节 -> 8 个 symbol");
    /* 0xFF ⇒ 8 个 '1' 位 */
    bool all_one = true;
    for (size_t i = 0; i < 8; ++i) {
      if (!(s[i].duration0 == WS2812_T1H_TICKS && s[i].level0 == 1 &&
            s[i].duration1 == WS2812_T1L_TICKS && s[i].level1 == 0)) all_one = false;
    }
    check(all_one, "0xFF 的每一位都是 T1H/T1L（高电平在前）");

    const uint8_t all_clear = 0x00;
    n = ws2812_encode(&all_clear, 1, s, 8);
    bool all_zero = true;
    for (size_t i = 0; i < 8; ++i) {
      if (!(s[i].duration0 == WS2812_T0H_TICKS && s[i].level0 == 1 &&
            s[i].duration1 == WS2812_T0L_TICKS && s[i].level1 == 0)) all_zero = false;
    }
    check(all_zero, "0x00 的每一位都是 T0H/T0L");
  }

  /* ---- 2. MSB 优先 ----
   * 写反了每个字节的颜色都会错位。用 0x80（只有最高位是 1）来区分：
   * MSB 优先 ⇒ 第 1 个 symbol 是 T1H，其余 7 个是 T0H。 */
  printf("\n[2] MSB 优先\n");
  {
    ws2812_symbol_t s[8];
    const uint8_t v = 0x80;
    size_t n = ws2812_encode(&v, 1, s, 8);
    check(n == 8, "编码成功");
    check(s[0].duration0 == WS2812_T1H_TICKS, "0x80 的第一个 symbol 是 T1H（MSB 优先）");
    bool rest_zero = true;
    for (size_t i = 1; i < 8; ++i) if (s[i].duration0 != WS2812_T0H_TICKS) rest_zero = false;
    check(rest_zero, "0x80 的其余 7 个 symbol 是 T0H");

    /* 反向验证 0x01：只有最低位是 1 ⇒ 最后一个 symbol 是 T1H */
    const uint8_t v2 = 0x01;
    ws2812_encode(&v2, 1, s, 8);
    check(s[7].duration0 == WS2812_T1H_TICKS && s[0].duration0 == WS2812_T0H_TICKS,
          "0x01 的最后一个 symbol 是 T1H（LSB 在末尾）");
  }

  /* ---- 3. 时序落在手册容差内 ---- */
  printf("\n[3] 时序落在 WS2812B 容差区间内（10 MHz ⇒ 1 tick = 100 ns）\n");
  {
    /* 手册容差：T0H 0.35µs ±150ns、T0L 0.80µs ±150ns、
     *          T1H 0.70µs ±150ns、T1L 0.60µs ±150ns */
    const Window t0h = {200, 500}, t0l = {650, 950};
    const Window t1h = {550, 850}, t1l = {450, 750};
    check(in_window(WS2812_T0H_TICKS, t0h), "T0H 在容差内");
    check(in_window(WS2812_T0L_TICKS, t0l), "T0L 在容差内");
    check(in_window(WS2812_T1H_TICKS, t1h), "T1H 在容差内");
    check(in_window(WS2812_T1L_TICKS, t1l), "T1L 在容差内");
    /* T1H 必须严格大于 T0H，否则 0/1 无法区分 —— 这是最致命的编码错误 */
    check(WS2812_T1H_TICKS > WS2812_T0H_TICKS, "T1H > T0H（否则 0/1 不可区分）");
    check(WS2812_RESET_SYMBOLS * 100u > 50000u, "复位间隔 > 50 µs（手册要求）");
    printf("       实测：T0H=%uns T0L=%uns T1H=%uns T1L=%uns 复位=%uns\n",
           WS2812_T0H_TICKS * 100u, WS2812_T0L_TICKS * 100u,
           WS2812_T1H_TICKS * 100u, WS2812_T1L_TICKS * 100u,
           WS2812_RESET_SYMBOLS * 100u);
  }

  /* ---- 4. GRB 字节序（最容易犯、最难发现的错）---- */
  printf("\n[4] GRB 字节序（不是 RGB）\n");
  {
    /* 纯红：r=255 g=0 b=0 -> GRB 应为 00 FF 00 */
    const uint8_t red[4] = {255, 0, 0, 0};
    uint8_t grb[3] = {0xAA, 0xAA, 0xAA};
    ws2812_pack_grb(red, 1, grb);
    check(grb[0] == 0x00 && grb[1] == 0xFF && grb[2] == 0x00,
          "纯红 -> GRB = 00 FF 00（G 在前）");

    const uint8_t green[4] = {0, 255, 0, 0};
    ws2812_pack_grb(green, 1, grb);
    check(grb[0] == 0xFF && grb[1] == 0x00 && grb[2] == 0x00, "纯绿 -> GRB = FF 00 00");

    const uint8_t blue[4] = {0, 0, 255, 0};
    ws2812_pack_grb(blue, 1, grb);
    check(grb[0] == 0x00 && grb[1] == 0x00 && grb[2] == 0xFF, "纯蓝 -> GRB = 00 00 FF");

    /* 非对称值：任何"通道顺序写反"都能被这条抓住 */
    const uint8_t mixed[8] = {1, 2, 3, 0, 4, 5, 6, 0};
    ws2812_pack_grb(mixed, 2, grb);
    check(grb[0] == 2 && grb[1] == 1 && grb[2] == 3, "像素0 (1,2,3) -> (2,1,3)");
  }

  /* ---- 5. 多像素连续编码（不允许中间插入复位）---- */
  printf("\n[5] 多像素连续编码\n");
  {
    /* 2 像素 = 6 字节 = 48 symbol，且**中间不得有复位**（有的话第二颗灯会丢帧） */
    uint8_t grb[6];
    for (int i = 0; i < 6; ++i) grb[i] = (uint8_t)(i + 1);
    ws2812_symbol_t s[64];
    size_t n = ws2812_encode(grb, 6, s, 64);
    check(n == 48, "2 像素 -> 48 个 symbol");
    bool no_gap = true;
    for (size_t i = 0; i < n; ++i) {
      if (s[i].duration0 == 0 && s[i].duration1 == 0) no_gap = false;
    }
    check(no_gap, "数据段内没有零时长 symbol（复位只应在帧尾）");
  }

  /* ---- 6. 失败关闭：容量不足必须整体拒绝，绝不截断 ----
   * 截断会让后面的像素整体错位（颜色分给邻居），比"不亮"更难查。 */
  printf("\n[6] 容量不足 -> 失败关闭（不截断）\n");
  {
    uint8_t grb[3] = {1, 2, 3};
    ws2812_symbol_t small[23];
    size_t n = ws2812_encode(grb, 3, small, 23);   /* 需要 24 */
    check(n == 0, "容量 23 < 需要 24 -> 返回 0，不写半帧");

    ws2812_symbol_t exact[24];
    n = ws2812_encode(grb, 3, exact, 24);
    check(n == 24, "容量正好 -> 成功");
  }

  /* ---- 7. 空指针 / 空长度 ---- */
  printf("\n[7] 边界输入\n");
  {
    ws2812_symbol_t s[8];
    check(ws2812_encode(nullptr, 1, s, 8) == 0, "空数据指针 -> 0");
    check(ws2812_encode((const uint8_t*)"\x01", 1, nullptr, 8) == 0, "空输出指针 -> 0");
    check(ws2812_encode((const uint8_t*)"\x01", 0, s, 8) == 0, "空长度 -> 0");
    /* pack/fill 对空指针不崩 */
    ws2812_pack_grb(nullptr, 1, (uint8_t*)"\x00\x00\x00");
    ws2812_fill_reset(nullptr, 4);
    check(true, "pack_grb / fill_reset 对空指针安全");
  }

  /* ---- 8. 复位段全低电平 ---- */
  printf("\n[8] 复位段\n");
  {
    ws2812_symbol_t r[WS2812_RESET_SYMBOLS];
    ws2812_fill_reset(r, WS2812_RESET_SYMBOLS);
    bool all_low = true;
    for (size_t i = 0; i < WS2812_RESET_SYMBOLS; ++i) {
      if (r[i].level0 != 0 || r[i].level1 != 0) all_low = false;
    }
    check(all_low, "复位段全为低电平");
    check(WS2812_SYMBOLS_FOR(4) == 4 * 3 * 8 + WS2812_RESET_SYMBOLS,
          "整帧 symbol 数 = 像素×24 + 复位");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
