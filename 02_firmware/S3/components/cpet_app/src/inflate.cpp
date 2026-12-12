/**
 * @file inflate.cpp
 * @brief DEFLATE / zlib 解压实现。取舍与两个易错点见 `inflate.h`。
 */
#include "inflate.h"
#include <string.h>

const char* inflate_status_name(inflate_status_t s) {
  switch (s) {
    case INFLATE_OK:              return "ok";
    case INFLATE_ERR_NULL:        return "null";
    case INFLATE_ERR_TRUNCATED:   return "truncated";
    case INFLATE_ERR_BAD_BLOCK:   return "bad_block";
    case INFLATE_ERR_BAD_CODE:    return "bad_code";
    case INFLATE_ERR_BAD_LENGTH:  return "bad_length";
    case INFLATE_ERR_OUT_TOO_SMALL: return "out_too_small";
    case INFLATE_ERR_CHECKSUM:    return "checksum";
  }
  return "?";
}

/* ══════════════════════════════════════════════════════════════════════════
 * 🔴 位读取：**LSB-first**（与 JPEG 相反）
 *
 * DEFLATE 把位从**最低位**开始填。读一个 n 位的值 = 取接下来的 n 位，
 * 第 1 位是**最低位**。
 *
 * ⚠️ 我在这里踩过一次：先按 JPEG 的 MSB-first 写，得到的是
 *    "能跑、不报错、输出全是乱码"。两种位序必须**明确写下来**，
 *    因为它们在其他格式里恰好相反。
 * ══════════════════════════════════════════════════════════════════════════ */
typedef struct {
  const uint8_t* p;
  const uint8_t* end;
  uint32_t bitbuf;   /* 低位保存尚未消费的位 */
  int bitcnt;        /* bitbuf 里有效位数 */
  int overrun;       /* 越界读过 */
} br_t;

static int br_fill(br_t* b) {
  while (b->bitcnt <= 24 && b->p < b->end) {
    b->bitbuf |= (uint32_t)(*b->p++) << b->bitcnt;
    b->bitcnt += 8;
  }
  return b->bitcnt;
}

/** 读 `n` 位（n <= 24），LSB-first。越界返回 -1。 */
static int br_bits(br_t* b, int n) {
  if (n == 0) return 0;
  if (br_fill(b) < n) { b->overrun = 1; return -1; }
  const int v = (int)(b->bitbuf & ((1u << n) - 1u));
  b->bitbuf >>= n;
  b->bitcnt -= n;
  return v;
}

/** 丢弃若干位（存储块的对齐用）。 */
static void br_drop(br_t* b, int n) {
  if (n <= 0) return;
  if (b->bitcnt >= n) { b->bitbuf >>= n; b->bitcnt -= n; }
  else { b->bitcnt = 0; b->bitbuf = 0; b->overrun = 1; }
}

/** 按**字节**对齐（存储块读 LEN/NLEN 之前必须做）。 */
static void br_align(br_t* b) {
  const int drop = b->bitcnt & 7;
  br_drop(b, drop);
}

/* ══════════════════════════════════════════════════════════════════════════
 * Huffman 表
 *
 * 🔴 **码字必须位反转后再比较**：RFC 1951 规定 Huffman 码以 MSB-first 书写，
 *    但打进 DEFLATE 位流时按 LSB-first ⇒ 读出来的位序是**反的**。
 *    我按规范顺序建码、再用 `rev()` 把读到的值反转回来比较。
 *    （另一种写法是把表建成反转的；两种都对，但必须**只做一次**，
 *      两处都反转等于没反转。）
 * ══════════════════════════════════════════════════════════════════════════ */
#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define MAXCODES (MAXLCODES + MAXDCODES)

typedef struct {
  uint16_t count[MAXBITS + 1];  /* 每个长度的码字数 */
  uint16_t symbol[MAXCODES];    /* 按 (长度, 码字顺序) 展开的符号 */
  int total;
} huff_t;

/** 反转低 `n` 位。 */
static uint32_t rev_bits(uint32_t v, int n) {
  uint32_t r = 0;
  for (int i = 0; i < n; ++i) { r = (r << 1) | (v & 1u); v >>= 1; }
  return r;
}

