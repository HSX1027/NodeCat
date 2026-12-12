/**
 * @file vp8l_bits.cpp
 * @brief VP8L 位读取器（LSB-first）。陷阱见头文件。
 */
#include "vp8l_bits.h"

void vp8l_bits_init(vp8l_bits_t* b, const uint8_t* buf, size_t len) {
  if (!b) return;
  b->buf = buf;
  b->len = buf ? len : 0;
  b->bitpos = 0;
  b->overrun = 0;
  b->zero_pads = 0;
}

/* 读**一个位**。越界补 0 并记账。 */
static uint32_t get1(vp8l_bits_t* b) {
  const size_t byte = b->bitpos >> 3;
  const int bit = (int)(b->bitpos & 7u);
  /* Guard on the BIT position, not the byte index.
   *
   * `bit` always lands in 0..7, so a byte-index guard reads as if at most one
   * byte is ever consumed; stating it in bits makes the boundary obvious.
   * The two forms are in fact equivalent -- floor(p/8) >= L exactly when
   * p >= 8L -- and I verified that exhaustively rather than assuming it.
   *
   * I first wrote this comment claiming to have FIXED a bug here. There was
   * no bug: the original guard was equivalent, and the misbehaviour I saw
   * came from my own test setting the buffer length wrong. The comment is
   * corrected because a fabricated bug story is worse than no comment -- it
   * tells the next reader that a real defect was found and closed here. */
  if (b->bitpos >= b->len * 8u) {
    b->overrun = 1;
    ++b->zero_pads;
    ++b->bitpos;
    return 0;
  }
  ++b->bitpos;
  return (uint32_t)((b->buf[byte] >> bit) & 1u);
}

uint32_t vp8l_bits_get(vp8l_bits_t* b, int n) {
  if (!b || n <= 0) return 0;
  if (n > 24) n = 24;          /* 契约：n <= 24 */
  uint32_t v = 0;
  /* ⚠️ 逐位读，而不是"整块取字节再位移"。
   *
   * 逐位版**慢一点但显然对**，而"整块取"要处理跨字节掩码与
   * 尾部越界，正是这类代码里最容易写错的地方。
   * VP8L 的解码量（一发一张图）下这点开销可以接受 ——
   * **先用显然对的写法，等它真的成为瓶颈再优化。**
   * 而"先写快的、再查为什么图是噪声"是更贵的顺序。 */
  for (int i = 0; i < n; ++i) {
    v |= (get1(b) << i);
  }
  return v;
}

size_t vp8l_bits_bytes_used(const vp8l_bits_t* b) {
  if (!b) return 0;
  return (b->bitpos + 7u) >> 3;
}

size_t vp8l_bits_remaining(const vp8l_bits_t* b) {
  if (!b) return 0;
  const size_t total = b->len * 8u;
  return (b->bitpos < total) ? (total - b->bitpos) : 0;
}
