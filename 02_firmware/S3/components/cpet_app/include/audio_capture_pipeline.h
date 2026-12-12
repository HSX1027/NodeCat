
/* ══════════════════════════════════════════════════════════════════════════
 * v0.8.79：把"累积 → 降混 → 电平"接成**一步**
 *
 * 缺口不只是"I2S 没人读"：`audio_level` / `audio_pcm` / `es7210` 三块
 * **全都没有生产调用点**（只有测试在调）。所以就算补上 I2S 读取，
 * 这三块仍然是**孤岛** —— 而"孤岛模块"在本项目里已经出现过
 * （`media_store.cpp` 至今零宿主用例），代价是"看起来实现了、其实没接上"。
 *
 * 这一个函数的作用就是**把三者接起来**，并且它本身是**纯逻辑**：
 * 入参是原始字节，出参是电平与话音判定。于是：
 *   · 宿主可以端到端断言（见 T53 §9）；
 *   · 设备侧只剩"把 I2S 读到的字节喂进来"这一件事。
 *
 * ⚠️ **它刻意不做的事**：不碰 I2S、不碰 I2C、不做任何 `esp_*` 调用。
 *    这样"接起来了"这件事能在宿主上被证明，而不是只能靠真机。
 * ══════════════════════════════════════════════════════════════════════════ */
#ifndef AUDIO_CAPTURE_PIPELINE_H
#define AUDIO_CAPTURE_PIPELINE_H

#include <stdint.h>
#include <stddef.h>

#include "audio_capture.h"
#include "audio_pcm.h"
#include "audio_level.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 一步流水线所需的全部状态。**调用方持有**（设备侧就是一个静态）。 */
typedef struct {
  audio_capture_t       cap;      /**< 字节 -> 整帧交错 int32 */
  audio_pcm_config_t    pcm;      /**< int32 -> int16 单声道 */
  audio_level_config_t  level;    /**< 电平 / 基线 / VAD */
  audio_level_state_t   st;       /**< 电平内部状态 */
  audio_level_t         last;     /**< 最近一次的电平快照 */
  /* 观测量 */
  uint32_t frames_total;          /**< 累计处理的单声道样本数 */
  uint32_t calls;                 /**< `step` 调用次数 */
  uint32_t calls_with_output;     /**< 有产出的调用次数 */
  uint32_t downmix_partial_drops; /**< 因"不足一帧"被 downmix 丢掉的样本数 */
} audio_pipeline_t;

/**
 * @brief 初始化（`channels` 通常 2，`sample_rate` 通常 48000）。
 *
 * ⚠️ **单声道下游**：`downmix` 之后是 1 声道，所以电平配置里的
 *    `channels` 必须是 1、`channel` 必须是 0 —— 写成 2 会让电平
 *    按"交错双声道"去取样，**而它看起来仍然正常**（只是算错了）。
 *    本函数直接把它们设死，不给调用方写错的机会。
 */
void audio_pipeline_init(audio_pipeline_t* p, uint8_t channels, uint16_t sample_rate);

/** 清空内部状态与计数（配置保留）。 */
void audio_pipeline_reset(audio_pipeline_t* p);

/**
 * @brief 喂一次 I2S 读到的**字节**，推进一步流水线。
 *
 * @param bytes      原始字节（`i2s_channel_read` 的输出）
 * @param n_bytes    字节数
 * @param out        可选的输出快照（nullptr = 只要推进、不看结果）
 * @return 本次**新**处理掉的单声道样本数（0 = 这次没凑够一帧）
 */
uint32_t audio_pipeline_step(audio_pipeline_t* p,
                             const uint8_t* bytes, size_t n_bytes,
                             audio_level_t* out);

/** 是否有足够多的帧让基线可信（直接转 `audio_level_baseline_ready`）。 */
int audio_pipeline_baseline_ready(const audio_pipeline_t* p);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_CAPTURE_PIPELINE_H */