/** 由"每个长度的码字数"建表（规范 Huffman）。失败返回 0。 */
static int huff_build(huff_t* h, const uint8_t* lengths, int n) {
  memset(h, 0, sizeof(*h));
  for (int i = 0; i < n; ++i) {
    if (lengths[i] > MAXBITS) return 0;
    h->count[lengths[i]]++;
  }
  if (h->count[0] == n) return 0;          /* 一个码字都没有 */
  h->count[0] = 0;

  /* 检查是否超订（over-subscribed）；允许不完整（incomplete）。 */
  int left = 1;
  for (int len = 1; len <= MAXBITS; ++len) {
    left <<= 1;
    left -= h->count[len];
    if (left < 0) return 0;
  }

  uint16_t offs[MAXBITS + 2];
  offs[1] = 0;
  for (int len = 1; len <= MAXBITS; ++len) offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
  for (int i = 0; i < n; ++i)
    if (lengths[i]) h->symbol[offs[lengths[i]]++] = (uint16_t)i;
  h->total = n;
  return 1;
}

/** 解一个 Huffman 码。返回符号，或 -1。 */
static int huff_decode(br_t* b, const huff_t* h) {
  int code = 0, first = 0, index = 0;
  for (int len = 1; len <= MAXBITS; ++len) {
    const int bit = br_bits(b, 1);
    if (bit < 0) return -1;
    code |= bit;
    const int count = h->count[len];
    if (code - first < count) {
      const int idx = index + (code - first);
      return (idx < MAXCODES) ? (int)h->symbol[idx] : -1;
    }
    index += count;
    first = (first + count) << 1;
    code <<= 1;
  }
  return -1;
}

/* ── 固定 Huffman 表（RFC 1951 §3.2.6）── */
static void fixed_tables(huff_t* lit, huff_t* dist) {
  uint8_t l[288];
  int i = 0;
  for (; i < 144; ++i) l[i] = 8;
  for (; i < 256; ++i) l[i] = 9;
  for (; i < 280; ++i) l[i] = 7;
  for (; i < 288; ++i) l[i] = 8;
  huff_build(lit, l, 288);
  uint8_t d[30];
  for (i = 0; i < 30; ++i) d[i] = 5;
  huff_build(dist, d, 30);
}

/* ── 长度/距离基表（RFC 1951 §3.2.5）── */
static const uint16_t LEN_BASE[29] = {
  3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
};
static const uint8_t LEN_EXTRA[29] = {
  0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
};
static const uint16_t DIST_BASE[30] = {
  1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
  1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
};
static const uint8_t DIST_EXTRA[30] = {
  0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
};

/** 输出游标：把解压结果写进 `out`，并支持回引（distance）。 */
typedef struct {
  uint8_t* out;
  size_t cap;
  size_t len;
  int overflow;
} sink_t;

static void sink_byte(sink_t* s, uint8_t v) {
  if (s->len >= s->cap) { s->overflow = 1; return; }
  s->out[s->len++] = v;
}

static void sink_copy(sink_t* s, size_t dist, size_t count) {
  if (dist == 0 || dist > s->len) { s->overflow = 1; return; }
  for (size_t i = 0; i < count; ++i) {
    if (s->len >= s->cap) { s->overflow = 1; return; }
    /* ⚠️ 必须**逐字节**复制，且源位置随写入前移 ——
     *    DEFLATE 允许 dist < count（重叠复制），这是它压缩重复串的方式。
     *    用 memcpy 会读到尚未写入的区域 ⇒ 输出错误但长度正确。 */
    s->out[s->len] = s->out[s->len - dist];
    ++s->len;
  }
}

/* ══════════════════════════════════════════════════════════════════════════
 * 主循环
 * ══════════════════════════════════════════════════════════════════════════ */
