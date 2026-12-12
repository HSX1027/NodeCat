#ifndef AUDIO_LEVEL_H
#define AUDIO_LEVEL_H

/**
 * @file audio_level.h
 * @brief 从 PCM 帧里算出**电平 / 环境基线 / 有无话音**（纯逻辑，可在宿主机逐条断言）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要它（这是"我参与制造的缺口"）
 * ══════════════════════════════════════════════════════════════════════════
 * 现状：ES7210 四通道 ADC 驱动在，`es7210_config_48k_2ch()` 在，
 * 但**全工程 `i2s_` 出现 0 次** —— 没有任何采集通路。
 *
 * 而这一条缺口同时卡住三件事：
 *   · 语音转文字（T2 应用）
 *   · **音频触发**（主动性）
 *   · 唤醒词 / VAD
 *
 * 其中第二件是我的账：`proactive_engine` 定义了 `PRO_TRIG_AUDIO`，
 * 判据是 `audio_level - audio_baseline >= margin`，
 * 但**这两个值此前没有任何来源** —— T21 用例里是我自己填的常量。
 * 也就是说：那条"音频触发"在真机上**永远不会成立**。
 *
 * 本模块补上的正是这两个值的**算法**部分（I2S 搬运仍需真机，见下）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 设计要点
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 **基线必须不对称地跟随**，这一条是全部关键：
 *
 *   · 往**安静**方向要**慢**（`rise_shift` 大）—— 否则一句话说完，
 *     基线立刻掉下来，下一句的余音又变成"新的话音"⇒ 反复误触发；
 *   · 往**响**方向要**快**（`fall_shift` 小）—— 否则到了嘈杂环境，
 *     基线还停在家里安静时的水平，于是**噪声一直被判成话音**。
 *
 * 两者方向搞反是整个模块最容易犯、也最难察觉的错
 * （表现为"安静时乱触发"或"嘈杂时一直触发"），所以用例专门钉住它。
 *
 * ⚠️ 电平用**平方域 EMA** 再开方（`isqrt`），不是对幅度做 EMA ——
 *    幅度域平均对尖峰不敏感，且整数开方比浮点更适合这里的量纲。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 采样格式：单声道 int16。多通道时分帧里只取目标通道（见 `channel`）。 */
typedef struct {
  uint16_t sample_rate;      /**< 采样率，如 16000 / 48000 */
  uint8_t  channel;          /**< 多通道交错帧里取第几个通道（0 起） */
  uint8_t  channels;         /**< 每帧通道数（1 = 单通道） */
  uint8_t  rise_shift;       /**< 基线往安静方向跟随的指数（**大 = 慢**） */
  uint8_t  fall_shift;       /**< 基线往响方向跟随的指数（**小 = 快**） */
  uint8_t  level_shift;      /**< 瞬时电平的 EMA 指数（大 = 更平滑） */
  int32_t  vad_margin;       /**< 高出基线多少算"有话音" */
  uint32_t warmup_frames;    /**< 多少帧之后基线才算可信 */
} audio_level_config_t;

typedef struct {
  uint32_t rms;         /**< 平滑后的电平（幅度域，≈RMS） */
  uint32_t baseline;    /**< 环境噪声基线（同一量纲） */
  uint32_t peak;        /**< 本帧峰值（幅度） */
  uint32_t frames;      /**< 累计处理的帧数 */
  int32_t  voice;       /**< 1 = 本帧判为有话音 */
} audio_level_t;

typedef struct {
  uint32_t rms_sq;      /**< 平滑后的均方（内部量，勿手工改） */
  uint32_t baseline;    /**< 基线（幅度域） */
  uint32_t peak;        /**< 峰值保持（衰减式） */
  uint32_t frames;
} audio_level_state_t;

/** 默认参数：16kHz 单声道、VAD 余量 800、4 帧暖机。 */
audio_level_config_t audio_level_config_default(void);

void audio_level_init(audio_level_state_t* st);

/** 整数平方根（牛顿法）。导出是为了能单独断言。 */
uint32_t audio_level_isqrt(uint32_t v);

/**
 * @brief 处理一帧交错 PCM。
 *
 * @param st    状态
 * @param cfg   参数
 * @param pcm   样本缓冲（交错，int16 小端在内存里按 int16 读）
 * @param n     样本**总数**（含所有通道），不是帧数
 * @param out   结论
 * @return 1 = 成功；0 = 参数非法（st/cfg/pcm 为空，或 n 不足以构成一个完整帧）
 *
 * ⚠️ **长度不足一个完整帧时返回 0 且不改状态** —— 宁可丢半帧，
 *    也不要让通道错位（错位会让电平算的是另一个通道，且**看起来仍然正常**）。
 */
int audio_level_feed(audio_level_state_t* st, const audio_level_config_t* cfg,
                     const int16_t* pcm, uint32_t n, audio_level_t* out);

/** 基线是否已经可信（暖机完成）。主动性的音频触发**只应在可信之后**采信。 */
int audio_level_baseline_ready(const audio_level_state_t* st,
                               const audio_level_config_t* cfg);

/** 清零（重新开始暖机）。 */
void audio_level_reset(audio_level_state_t* st);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_LEVEL_H */
