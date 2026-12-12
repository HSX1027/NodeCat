/**
 * @file i2s_in.c
 * @brief I2S 采集的设备侧实现。分层理由与 GPIO47/48 的疑点见 i2s_in.h。
 */
#include "i2s_in.h"
#include "i2s_in_config.h"
#include "audio_capture_pipeline.h"
#include "cpet_pins.h"
#include "esp_log.h"
#include "driver/i2s_std.h"
#include "esp_err.h"
#include <string.h>

static const char* TAG = "I2S_IN";

static i2s_chan_handle_t s_rx = NULL;
static uint8_t s_buf[I2S_IN_READ_BYTES_MAX];
static uint32_t s_bytes_total = 0;
static uint32_t s_errors = 0;
static uint32_t s_timeouts = 0;

/* 采集流水线由 `cpet_app_glue` 持有（主循环 tick 要读它的电平），
 * 所以这里只拿一个**指针**，由 `i2s_in_bind_pipeline()` 注入。 */
static audio_pipeline_t* s_pipe = NULL;
static i2s_in_raw_tap_fn s_raw_tap = NULL;
static void* s_raw_tap_ctx = NULL;

bool i2s_in_running(void) { return s_rx != NULL; }
uint32_t i2s_in_bytes_total(void) { return s_bytes_total; }
uint32_t i2s_in_error_count(void) { return s_errors; }
uint32_t i2s_in_timeout_count(void) { return s_timeouts; }

/** 注入流水线。`cpet_app_glue` 在 `cpet_app_begin()` 里调。 */
void i2s_in_bind_pipeline(void* pipe) { s_pipe = (audio_pipeline_t*)pipe; }

void i2s_in_set_raw_tap(i2s_in_raw_tap_fn fn, void* user_ctx) {
  s_raw_tap = fn;
  s_raw_tap_ctx = user_ctx;
}