static inflate_status_t inflate_blocks(br_t* b, sink_t* s) {
  huff_t lit, dist;
  int fixed_built = 0;

  for (;;) {
    const int bfinal = br_bits(b, 1);
    const int btype = br_bits(b, 2);
    if (bfinal < 0 || btype < 0) return INFLATE_ERR_TRUNCATED;

    if (btype == 0) {
      /* ── 存储块：按字节对齐，然后 LEN / NLEN / 原始字节 ── */
      br_align(b);
      const int len = br_bits(b, 16);
      const int nlen = br_bits(b, 16);
      if (len < 0 || nlen < 0) return INFLATE_ERR_TRUNCATED;
      if ((len ^ 0xFFFF) != nlen) return INFLATE_ERR_BAD_LENGTH;
      for (int i = 0; i < len; ++i) {
        const int v = br_bits(b, 8);
        if (v < 0) return INFLATE_ERR_TRUNCATED;
        sink_byte(s, (uint8_t)v);
      }
    } else if (btype == 1 || btype == 2) {
      if (btype == 1) {
        if (!fixed_built) { fixed_tables(&lit, &dist); fixed_built = 1; }
      } else {
        /* ── 动态块：先读"码长表的码长表"，再读两张表的码长 ── */
        const int hlit = br_bits(b, 5);
        const int hdist = br_bits(b, 5);
        const int hclen = br_bits(b, 4);
        if (hlit < 0 || hdist < 0 || hclen < 0) return INFLATE_ERR_TRUNCATED;
        const int nlit = hlit + 257;
        const int ndist = hdist + 1;
        const int nclen = hclen + 4;
        if (nlit > MAXLCODES || ndist > MAXDCODES) return INFLATE_ERR_BAD_LENGTH;

        /* 🔴 码长表的长度顺序是**打乱的**，不能按 0..18 读。
         *    我第一版按顺序读，结果所有码长错位 ⇒ 全是 BAD_CODE。 */
        static const uint8_t ORDER[19] = {
          16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
        };
        uint8_t clen[19];
        memset(clen, 0, sizeof(clen));
        for (int i = 0; i < nclen; ++i) {
          const int v = br_bits(b, 3);
          if (v < 0) return INFLATE_ERR_TRUNCATED;
          clen[ORDER[i]] = (uint8_t)v;
        }
        huff_t clh;
        if (!huff_build(&clh, clen, 19)) return INFLATE_ERR_BAD_CODE;

        uint8_t lengths[MAXCODES];
        memset(lengths, 0, sizeof(lengths));
        int i = 0;
        while (i < nlit + ndist) {
          const int sym = huff_decode(b, &clh);
          if (sym < 0) return INFLATE_ERR_BAD_CODE;
          if (sym < 16) {
            lengths[i++] = (uint8_t)sym;
          } else if (sym == 16) {
            if (i == 0) return INFLATE_ERR_BAD_CODE;   /* 前面没有可重复的 */
            const int rep = br_bits(b, 2);
            if (rep < 0) return INFLATE_ERR_TRUNCATED;
            const uint8_t prev = lengths[i - 1];
            for (int k = 0; k < 3 + rep && i < nlit + ndist; ++k) lengths[i++] = prev;
          } else if (sym == 17) {
            const int rep = br_bits(b, 3);
            if (rep < 0) return INFLATE_ERR_TRUNCATED;
            for (int k = 0; k < 3 + rep && i < nlit + ndist; ++k) lengths[i++] = 0;
          } else { /* 18 */
            const int rep = br_bits(b, 7);
            if (rep < 0) return INFLATE_ERR_TRUNCATED;
            for (int k = 0; k < 11 + rep && i < nlit + ndist; ++k) lengths[i++] = 0;
          }
        }
        if (i != nlit + ndist) return INFLATE_ERR_BAD_CODE;
        if (lengths[256] == 0) return INFLATE_ERR_BAD_CODE;   /* 必须有块结束符 */
        if (!huff_build(&lit, lengths, nlit)) return INFLATE_ERR_BAD_CODE;
        if (!huff_build(&dist, lengths + nlit, ndist)) {
          /* 距离表允许**全空**（当块里没有任何回引时）——
           * 此时给它一个"必然失败"的表，而不是报错。 */
          dist.total = 0;
          memset(dist.count, 0, sizeof(dist.count));
        }
      }

      /* ── 解这一个块的符号 ── */
      for (;;) {
        const int sym = huff_decode(b, &lit);
        if (sym < 0) return INFLATE_ERR_BAD_CODE;
        if (sym < 256) {
          sink_byte(s, (uint8_t)sym);
        } else if (sym == 256) {
          break;                                  /* 块结束 */
        } else {
          const int li = sym - 257;
          if (li < 0 || li >= 29) return INFLATE_ERR_BAD_LENGTH;
          const int lext = br_bits(b, LEN_EXTRA[li]);
          if (lext < 0) return INFLATE_ERR_TRUNCATED;
          const size_t length = (size_t)LEN_BASE[li] + (size_t)lext;

          if (dist.total == 0) return INFLATE_ERR_BAD_LENGTH;   /* 没有距离表却要回引 */
          const int dsym = huff_decode(b, &dist);
          if (dsym < 0) return INFLATE_ERR_BAD_CODE;
          if (dsym >= 30) return INFLATE_ERR_BAD_LENGTH;
          const int dext = br_bits(b, DIST_EXTRA[dsym]);
          if (dext < 0) return INFLATE_ERR_TRUNCATED;
          const size_t distance = (size_t)DIST_BASE[dsym] + (size_t)dext;

          sink_copy(s, distance, length);
        }
        if (s->overflow) return INFLATE_ERR_OUT_TOO_SMALL;
      }
    } else {
      return INFLATE_ERR_BAD_BLOCK;               /* BTYPE = 3 保留 */
    }

    if (s->overflow) return INFLATE_ERR_OUT_TOO_SMALL;
    if (bfinal) break;
  }
  return INFLATE_OK;
}

