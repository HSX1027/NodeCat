/**
 * @file i2s_in_config.cpp
 * @brief I2S 采集配置契约的实现。理由见头文件。
 */
#include "i2s_in_config.h"
#include "audio_capture.h"     /* AUDIO_CAPTURE_BYTES_PER_SAMPLE / MAX_SAMPLES */

/* ES7210 的 LRCK 分频（见 es7210.c 的 LRCK_DIVH/L 与头文件注释）。
 * ⚠️ 这个数**不是随便取的**：它是硬件配置里写死的 0x0100 = 256。 */
#define I2S_IN_ES7210_LRCK_DIV 256u

/* 主循环节拍（`cpet_app_tick` 由 main 以 20ms 驱动）。
 * DMA 深度必须**覆盖得住**它，否则每次阻塞都会溢出。 */
#define I2S_IN_TICK_MS 20u

const char* i2s_in_cfg_status_name(i2s_in_cfg_status_t s) {
  switch (s) {
    case I2S_IN_CFG_OK:                    return "ok";
    case I2S_IN_CFG_BAD_SLOT_BITS:          return "slot_bits must be a non-zero multiple of 8";
    case I2S_IN_CFG_SLOT_BYTES_MISMATCH:    return "slot bytes must equal AUDIO_CAPTURE_BYTES_PER_SAMPLE";
    case I2S_IN_CFG_BAD_CHANNELS:           return "channels must be non-zero and match the consumer";
    case I2S_IN_CFG_MCLK_MISMATCH:          return "mclk_multiple must equal the ES7210 LRCK divider";
    case I2S_IN_CFG_BAD_SAMPLE_RATE:        return "sample_rate_hz must be non-zero";
    case I2S_IN_CFG_DMA_TOO_SHALLOW:        return "DMA depth must cover one main-loop tick";
    case I2S_IN_CFG_BAD_FRAME_NUM:          return "dma_frame_num must be non-zero and not absurd";
  }
  return "?";
}

i2s_in_cfg_t i2s_in_cfg_default(void) {
  i2s_in_cfg_t c;
  c.sample_rate_hz = I2S_IN_SAMPLE_RATE_HZ;
  c.slot_bits = I2S_IN_SLOT_BITS;
  c.channels = I2S_IN_CHANNELS;
  c.mclk_multiple = I2S_IN_MCLK_MULTIPLE;
  c.dma_desc_num = I2S_IN_DMA_DESC_NUM;
  c.dma_frame_num = I2S_IN_DMA_FRAME_NUM;
  return c;
}

uint32_t i2s_in_mclk_hz(const i2s_in_cfg_t* cfg) {
  if (!cfg || cfg->sample_rate_hz == 0 || cfg->mclk_multiple == 0) return 0;
  /* 溢出防线：48k × 1152 = 55.3M，远在 32 位内；但参数可被任意构造。 */
  if (cfg->sample_rate_hz > 1000000u) return 0;
  if (cfg->mclk_multiple > 4096u) return 0;
  return cfg->sample_rate_hz * cfg->mclk_multiple;
}

uint32_t i2s_in_bclk_hz(const i2s_in_cfg_t* cfg) {
  if (!cfg || cfg->sample_rate_hz == 0 || cfg->slot_bits == 0 || cfg->channels == 0) return 0;
  if (cfg->sample_rate_hz > 1000000u) return 0;
  if (cfg->slot_bits > 64u || cfg->channels > 16u) return 0;
  return cfg->sample_rate_hz * cfg->slot_bits * cfg->channels;
}

uint32_t i2s_in_desc_frames(const i2s_in_cfg_t* cfg) {
  if (!cfg || cfg->dma_frame_num == 0) return 0;
  return cfg->dma_frame_num;
}

uint32_t i2s_in_dma_span_ms(const i2s_in_cfg_t* cfg) {
  if (!cfg || cfg->sample_rate_hz == 0 || cfg->dma_desc_num == 0 || cfg->dma_frame_num == 0) return 0;
  const uint64_t frames = (uint64_t)cfg->dma_desc_num * (uint64_t)cfg->dma_frame_num;
  return (uint32_t)((frames * 1000u) / cfg->sample_rate_hz);
}

i2s_in_cfg_status_t i2s_in_cfg_check(const i2s_in_cfg_t* cfg, uint32_t consumer_channels) {
  if (!cfg) return I2S_IN_CFG_BAD_CHANNELS;

  if (cfg->sample_rate_hz == 0) return I2S_IN_CFG_BAD_SAMPLE_RATE;

  /* ① 槽位必须是整字节，且**等于消费侧认为的每样本字节数**。
   *    这一条正是"每次读回少一半"的守卫。 */
  if (cfg->slot_bits == 0 || (cfg->slot_bits % 8u) != 0) return I2S_IN_CFG_BAD_SLOT_BITS;
  if ((cfg->slot_bits / 8u) != AUDIO_CAPTURE_BYTES_PER_SAMPLE) {
    return I2S_IN_CFG_SLOT_BYTES_MISMATCH;
  }

  /* ② 通道数必须与消费侧一致：不一致就是**通道错位**（电平算另一个通道）。 */
  if (cfg->channels == 0) return I2S_IN_CFG_BAD_CHANNELS;
  if (consumer_channels != 0 && cfg->channels != consumer_channels) {
    return I2S_IN_CFG_BAD_CHANNELS;
  }

  /* ③ 🔴 MCLK 倍数必须等于 ES7210 的 LRCK 分频。
   *    不等时采样率会整体错一个比例，而**没有任何一处报错**。 */
  if (cfg->mclk_multiple != I2S_IN_ES7210_LRCK_DIV) return I2S_IN_CFG_MCLK_MISMATCH;

  /* ④ 每描述符帧数：0 无意义；过大则是"想用一次读吃掉整个缓冲"的写法。 */
  if (cfg->dma_frame_num == 0) return I2S_IN_CFG_BAD_FRAME_NUM;
  /* 一帧 8 字节 × 帧数 必须放得进消费侧的累积器的一半 —— 否则一次读
   * 就会把累积器顶满，溢出丢弃变成常态（而它只是"计数"，不报错）。 */
  {
    const uint32_t bytes_per_frame = (cfg->slot_bits / 8u) * cfg->channels;
    const uint64_t desc_bytes = (uint64_t)cfg->dma_frame_num * bytes_per_frame;
    if (desc_bytes > AUDIO_CAPTURE_MAX_SAMPLES * sizeof(int32_t)) {
      return I2S_IN_CFG_BAD_FRAME_NUM;
    }
  }

  /* ⑤ DMA 总深度必须覆盖一个主循环节拍，否则每次阻塞都溢出。 */
  if (cfg->dma_desc_num == 0) return I2S_IN_CFG_DMA_TOO_SHALLOW;
  if (i2s_in_dma_span_ms(cfg) < I2S_IN_TICK_MS) return I2S_IN_CFG_DMA_TOO_SHALLOW;

  return I2S_IN_CFG_OK;
}