bool i2s_in_start(void) {
  if (s_rx) return true;                 /* 幂等 */

  /* ① 🔴 **先检查配置自洽**，不合法就不建通道。
   *    这一步是本文件里唯一"能提前发现错误"的地方 ——
   *    MCLK 倍数、槽位、通道数、DMA 深度任一处配错，
   *    通道都会**建成功**，然后安静地采到错的数据。 */
  {
    const i2s_in_cfg_t cfg = i2s_in_cfg_default();
    /* ⚠️ 消费侧通道数传 0：本文件不持有那个配置，
     *    而"通道数一致"由 `i2s_in_config` 的默认值保证（都是 2）。
     *    这里核对的是**其余四条**。 */
    const i2s_in_cfg_status_t st = i2s_in_cfg_check(&cfg, 0);
    if (st != I2S_IN_CFG_OK) {
      ESP_LOGE(TAG, "❌ I2S 配置自检失败：%s", i2s_in_cfg_status_name(st));
      return false;
    }
    ESP_LOGI(TAG, "配置自检通过：MCLK=%u Hz BCLK=%u Hz DMA 深度=%u ms",
             (unsigned)i2s_in_mclk_hz(&cfg), (unsigned)i2s_in_bclk_hz(&cfg),
             (unsigned)i2s_in_dma_span_ms(&cfg));
  }

  /* ② 建通道（**只建 RX**，主模式 —— ES7210 是从模式，靠 S3 给 BCLK/LRCK） */
  i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan_cfg.dma_desc_num = I2S_IN_DMA_DESC_NUM;
  chan_cfg.dma_frame_num = I2S_IN_DMA_FRAME_NUM;
  chan_cfg.auto_clear = true;    /* 读不到新数据时给 0，而不是旧数据 ——
                                  * ⚠️ 旧数据会被当成"一直有声音"，
                                  *    电平永远不下来，VAD 永远说有话音。 */
  esp_err_t e = i2s_new_channel(&chan_cfg, NULL, &s_rx);
  if (e != ESP_OK || !s_rx) {
    ESP_LOGE(TAG, "❌ i2s_new_channel 失败: %s", esp_err_to_name(e));
    s_rx = NULL;
    return false;
  }

  /* ③ 标准模式配置。
   *
   * 🔴 `mclk_multiple` **必须**是 256（= ES7210 的 LRCK 分频）。
   *    这里用宏而不是字面量，且上面已经自检过 ——
   *    两处都写 256 是有意的冗余：一处是"我们要给的"，
   *    一处是"codec 期望的"，它们必须相等。 */
  i2s_std_config_t std_cfg = {
    .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(I2S_IN_SAMPLE_RATE_HZ),
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
                    (i2s_data_bit_width_t)I2S_IN_SLOT_BITS,
                    I2S_SLOT_MODE_STEREO),
    .gpio_cfg = {
      .mclk = CPET_I2S_MCK_GPIO,
      .bclk = CPET_I2S_BCLK_GPIO,
      .ws   = CPET_I2S_LRCK_GPIO,
      .dout = I2S_GPIO_UNUSED,       /* 只有输入，没有输出 */
      .din  = CPET_I2S_DIN_GPIO,
      .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
    },
  };
  /* ⚠️ `I2S_STD_CLK_DEFAULT_CONFIG` 给的是它自己的默认倍数；
   *    必须**显式覆盖**成 256，否则会用默认值而**不报错**。 */
  std_cfg.clk_cfg.mclk_multiple = (i2s_mclk_multiple_t)I2S_IN_MCLK_MULTIPLE;

  e = i2s_channel_init_std_mode(s_rx, &std_cfg);
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "❌ i2s_channel_init_std_mode 失败: %s", esp_err_to_name(e));
    i2s_del_channel(s_rx);
    s_rx = NULL;
    return false;
  }

  e = i2s_channel_enable(s_rx);
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "❌ i2s_channel_enable 失败: %s", esp_err_to_name(e));
    i2s_del_channel(s_rx);
    s_rx = NULL;
    return false;
  }

  ESP_LOGI(TAG, "✅ I2S RX 已启动（主模式 48k/32bit/2ch，MCLK %u×，"
                "MCK=GPIO%d BCLK=GPIO%d LRCK=GPIO%d DIN=GPIO%d）",
           (unsigned)I2S_IN_MCLK_MULTIPLE,
           (int)CPET_I2S_MCK_GPIO, (int)CPET_I2S_BCLK_GPIO,
           (int)CPET_I2S_LRCK_GPIO, (int)CPET_I2S_DIN_GPIO);
  return true;
}

void i2s_in_stop(void) {
  if (!s_rx) return;
  i2s_channel_disable(s_rx);
  i2s_del_channel(s_rx);
  s_rx = NULL;
  ESP_LOGI(TAG, "I2S RX 已停止（累计读到 %u 字节）", (unsigned)s_bytes_total);
}

uint32_t i2s_in_poll_burst(uint32_t max_blocks, uint32_t first_wait_ms) {
  if (!s_rx || max_blocks == 0) return 0;

  uint32_t total_samples = 0;
  for (uint32_t blk = 0; blk < max_blocks; ++blk) {
    const uint32_t wait_ms = (blk == 0) ? first_wait_ms : 0u;
    size_t got = 0;
    const esp_err_t e = i2s_channel_read(s_rx, s_buf, sizeof(s_buf), &got, wait_ms);
    if (e == ESP_ERR_TIMEOUT) {
      if (blk == 0) ++s_timeouts;
      break;
    }
    if (e != ESP_OK) {
      ++s_errors;
      if (s_errors == 1) ESP_LOGE(TAG, "❌ i2s_channel_read 失败: %s", esp_err_to_name(e));
      break;
    }
    if (got == 0) break;
    s_bytes_total += (uint32_t)got;

    if (s_raw_tap) s_raw_tap(s_buf, got, s_raw_tap_ctx);

    if (s_pipe) {
      total_samples += audio_pipeline_step(s_pipe, s_buf, got, NULL);
    }
  }
  return total_samples;
}

uint32_t i2s_in_poll(void) {
  return i2s_in_poll_burst(1, 0);
}