inflate_status_t inflate_raw(const uint8_t* in, size_t in_len,
                             uint8_t* out, size_t out_cap, size_t* out_len) {
  if (out_len) *out_len = 0;
  if (!in || !out) return INFLATE_ERR_NULL;

  br_t b;
  b.p = in; b.end = in + in_len; b.bitbuf = 0; b.bitcnt = 0; b.overrun = 0;

  sink_t s;
  s.out = out; s.cap = out_cap; s.len = 0; s.overflow = 0;

  const inflate_status_t st = inflate_blocks(&b, &s);
  if (st != INFLATE_OK) return st;
  if (out_len) *out_len = s.len;
  return INFLATE_OK;
}

uint32_t inflate_adler32(const uint8_t* data, size_t len) {
  uint32_t a = 1, bb = 0;
  for (size_t i = 0; i < len; ++i) {
    a = (a + data[i]) % 65521u;
    bb = (bb + a) % 65521u;
  }
  return (bb << 16) | a;
}

inflate_status_t inflate_zlib(const uint8_t* in, size_t in_len,
                              uint8_t* out, size_t out_cap, size_t* out_len) {
  if (out_len) *out_len = 0;
  if (!in || !out) return INFLATE_ERR_NULL;
  if (in_len < 6) return INFLATE_ERR_TRUNCATED;      /* 2 头 + 至少 1 块 + 4 尾 */

  /* ── zlib 头（RFC 1950 §2.2）── */
  const uint8_t cmf = in[0], flg = in[1];
  if ((cmf & 0x0F) != 8) return INFLATE_ERR_BAD_BLOCK;   /* CM 必须是 8 = deflate */
  if (((cmf >> 4) & 0x0F) > 7) return INFLATE_ERR_BAD_BLOCK;  /* CINFO > 7 不允许 */
  if ((((uint32_t)cmf << 8) | flg) % 31u != 0) return INFLATE_ERR_BAD_BLOCK;
  if (flg & 0x20) return INFLATE_ERR_BAD_BLOCK;          /* FDICT 不支持 */

  size_t got = 0;
  const inflate_status_t st =
      inflate_raw(in + 2, in_len - 6, out, out_cap, &got);
  if (st != INFLATE_OK) return st;

  /* ── Adler-32（大端）── */
  const uint8_t* t = in + in_len - 4;
  const uint32_t want = ((uint32_t)t[0] << 24) | ((uint32_t)t[1] << 16) |
                        ((uint32_t)t[2] << 8) | (uint32_t)t[3];
  const uint32_t have = inflate_adler32(out, got);
  if (want != have) return INFLATE_ERR_CHECKSUM;

  if (out_len) *out_len = got;
  return INFLATE_OK;
}
