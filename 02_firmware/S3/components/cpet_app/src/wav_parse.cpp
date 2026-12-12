/**
 * @file wav_parse.cpp
 * @brief WAV（RIFF）头解析。易错点见头文件。
 */
#include "wav_parse.h"
#include <string.h>
#include <stdio.h>

/* RIFF 头 + 块头的固定尺寸 */
#define WAV_RIFF_HDR 12u    /* "RIFF" + size + "WAVE"           */
#define WAV_CHUNK_HDR 8u    /* fourcc + size                    */
#define WAV_FMT_MIN   16u   /* 线性 PCM 的 fmt 块最小长度        */

const char* wav_status_name(wav_status_t s) {
  switch (s) {
    case WAV_OK:                 return "ok";
    case WAV_ERR_NULL:           return "null argument";
    case WAV_ERR_NOT_RIFF:       return "not a RIFF file";
    case WAV_ERR_NOT_WAVE:       return "RIFF type is not WAVE";
    case WAV_ERR_TRUNCATED:      return "chunk extends past the buffer";
    case WAV_ERR_NO_FMT:         return "no fmt chunk";
    case WAV_ERR_NO_DATA:        return "no data chunk";
    case WAV_ERR_NOT_PCM:        return "wFormatTag is not 1 (not linear PCM)";
    case WAV_ERR_BAD_FMT_SIZE:   return "fmt chunk shorter than 16 bytes";
    case WAV_ERR_BAD_CHANNELS:   return "channel count is 0 or too large";
    case WAV_ERR_BAD_RATE:       return "sample rate is 0";
    case WAV_ERR_BAD_BITS:       return "bit depth is not 8/16/24/32";
  }
  return "?";
}

