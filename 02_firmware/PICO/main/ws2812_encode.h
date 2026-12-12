#ifndef WS2812_ENCODE_H
#define WS2812_ENCODE_H

/**
 * @file ws2812_encode.h
 * @brief WS2812B 位编码 —— **纯逻辑，零硬件依赖**（因此可宿主机单元测试）。
 *
 * 为什么把编码单独拆出来：
 *   WS2812 的时序错误（T0H/T1H 的 RMT tick 数算错、字节序搞反、RGB 顺序搞反）
 *   **不会报错**，只会让灯显示成错误的颜色或整个不亮。而这类错误在真机上极难
 *   定位 —— 你看到的是"颜色不对"，不是"断言失败"。
 *
 *   把"颜色 + 顺序 -> RMT 符号序列"这一步做成纯函数之后，它可以被逐位断言：
 *   每个 bit 的高电平 tick 数、GRB 字节序、MSB 优先、复位间隔。于是**唯一剩下
 *   不可验证的部分只有 RMT 外设本身**（那需要真机，已明确记录）。
 *
 * ⚠️ WS2812B 的数据顺序是 **GRB** 而不是 RGB。这是最常见的错误来源之一，
 *    所以下面专门有一条用例守着它。
 */

#include <stdint.h>
#include <stddef.h>

/* WS2812B 的位编码（以 RMT tick 为单位）。
 *
 * 选用 10 MHz 分辨率 ⇒ 1 tick = 100 ns，于是各段时长是整数 tick：
 *   | 段  | 规范值            | 取整 tick | 实际    |
 *   |-----|-------------------|-----------|---------|
 *   | T0H | 0.35 µs ±150 ns   |   4       | 0.40 µs |
 *   | T0L | 0.80 µs ±150 ns   |   8       | 0.80 µs |
 *   | T1H | 0.70 µs ±150 ns   |   7       | 0.70 µs |
 *   | T1L | 0.60 µs ±150 ns   |   6       | 0.60 µs |
 *   | RES | > 50 µs           |  60       | 6.0 µs ×10 段 = 60 µs |
 *
 * ⚠️ 上表的"规范值"是 WS2812B 手册的容差区间，不是某个具体数据手册的单点值。
 *    取整后的实际值都落在区间内（含 T0H 的 0.40 µs，在 0.35±0.15 的上沿）。
 */
#define WS2812_T0H_TICKS 4u
#define WS2812_T0L_TICKS 8u
#define WS2812_T1H_TICKS 7u
#define WS2812_T1L_TICKS 6u

/** 复位（latch）所需的 symbol 数。每个 symbol 100 ns ⇒ 60 个 = 6 µs，
 * 手册要求 > 50 µs，故真机侧会重复若干次（见 WS2812_RESET_SYMBOLS）。 */
#define WS2812_RESET_SYMBOLS 600u   /* 600 × 100 ns = 60 µs */

/**
 * 一个 RMT symbol。字段顺序与 ESP-IDF `rmt_symbol_word_t` 的
 * `duration0/level0/duration1/level1` 一致，但**不复用该类型** ——
 * 那样会让本文件依赖 ESP-IDF，也就不再能在宿主机上编译。
 * 真机侧用 static_assert 校验两者布局一致（见 ws2812_rmt.c）。
 */
typedef struct {
  uint16_t duration0;
  uint16_t level0;
  uint16_t duration1;
  uint16_t level1;
} ws2812_symbol_t;

/** WS2812B 每个像素的字节数（GRB）。 */
#define WS2812_BYTES_PER_PIXEL 3u

/**
 * 把 GRB 字节序列编码成 RMT symbol 序列。
 *
 * @param grb        每像素 3 字节，顺序 **G, R, B**
 * @param grb_len    字节数（= 像素数 × 3）
 * @param out        输出 symbol 数组
 * @param out_cap    out 的容量（symbol 数）
 * @return 写入的 symbol 数；容量不足返回 0（**失败关闭，绝不写半截**）
 *
 * 为什么容量不足必须返回 0 而不是截断：截断的帧会让**后面的像素整体错位**
 * （每个像素的颜色分给邻居），现象是"颜色全乱"，比"不亮"更难查。
 */
size_t ws2812_encode(const uint8_t* grb, size_t grb_len,
                     ws2812_symbol_t* out, size_t out_cap);

/** 编码一个 bit 需要 1 个 symbol。 */
#define WS2812_SYMBOLS_PER_BIT 1u
/** 一整帧（含复位）所需的 symbol 数。 */
#define WS2812_SYMBOLS_FOR(pixels) \
  ((size_t)(pixels) * WS2812_BYTES_PER_PIXEL * 8u * WS2812_SYMBOLS_PER_BIT + WS2812_RESET_SYMBOLS)

/**
 * 把（可空的）颜色数组打包成 GRB 字节流。
 *
 * @param rgb    每像素 4 字节：r,g,b,pad（便于直接对应 WS2812 常见的 0xRRGGBB 拆分）
 * @param pixels 像素数
 * @param grb    输出，需 pixels*3 字节
 */
void ws2812_pack_grb(const uint8_t* rgb, size_t pixels, uint8_t* grb);

/** 重置间隔的 symbol（全低电平）。 */
void ws2812_fill_reset(ws2812_symbol_t* out, size_t n);

#endif /* WS2812_ENCODE_H */
