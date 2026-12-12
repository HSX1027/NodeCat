/**
 * @file ws2812_rmt.c
 * @brief WS2812B RMT 发送层（设备侧）。编码在 ws2812_encode.c（纯逻辑、有测试）。
 */
#include "ws2812_rmt.h"
#include "ws2812_encode.h"

#include <string.h>
#include "esp_log.h"
#include "esp_attr.h"
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"

static const char* TAG = "WS2812";

/* RMT 分辨率：10 MHz ⇒ 1 tick = 100 ns。
 * 选它是因为 WS2812B 各段时长都能**整数取整**（见 ws2812_encode.h 的表格），
 * 换成 20 MHz 就只能靠余数近似，反而更难核对。 */
#define WS2812_RMT_RESOLUTION_HZ 10000000

/* 帧缓冲上限与 RMT 通道硬件块配置。
 *
 * 经典 ESP32 整个 RMT 外设共有 8×64 = 512 symbols。ESP-IDF v5 RMT TX 驱动支持
 * 64-symbol 硬件块半满中断（32 symbol 乒乓填充）自动续传长帧，因此通道只需申请
 * 1 个内存块（mem_block_symbols = 64），无需也绝对不能申请装下整帧的 984 symbols
 * （否则 rmt_new_tx_channel 必报 ESP_ERR_NOT_FOUND）。
 *
 * 数据段上限：16 颗 × 3 字节 × 8 bit = 384 symbols；复位段只需 1 个
 * rmt_symbol_word_t（300 + 300 = 600 ticks = 60 µs 低电平）。 */
#define WS2812_MAX_PIXELS 16
#define WS2812_MAX_DATA_SYMBOLS ((size_t)WS2812_MAX_PIXELS * WS2812_BYTES_PER_PIXEL * 8u * WS2812_SYMBOLS_PER_BIT)
#define WS2812_RMT_MEM_BLOCK_SYMBOLS 64u
#define WS2812_RESET_LOW_TICKS (WS2812_RESET_SYMBOLS / 2u)

/* 复用静态缓冲：发送是同步的，且只有主任务会调，无需动态分配。
 * s_symbols 为编码层输出（8B/项），s_rmt_symbols 为硬件原生格式（4B/项）。 */
static ws2812_symbol_t s_symbols[WS2812_MAX_DATA_SYMBOLS];
static rmt_symbol_word_t s_rmt_symbols[WS2812_MAX_DATA_SYMBOLS + 1u];
static uint8_t s_grb[WS2812_MAX_PIXELS * WS2812_BYTES_PER_PIXEL];
/* 每像素 4 字节（r,g,b,pad）的暂存，供 ws2812_pack_grb 使用。 */
static uint8_t s_rgbx[WS2812_MAX_PIXELS * 4];

static rmt_channel_handle_t s_chan = NULL;
static rmt_encoder_handle_t s_encoder = NULL;
static size_t s_pixels = 0;
static bool s_ready = false;

/* 布局检查：ws2812_symbol_t 为宿主机无关的 8B 结构，rmt_symbol_word_t 为 4B 位域联合体。 */
_Static_assert(sizeof(ws2812_symbol_t) == 8, "ws2812_symbol_t must be 8 bytes");
_Static_assert(sizeof(rmt_symbol_word_t) == 4, "rmt_symbol_word_t must be 4 bytes");

esp_err_t ws2812_init(int gpio, size_t pixels) {
  if (s_ready) return ESP_ERR_INVALID_STATE;
  if (pixels == 0 || pixels > WS2812_MAX_PIXELS) {
    ESP_LOGE(TAG, "灯珠数量非法: %u（上限 %u）", (unsigned)pixels, (unsigned)WS2812_MAX_PIXELS);
    return ESP_ERR_INVALID_ARG;
  }

  rmt_tx_channel_config_t cfg = {};
  cfg.gpio_num = (gpio_num_t)gpio;
  cfg.clk_src = RMT_CLK_SRC_DEFAULT;
  cfg.resolution_hz = WS2812_RMT_RESOLUTION_HZ;
  /* 经典 ESP32 每通道 64 symbol，驱动通过 32-symbol 乒乓中断自动续传任意长帧。 */
  cfg.mem_block_symbols = WS2812_RMT_MEM_BLOCK_SYMBOLS;
  cfg.trans_queue_depth = 1;
  cfg.flags.invert_out = false;
  cfg.flags.with_dma = false;   /* 经典 ESP32 无 RMT DMA */

  esp_err_t e = rmt_new_tx_channel(&cfg, &s_chan);
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "rmt_new_tx_channel 失败: %s", esp_err_to_name(e));
    return e;
  }

  /* 使用 copy encoder 直接发送已编码好的 rmt_symbol_word_t 序列
   * （不可用 bytes encoder，否则会把 symbol 字节流按 bit 二次编码）。 */
  rmt_copy_encoder_config_t cenc = {};
  e = rmt_new_copy_encoder(&cenc, &s_encoder);
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "rmt_new_copy_encoder 失败: %s", esp_err_to_name(e));
    rmt_del_channel(s_chan);
    s_chan = NULL;
    return e;
  }

  e = rmt_enable(s_chan);
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "rmt_enable 失败: %s", esp_err_to_name(e));
    rmt_del_encoder(s_encoder);
    rmt_del_channel(s_chan);
    s_encoder = NULL;
    s_chan = NULL;
    return e;
  }

  s_pixels = pixels;
  memset(s_grb, 0, sizeof(s_grb));
  memset(s_rgbx, 0, sizeof(s_rgbx));
  s_ready = true;
  ESP_LOGI(TAG, "✅ WS2812 就绪：%u 颗 @ GPIO%d（RMT %d Hz，1 tick = %d ns）",
           (unsigned)pixels, gpio, WS2812_RMT_RESOLUTION_HZ,
           1000000000 / WS2812_RMT_RESOLUTION_HZ);
  return ws2812_clear();
}