static uint16_t rd16(const uint8_t* p) {
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

wav_status_t wav_parse(const uint8_t* buf, size_t len, wav_info_t* out) {
  if (!buf || !out) return WAV_ERR_NULL;
  memset(out, 0, sizeof(*out));
  if (len < WAV_RIFF_HDR) return WAV_ERR_TRUNCATED;

  if (memcmp(buf, "RIFF", 4) != 0) return WAV_ERR_NOT_RIFF;
  if (memcmp(buf + 8, "WAVE", 4) != 0) return WAV_ERR_NOT_WAVE;

  int have_fmt = 0, have_data = 0;
  size_t pos = WAV_RIFF_HDR;

  /* 🔴 ①**顺序不保证**：`fmt ` 与 `data` 谁先出现都合法，而且
   *    `LIST`/`fact`/`cue ` 等块会夹在中间 ⇒ 必须**逐个块走**，
   *    不能只认"第一个块是 fmt"。 */
  while (pos + WAV_CHUNK_HDR <= len) {
    const uint8_t* hdr = buf + pos;
    const uint32_t size = rd32(hdr + 4);
    const size_t body = pos + WAV_CHUNK_HDR;

    if (memcmp(hdr, "fmt ", 4) == 0) {
      if (size < WAV_FMT_MIN) return WAV_ERR_BAD_FMT_SIZE;
      if (body + size > len) return WAV_ERR_TRUNCATED;
      out->format_tag = rd16(buf + body + 0);
      out->channels   = rd16(buf + body + 2);
      out->sample_rate = rd32(buf + body + 4);
      out->byte_rate  = rd32(buf + body + 8);
      out->block_align = rd16(buf + body + 12);
      out->bits       = rd16(buf + body + 14);
      have_fmt = 1;
    } else if (memcmp(hdr, "data", 4) == 0) {
      out->data_offset = body;
      /* 🔴 ③**长度可能是 0 或 0xFFFFFFFF**（流式写入）⇒ 退化成"到文件尾"。
       *    当成 0 字节会把一首完整的曲子变成"没有数据"。 */
      if (size == 0 || size == 0xFFFFFFFFu) {
        out->data_len_unknown = 1;
        out->data_bytes = (body <= len) ? (len - body) : 0;
      } else if (body + size > len) {
        out->truncated_data = 1;
        out->data_bytes = (body <= len) ? (len - body) : 0;
      } else {
        out->data_bytes = size;
      }
      have_data = 1;
    }

    /* 🔴 ②**奇数长度的块后面有一个 padding 字节**，且不计入 size。
     *    忘了跳过它 ⇒ 之后所有块头都错位 —— 而错位后读出来的"偏移"
     *    仍然指向**看起来合法的字节**，于是错误一路传到解码器。 */
    size_t advance = (size_t)size + (size & 1u);
    if (advance > len || body > len || advance > len - body) break;   /* 越界 ⇒ 停 */
    pos = body + advance;
  }

  if (!have_fmt)  return WAV_ERR_NO_FMT;
  if (!have_data) return WAV_ERR_NO_DATA;

  /* 🔴 ④**不是线性 PCM 就得拒**：按 PCM 放出来是**噪声**，而不报错。 */
  if (out->format_tag != 1) return WAV_ERR_NOT_PCM;
  if (out->channels == 0 || out->channels > 8) return WAV_ERR_BAD_CHANNELS;
  if (out->sample_rate == 0) return WAV_ERR_BAD_RATE;
  switch (out->bits) {
    case 8: case 16: case 24: case 32: break;
    default: return WAV_ERR_BAD_BITS;
  }
  return WAV_OK;
}

uint32_t wav_frame_bytes(const wav_info_t* info) {
  if (!info) return 0;
  if (info->channels == 0) return 0;
  if (info->bits == 0 || (info->bits % 8u) != 0) return 0;
  return (uint32_t)info->channels * (uint32_t)(info->bits / 8u);
}

int wav_block_align_agrees(const wav_info_t* info) {
  if (!info) return 0;
  const uint32_t f = wav_frame_bytes(info);
  if (f == 0) return 0;
  return ((uint32_t)info->block_align == f) ? 1 : 0;
}

uint32_t wav_duration_ms(const wav_info_t* info) {
  if (!info || info->data_len_unknown) return 0;
  const uint32_t f = wav_frame_bytes(info);
  if (f == 0 || info->sample_rate == 0) return 0;
  const uint64_t frames = (uint64_t)info->data_bytes / f;
  return (uint32_t)((frames * 1000u) / info->sample_rate);
}

/* ══════════════════════════════════════════════════════════════════════════
 * v0.8.90：A2DP 契约检查（理由见头文件）
 * ══════════════════════════════════════════════════════════════════════════ */
const char* wav_play_status_name(wav_play_status_t s) {
  switch (s) {
    case WAV_PLAY_OK:              return "ok";
    case WAV_PLAY_ERR_RATE:        return "sample rate is not 44100";
    case WAV_PLAY_ERR_BITS:        return "bit depth is not 16";
    case WAV_PLAY_ERR_CHANNELS:    return "channel count is not 1 or 2";
    case WAV_PLAY_ERR_LENGTH:      return "data length is unknown";
    case WAV_PLAY_ERR_NO_DATA:     return "no PCM data";
  }
  return "?";
}

wav_play_status_t wav_check_playable(const wav_info_t* info,
                                    char* out_reason, size_t reason_cap) {
  if (out_reason && reason_cap) out_reason[0] = 0;
  if (!info) {
    if (out_reason && reason_cap) snprintf(out_reason, reason_cap, "内部错误：头为空");
    return WAV_PLAY_ERR_NO_DATA;
  }

  /* ⚠️ 顺序有讲究：先报**最可能被误解**的那条（采样率），
   *    因为"慢放"听起来像"文件损坏"，而"44.1k"这句话能立刻解释它。 */
  if (info->sample_rate != WAV_PLAY_RATE) {
    if (out_reason && reason_cap) {
      snprintf(out_reason, reason_cap,
               "采样率 %u Hz，A2DP 下行固定 %u Hz（不做重采样）",
               (unsigned)info->sample_rate, (unsigned)WAV_PLAY_RATE);
    }
    return WAV_PLAY_ERR_RATE;
  }
  if (info->bits != WAV_PLAY_BITS) {
    if (out_reason && reason_cap) {
      snprintf(out_reason, reason_cap,
               "位深 %u bit，A2DP 下行固定 %u bit（不做位深转换）",
               (unsigned)info->bits, (unsigned)WAV_PLAY_BITS);
    }
    return WAV_PLAY_ERR_BITS;
  }
  if (info->channels != 1 && info->channels != 2) {
    if (out_reason && reason_cap) {
      snprintf(out_reason, reason_cap,
               "%u 声道，只支持 1（会被复制为立体声）或 2 声道",
               (unsigned)info->channels);
    }
    return WAV_PLAY_ERR_CHANNELS;
  }
  /* ⚠️ **先查"一个字节都没有"**，再查"长度未知"。
   *
   * 头里 `data` 长度写 `0` 时，解析器**无法区分**两种现实：
   *   · 流式写入（还有数据要追加）—— 长度真的未知；
   *   · 一个空文件 —— 长度确实就是 0。
   * 两者在头里**完全一样**。此时"没有任何 PCM 数据"是**更准确**的说法
   * （两种情况下现在都放不出东西），而"长度未知"会把人引向
   * "等它写满"这个错误方向。
   * ⇒ 判据的**顺序**本身就是一条诊断质量的决定，不只是代码风格。 */
  if (info->data_bytes == 0) {
    if (out_reason && reason_cap) snprintf(out_reason, reason_cap, "没有任何 PCM 数据");
    return WAV_PLAY_ERR_NO_DATA;
  }
  /* ⚠️ 长度未知也拒绝：播放器状态机依赖长度报进度，
   *    放到一半卡住比"一开始就说不支持"更糟。 */
  if (info->data_len_unknown) {
    if (out_reason && reason_cap) {
      snprintf(out_reason, reason_cap, "data 长度未知（流式写入的文件不支持）");
    }
    return WAV_PLAY_ERR_LENGTH;
  }
  return WAV_PLAY_OK;
}
