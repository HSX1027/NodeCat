/**
 * @file img_webp.cpp
 * @brief WebP 容器探测实现。三个变体的读法与陷阱见头文件。
 */
#include "img_webp.h"
#include <string.h>

/* RIFF 容器：`RIFF` + size(4) + `WEBP`(4) = 12 字节，之后是块。 */
static constexpr size_t kRiffHdr = 12;
/* 块头：fourcc(4) + size(4) */
static constexpr size_t kChunkHdr = 8;

const char* img_webp_status_name(img_webp_status_t s) {
  switch (s) {
    case IMG_WEBP_OK:             return "ok";
    case IMG_WEBP_ERR_NULL:       return "null argument";
    case IMG_WEBP_ERR_SHORT:      return "not even a RIFF header";
    case IMG_WEBP_ERR_NOT_RIFF:   return "not a RIFF container";
    case IMG_WEBP_ERR_NOT_WEBP:   return "RIFF but not WEBP (e.g. a WAV)";
    case IMG_WEBP_ERR_NO_CHUNK:   return "no VP8/VP8L/VP8X chunk";
    case IMG_WEBP_ERR_BAD_CHUNK:  return "chunk header or body is out of range";
    case IMG_WEBP_ERR_BAD_SIZE:   return "decoded size is zero or absurd";
  }
  return "?";
}

const char* img_webp_variant_name(img_webp_variant_t v) {
  switch (v) {
    case IMG_WEBP_VARIANT_NONE: return "none";
    case IMG_WEBP_VARIANT_VP8:  return "VP8 (lossy)";
    case IMG_WEBP_VARIANT_VP8L: return "VP8L (lossless)";
    case IMG_WEBP_VARIANT_VP8X: return "VP8X (extended)";
  }
  return "?";
}

int img_webp_decoder_available(void) { return 0; }

static uint32_t rd24(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
}

/* 尺寸合理性上限：WebP 规范最大 16384。 */
static constexpr int kMaxDim = 16384;

static img_webp_status_t accept_size(int w, int h, img_webp_info_t* out) {
  if (w <= 0 || h <= 0 || w > kMaxDim || h > kMaxDim) return IMG_WEBP_ERR_BAD_SIZE;
  out->width = w;
  out->height = h;
  return IMG_WEBP_OK;
}

img_webp_status_t img_webp_probe(const uint8_t* d, size_t n, img_webp_info_t* out) {
  if (!d || !out) return IMG_WEBP_ERR_NULL;
  memset(out, 0, sizeof(*out));
  if (n < kRiffHdr) return IMG_WEBP_ERR_SHORT;

  /* ⚠️ 必须**同时**核对 `RIFF` 与 `WEBP`。
   *    只查 `RIFF` 会把**每个 WAV 文件**都当成 WebP ——
   *    而 WAV 恰恰是本工程刚支持的东西（v0.8.90），
   *    两者在同一个素材库里会同时出现。 */
  if (memcmp(d, "RIFF", 4) != 0) return IMG_WEBP_ERR_NOT_RIFF;
  if (memcmp(d + 8, "WEBP", 4) != 0) return IMG_WEBP_ERR_NOT_WEBP;

  size_t pos = kRiffHdr;
  while (pos + kChunkHdr <= n) {
    const uint8_t* four = d + pos;
    const uint32_t csize = (uint32_t)d[pos + 4] | ((uint32_t)d[pos + 5] << 8) |
                           ((uint32_t)d[pos + 6] << 16) | ((uint32_t)d[pos + 7] << 24);
    const size_t body = pos + kChunkHdr;

    if (memcmp(four, "VP8 ", 4) == 0) {
      /* ── 有损：尺寸在**帧头**里 ────────────────────────────────────────
       * 🔴 载荷开头是 3 字节帧标签 + 3 字节起始码 `9D 01 2A`，
       *    尺寸从载荷偏移 **6** 开始（帧头偏移）。
       *    直接从载荷开头读会读到**帧标签**，得到荒谬尺寸而**不报错**。 */
      if (body + 10 > n) return IMG_WEBP_ERR_BAD_CHUNK;
      const uint8_t* fr = d + body;
      if (!(fr[3] == 0x9D && fr[4] == 0x01 && fr[5] == 0x2A)) {
        /* 不是关键帧起始码 ⇒ 结构不认得，不猜。 */
        return IMG_WEBP_ERR_BAD_CHUNK;
      }
      const uint16_t w = (uint16_t)(fr[6] | ((uint16_t)(fr[7] & 0x3F) << 8));
      const uint16_t h = (uint16_t)(fr[8] | ((uint16_t)(fr[9] & 0x3F) << 8));
      out->variant = IMG_WEBP_VARIANT_VP8;
      out->chunk_bytes = csize;
      /* ⚠️ 头里存的是**实际尺寸**（VP8 这一处**不是** 尺寸-1）。 */
      return accept_size(w, h, out);
    }

    if (memcmp(four, "VP8L", 4) == 0) {
      /* ── 无损：`(w-1)` 低 14 位、`(h-1)` 接着 14 位，小端 ──────────── */
      if (body + 5 > n) return IMG_WEBP_ERR_BAD_CHUNK;
      const uint8_t* pl = d + body;
      if (pl[0] != 0x2F) return IMG_WEBP_ERR_BAD_CHUNK;   /* VP8L 签名字节 */
      const uint32_t bits = (uint32_t)pl[1] | ((uint32_t)pl[2] << 8) |
                            ((uint32_t)pl[3] << 16) | ((uint32_t)pl[4] << 24);
      /* ⚠️ **必须 `+1`** —— 头里存的是 `尺寸 - 1`。忘了就恰好少 1 像素。 */
      const int w = (int)(bits & 0x3FFFu) + 1;
      const int h = (int)((bits >> 14) & 0x3FFFu) + 1;
      out->variant = IMG_WEBP_VARIANT_VP8L;
      out->chunk_bytes = csize;
      /* 位 28 = alpha_is_used（版本位在 29~31）。 */
      out->has_alpha_hint = (int)((bits >> 28) & 1u);
      return accept_size(w, h, out);
    }

    if (memcmp(four, "VP8X", 4) == 0) {
      /* ── 扩展：标志 1 字节 + 保留 3 字节 + 宽 3 字节 + 高 3 字节 ──────
       *    ⚠️ 这里也是**存的 `值 - 1`**。 */
      if (body + 10 > n) return IMG_WEBP_ERR_BAD_CHUNK;
      const uint8_t* pl = d + body;
      const uint8_t flags = pl[0];
      const int w = (int)rd24(pl + 4) + 1;
      const int h = (int)rd24(pl + 7) + 1;
      out->variant = IMG_WEBP_VARIANT_VP8X;
      out->chunk_bytes = csize;
      out->has_alpha_hint = (flags & 0x10) ? 1 : 0;   /* Alpha */
      out->is_animation  = (flags & 0x02) ? 1 : 0;    /* ANIM  */
      return accept_size(w, h, out);
    }

    /* 其它块（`ICCP`/`EXIF`/`XMP `/`ALPH`/`ANIM`…）跳过。
     * ⚠️ 与 WAV 一样：**奇数长度要跳 padding**（RIFF 通用规则）。 */
    size_t advance = (size_t)csize + (csize & 1u);
    if (body > n || advance > n - body) break;
    pos = body + advance;
  }

  return IMG_WEBP_ERR_NO_CHUNK;
}