bool ws2812_ready(void) { return s_ready; }

size_t ws2812_pixel_count(void) { return s_pixels; }

void ws2812_set_pixel(size_t index, uint32_t rgb) {
  if (!s_ready || index >= s_pixels) return;
  s_rgbx[index * 4 + 0] = (uint8_t)((rgb >> 16) & 0xFF);   /* R */
  s_rgbx[index * 4 + 1] = (uint8_t)((rgb >> 8) & 0xFF);    /* G */
  s_rgbx[index * 4 + 2] = (uint8_t)(rgb & 0xFF);           /* B */
  s_rgbx[index * 4 + 3] = 0;
  ws2812_pack_grb(s_rgbx, s_pixels, s_grb);
}

void ws2812_set_all(uint32_t rgb) {
  for (size_t i = 0; i < s_pixels; ++i) ws2812_set_pixel(i, rgb);
}

esp_err_t ws2812_show(void) {
  if (!s_ready) return ESP_ERR_INVALID_STATE;

  /* 编码：GRB 字节 -> ws2812_symbol_t（复用宿主机单测覆盖的纯逻辑编码层）。
   * 容量不足时编码层返回 0（失败关闭），这里如实报错，不发半帧。 */
  const size_t nbytes = s_pixels * WS2812_BYTES_PER_PIXEL;
  const size_t nenc = ws2812_encode(s_grb, nbytes, s_symbols, WS2812_MAX_DATA_SYMBOLS);
  if (nenc == 0) {
    ESP_LOGE(TAG, "编码失败（容量 %u）", (unsigned)WS2812_MAX_DATA_SYMBOLS);
    return ESP_ERR_INVALID_SIZE;
  }

  /* 转换为硬件原生 4B rmt_symbol_word_t（ws2812_symbol_t 为 8B 跨平台布局）。 */
  for (size_t i = 0; i < nenc; ++i) {
    s_rmt_symbols[i] = (rmt_symbol_word_t) {
      .duration0 = s_symbols[i].duration0,
      .level0 = s_symbols[i].level0 ? 1u : 0u,
      .duration1 = s_symbols[i].duration1,
      .level1 = s_symbols[i].level1 ? 1u : 0u,
    };
  }

  /* 复位段：手册要求 > 50 µs 低电平。用 1 个 symbol 拆成两段各 300 tick = 60 µs
   * （避免 duration=0 被硬件当成 EOF 立即停发，也无需 600 个冗余 symbol）。 */
  s_rmt_symbols[nenc] = (rmt_symbol_word_t) {
    .duration0 = WS2812_RESET_LOW_TICKS,
    .level0 = 0,
    .duration1 = WS2812_RESET_SYMBOLS - WS2812_RESET_LOW_TICKS,
    .level1 = 0,
  };
  const size_t total = nenc + 1u;
  const size_t bytes = total * sizeof(rmt_symbol_word_t);

  rmt_transmit_config_t tx = {};
  tx.loop_count = 0;             /* 不循环：发一帧就停 */
  tx.flags.eot_level = 0;        /* 发完保持低电平（WS2812 的空闲态） */

  esp_err_t e = rmt_transmit(s_chan, s_encoder, s_rmt_symbols, bytes, &tx);
  if (e != ESP_OK) {
    ESP_LOGE(TAG, "rmt_transmit 失败: %s", esp_err_to_name(e));
    return e;
  }
  /* 同步等待：调用方（gateway 的 write_io）本来就是顺序处理一条指令，
   * 且一帧只有几十到数百微秒，阻塞可接受。若将来要非阻塞，改成 rmt_tx_wait_all_done
   * 的超时为 0 并在别处轮询。 */
  return rmt_tx_wait_all_done(s_chan, 100);
}

esp_err_t ws2812_clear(void) {
  if (!s_ready) return ESP_ERR_INVALID_STATE;
  memset(s_grb, 0, sizeof(s_grb));
  memset(s_rgbx, 0, sizeof(s_rgbx));
  return ws2812_show();
}
