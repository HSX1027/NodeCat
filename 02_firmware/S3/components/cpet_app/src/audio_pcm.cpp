/**
 * @file audio_pcm.cpp
 * @brief ES7210 int32 交错帧 → 单声道 int16。理由与回绕陷阱见头文件。
 */
#include "audio_pcm.h"

#define AUDIO_PCM_SHIFT_MAX 24      /* 右移超过 24 位就没有意义了（16 位量级以下） */

audio_pcm_config_t audio_pcm_config_default(void) {
  audio_pcm_config_t c;
  c.channels = 2;                   /* es7210_config_48k_2ch() 配的就是 2 通道 */
  c.channel  = AUDIO_CHANNEL_MIX;
  c.shift    = 8;                   /* 24 位有效数据左对齐于 32 位字里 ⇒ 右移 8 */
  c.align    = AUDIO_ALIGN_LEFT;
  return c;
}

int16_t audio_pcm_clamp16(int32_t v) {
  if (v > 32767) return 32767;
  if (v < -32768) return -32768;
  return (int16_t)v;
}

int16_t audio_pcm_convert_one(int32_t raw, const audio_pcm_config_t* cfg) {
  if (!cfg) return 0;
  int32_t v = raw;
  if (cfg->align == AUDIO_ALIGN_LEFT) {
    uint8_t s = cfg->shift;
    if (s > AUDIO_PCM_SHIFT_MAX) s = AUDIO_PCM_SHIFT_MAX;
    /* 🔴 算术右移之后**必须夹取**，不能直接截断成 int16。
     *    见头文件：直接截断会把最响的正样本变成 0（回绕），
     *    于是响度被反向编码，而所有判据看起来仍在工作。 */
    if (s > 0) v = raw >> s;
    else       v = raw;
  }
  /* 右对齐时不做移位：值本身已是 16 位量级，只需夹取。 */
  return audio_pcm_clamp16(v);
}

uint32_t audio_pcm_frame_count(uint32_t src_n, const audio_pcm_config_t* cfg) {
  if (!cfg || cfg->channels == 0) return 0;
  return src_n / (uint32_t)cfg->channels;
}

uint32_t audio_pcm_downmix(int16_t* dst, uint32_t dst_cap,
                           const int32_t* src, uint32_t src_n,
                           const audio_pcm_config_t* cfg) {
  if (!dst || !src || !cfg || cfg->channels == 0 || dst_cap == 0) return 0;

  const uint32_t frames = audio_pcm_frame_count(src_n, cfg);
  const uint32_t n = (frames < dst_cap) ? frames : dst_cap;

  for (uint32_t f = 0; f < n; ++f) {
    const int32_t* fr = src + (size_t)f * (size_t)cfg->channels;
    if (cfg->channel == AUDIO_CHANNEL_MIX) {
      /* 下混：先求和再除，**不要**逐样本先转 int16 再平均 ——
       * 那样每个通道各自夹取一次，两个都饱和时平均值会偏小。 */
      int64_t acc = 0;
      for (uint32_t c = 0; c < cfg->channels; ++c) acc += (int64_t)fr[c];
      /* 先按位对齐到 16 位量级，再整体除通道数。 */
      if (cfg->align == AUDIO_ALIGN_LEFT) {
        uint8_t s = cfg->shift;
        if (s > AUDIO_PCM_SHIFT_MAX) s = AUDIO_PCM_SHIFT_MAX;
        if (s > 0) acc >>= s;
      }
      acc /= (int64_t)cfg->channels;
      dst[f] = audio_pcm_clamp16((int32_t)acc);
    } else {
      const uint32_t c = (cfg->channel < cfg->channels) ? cfg->channel : 0;
      dst[f] = audio_pcm_convert_one(fr[c], cfg);
    }
  }
  return n;
}
