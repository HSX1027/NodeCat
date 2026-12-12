/**
 * @file ws2812_encode.c
 * @brief WS2812B 位编码实现（纯逻辑，可宿主机单元测试）。
 */
#include "ws2812_encode.h"
#include <string.h>

/* 一个 bit 一个 symbol：
 *   duration0/level0 = 高电平段（T1H 或 T0H）
 *   duration1/level1 = 低电平段（T1L 或 T0L）
 * RMT 会按 duration0 发 level0，再按 duration1 发 level1。 */
static void encode_bit(ws2812_symbol_t* s, int bit) {
  if (bit) {
    s->duration0 = WS2812_T1H_TICKS;
    s->level0 = 1;
    s->duration1 = WS2812_T1L_TICKS;
    s->level1 = 0;
  } else {
    s->duration0 = WS2812_T0H_TICKS;
    s->level0 = 1;
    s->duration1 = WS2812_T0L_TICKS;
    s->level1 = 0;
  }
}

size_t ws2812_encode(const uint8_t* grb, size_t grb_len,
                     ws2812_symbol_t* out, size_t out_cap) {
  if (!grb || !out) return 0;
  const size_t need = grb_len * 8u;
  /* 失败关闭：容量不足就一个 symbol 都不写。截断会让后续像素整体错位，
   * 现象是"颜色全乱"，比"不亮"更难定位。 */
  if (need == 0 || need > out_cap) return 0;

  size_t k = 0;
  for (size_t i = 0; i < grb_len; ++i) {
    const uint8_t byte = grb[i];
    /* MSB 优先 —— WS2812B 的规定顺序，写反了每个字节的颜色都会错位。 */
    for (int b = 7; b >= 0; --b) {
      encode_bit(&out[k++], (byte >> b) & 1);
    }
  }
  return k;
}

void ws2812_pack_grb(const uint8_t* rgb, size_t pixels, uint8_t* grb) {
  if (!rgb || !grb) return;
  for (size_t i = 0; i < pixels; ++i) {
    const uint8_t r = rgb[i * 4 + 0];
    const uint8_t g = rgb[i * 4 + 1];
    const uint8_t b = rgb[i * 4 + 2];
    /* ⚠️ WS2812B 的数据顺序是 **GRB**，不是 RGB。
     * 这是本项目最容易犯也最难发现的错误之一：写反了灯**照样亮**，
     * 只是颜色不对（红蓝互换），看起来像"LED 坏了"。 */
    grb[i * 3 + 0] = g;
    grb[i * 3 + 1] = r;
    grb[i * 3 + 2] = b;
  }
}

void ws2812_fill_reset(ws2812_symbol_t* out, size_t n) {
  if (!out) return;
  for (size_t i = 0; i < n; ++i) {
    out[i].duration0 = 0;
    out[i].level0 = 0;
    out[i].duration1 = 0;
    out[i].level1 = 0;
  }
}
