/**
 * @file audio_capture_pipeline.cpp
 * @brief 把"累积 → 降混 → 电平"接成一步。理由见头文件。
 */
#include "audio_capture_pipeline.h"
#include <string.h>

/* 单次 `step` 最多处理多少帧。太大就会长时间占住调用方（采集任务），
 * 太小则每帧都多一次函数开销。256 帧 @48k = 5.3 ms，合适。 */
#define AUDIO_PIPELINE_MAX_FRAMES 256u

void audio_pipeline_init(audio_pipeline_t* p, uint8_t channels, uint16_t sample_rate) {
  if (!p) return;
  memset(p, 0, sizeof(*p));
  if (channels == 0) channels = 2;

  audio_capture_init(&p->cap, channels);
  p->pcm = audio_pcm_config_default();
  p->pcm.channels = channels;
  p->pcm.channel = 0;                 /* 取第一个通道（ES7210 的 MIC1） */
  p->level = audio_level_config_default();
  /* ⚠️ `sample_rate` 在 `audio_level_config_t` 里是 **`uint16_t`**（见头文件），
   *    所以直接赋；写成 `uint8_t` 会截断 48000 -> 128，而电平的
   *    时间常数全按采样率算 ⇒ **基线跟随速度会差几十倍**，
   *    表现为"VAD 一直说有话音"或"一直说没有"，都不报错。 */
  p->level.sample_rate = sample_rate ? sample_rate : 48000;
  /* 🔴 `downmix` 之后是**单声道**，所以电平必须按 1 声道取样。
   *    写成 2 会让它按交错双声道去取 —— 而结果**看起来仍然正常**。 */
  p->level.channel = 0;
  p->level.channels = 1;

  audio_level_init(&p->st);
  memset(&p->last, 0, sizeof(p->last));
}

void audio_pipeline_reset(audio_pipeline_t* p) {
  if (!p) return;
  const uint8_t ch = p->cap.channels;
  const uint16_t sr = p->level.sample_rate;
  /* ⚠️ 用 `init` 重建而不是逐字段清零：这样"配置保留、状态清空"
   *    这件事只有一处实现，将来加字段不会漏。 */
  audio_pipeline_init(p, ch, sr ? sr : 48000);
}

uint32_t audio_pipeline_step(audio_pipeline_t* p,
                             const uint8_t* bytes, size_t n_bytes,
                             audio_level_t* out) {
  if (!p) return 0;
  ++p->calls;

  /* ① 字节 -> 整帧交错 int32（本模块存在的理由：**不丢半个帧**） */
  static int32_t interleaved[AUDIO_PIPELINE_MAX_FRAMES * 8];
  uint32_t got_samples = 0;
  const uint32_t frames = audio_capture_feed(
      &p->cap, bytes, n_bytes, interleaved,
      (uint32_t)(sizeof(interleaved) / sizeof(interleaved[0])), &got_samples);
  if (frames == 0) return 0;

  /* ② 交错 int32 -> 单声道 int16 */
  static int16_t mono[AUDIO_PIPELINE_MAX_FRAMES * 8];
  const uint32_t mono_cap = (uint32_t)(sizeof(mono) / sizeof(mono[0]));
  const uint32_t mono_n = audio_pcm_downmix(mono, mono_cap, interleaved,
                                            got_samples, &p->pcm);
  if (mono_n == 0) return 0;
  /* `downmix` 明确会丢掉"不足一帧"的尾巴 —— 我们要**记账**，
   * 因为它的返回值可能小于 `got_samples / channels`，而那是静默丢数据。 */
  p->downmix_partial_drops += got_samples - mono_n * p->pcm.channels;

  /* ③ 电平 / 基线 / VAD */
  audio_level_t lv;
  memset(&lv, 0, sizeof(lv));
  audio_level_feed(&p->st, &p->level, mono, mono_n, &lv);
  p->last = lv;
  p->frames_total += mono_n;
  ++p->calls_with_output;
  if (out) *out = lv;
  return mono_n;
}

int audio_pipeline_baseline_ready(const audio_pipeline_t* p) {
  return p ? audio_level_baseline_ready(&p->st, &p->level) : 0;
}
