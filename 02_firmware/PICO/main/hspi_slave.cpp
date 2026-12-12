/**
 * @file hspi_slave.cpp
 * @brief PICO 网关 HSPI 从机实现
 */
#include "hspi_slave.h"
#include "a2dp_source.h"
#include "cpet_hw_compat.h"
#include "cpet_pins.h"
#include "hspi_protocol.h"
#include <driver/gpio.h>
#include <driver/spi_slave.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string.h>

#define HSPI_HOST SPI2_HOST
static const char* TAG = "HSPI_SLAVE";

static GatewayHooks s_hooks_copy = {};
static bool s_has_hooks = false;
static uint8_t s_rx[HSPI_MTU];
static uint8_t s_tx[HSPI_MTU];
static uint8_t s_net_resp_out[HSPI_MTU - sizeof(hspi_cmd_header_t)];

static void fill_response_param(uint8_t cmd, uint16_t param, const uint8_t* payload, size_t len) {
  memset(s_tx, 0, HSPI_MTU);
  hspi_cmd_header_t h = {};
  h.magic = 0xBB;
  h.command = cmd;
  h.param = param;
  h.payload_len = (uint32_t)len;
  memcpy(s_tx, &h, sizeof(h));
  if (payload && len && len <= HSPI_MTU - sizeof(h))
    memcpy(s_tx + sizeof(h), payload, len);
}

static void fill_response(uint8_t cmd, const uint8_t* payload, size_t len) {
  fill_response_param(cmd, 0, payload, len);
}

static void handle_command(const hspi_cmd_header_t* hdr,
                           const uint8_t* payload, size_t plen) {
  switch (hdr->command) {
    case HSPI_CMD_READ_SENSORS: {
      uint8_t out[64]; size_t n = 0;
      if (s_has_hooks && s_hooks_copy.read_sensors) s_hooks_copy.read_sensors(out, &n);
      fill_response(HSPI_CMD_READ_SENSORS, out, n);
      break;
    }
    case HSPI_CMD_READ_EVENT: {
      uint8_t out[512]; size_t n = 0;
      if (s_has_hooks && s_hooks_copy.read_events) s_hooks_copy.read_events(out, &n);
      fill_response(HSPI_CMD_READ_EVENT, out, n);
      break;
    }
    case HSPI_CMD_WRITE_IO:
      if (s_has_hooks && s_hooks_copy.write_io) s_hooks_copy.write_io(payload, plen);
      fill_response(HSPI_CMD_WRITE_IO, nullptr, 0);
      break;
    case HSPI_CMD_WRITE_A2DP:
      if (s_has_hooks && s_hooks_copy.write_a2dp) s_hooks_copy.write_a2dp(payload, plen);
      fill_response_param(HSPI_CMD_WRITE_A2DP, (uint16_t)a2dp_source_fill_pct(), nullptr, 0);
      break;
    case HSPI_CMD_AUDIO:
      if (s_has_hooks && s_hooks_copy.write_a2dp) s_hooks_copy.write_a2dp(payload, plen);
      else (void)a2dp_source_write(payload, plen);
      fill_response_param(HSPI_CMD_AUDIO, (uint16_t)a2dp_source_fill_pct(), nullptr, 0);
      break;
    case HSPI_CMD_WRITE_HID:
      if (s_has_hooks && s_hooks_copy.write_hid) s_hooks_copy.write_hid(payload, plen);
      fill_response(HSPI_CMD_WRITE_HID, nullptr, 0);
      break;
    case HSPI_CMD_WRITE_NET_REQ:
      if (s_has_hooks && s_hooks_copy.write_net_req) s_hooks_copy.write_net_req(payload, plen);
      fill_response(HSPI_CMD_WRITE_NET_REQ, nullptr, 0);
      break;
    case HSPI_CMD_WRITE_NET_REQ_CHUNK: {
      uint8_t ack = (s_has_hooks && s_hooks_copy.write_net_req_chunk)
                        ? s_hooks_copy.write_net_req_chunk(payload, plen)
                        : HSPI_ACK_INVALID;
      fill_response_param(HSPI_CMD_WRITE_NET_REQ_CHUNK, hdr->param, &ack, 1);
      break;
    }
    case HSPI_CMD_READ_NET_RESP: {
      size_t n = 0;
      if (s_has_hooks && s_hooks_copy.read_net_resp) {
        s_hooks_copy.read_net_resp(s_net_resp_out, &n);
      }
      fill_response(HSPI_CMD_READ_NET_RESP, s_net_resp_out, n);
      break;
    }
    case HSPI_CMD_READ_NET_RESP_CHUNK: {
      size_t n = 0;
      if (s_has_hooks && s_hooks_copy.read_net_resp_chunk) {
        s_hooks_copy.read_net_resp_chunk(payload, plen, s_net_resp_out, &n);
      }
      fill_response(HSPI_CMD_READ_NET_RESP_CHUNK, s_net_resp_out, n);
      break;
    }
    case HSPI_CMD_READ_RADAR: {
      /* MIG(ML-0171)：雷达未实现前，本命令字复用为"凭据拉取"（API key） */
      static uint8_t out[512]; size_t n = 0;
      if (s_has_hooks && s_hooks_copy.read_creds) s_hooks_copy.read_creds(out, &n);
      fill_response(HSPI_CMD_READ_RADAR, out, n);
      break;
    }
    case HSPI_CMD_PROG_XFER: {
      uint8_t ack = (s_has_hooks && s_hooks_copy.prog_xfer)
                        ? s_hooks_copy.prog_xfer(hdr->param, payload, plen)
                        : HSPI_ACK_INVALID;
      fill_response(HSPI_CMD_PROG_XFER, &ack, 1);
      break;
    }
    case HSPI_CMD_WRITE_POWER: {
      /* 省电协调：由网关执行传感器的待机/恢复命令并回报结果。
       * ⚠️ 传感器在 **PICO 自己的 DPS_I2C** 上，S3 无法直连 ⇒ 必须在这里做。 */
      uint8_t ack[sizeof(hspi_power_ack_t)] = {0};
      size_t alen = sizeof(ack);
      if (s_has_hooks && s_hooks_copy.write_power) {
        s_hooks_copy.write_power(payload, plen, ack, &alen);
      } else {
        /* 未注册实现：明确回报不支持，让 S3 知道省电协调不可用 */
        hspi_power_ack_t* a = (hspi_power_ack_t*)ack;
        a->status = HSPI_PWR_UNSUPPORTED;
        alen = sizeof(hspi_power_ack_t);
      }
      fill_response(HSPI_CMD_WRITE_POWER, ack, alen);
      break;
    }
    case HSPI_CMD_PING:
    default:
      fill_response(hdr->command, nullptr, 0);
      break;

    /* ── 媒体下载流（MIG(ML-0142)）── */
    case HSPI_CMD_WRITE_DL_BEGIN: {
      uint8_t out[256]; size_t n = 0;
      if (s_has_hooks && s_hooks_copy.write_dl_begin) s_hooks_copy.write_dl_begin(payload, plen, out, &n);
      fill_response(HSPI_CMD_WRITE_DL_BEGIN, out, n);
      break;
    }
    case HSPI_CMD_WRITE_DL_ABORT:
      if (s_has_hooks && s_hooks_copy.write_dl_abort) s_hooks_copy.write_dl_abort();
      fill_response(HSPI_CMD_WRITE_DL_ABORT, nullptr, 0);
      break;
    case HSPI_CMD_READ_DL_DATA: {
      /* param = 主脑本次最多接受的字节数；缓冲 = 8B 头 + 数据 */
      uint32_t want = hdr->param;
      if (want == 0 || want > HSPI_DL_CHUNK_MAX) want = HSPI_DL_CHUNK_MAX;
      static uint8_t out[HSPI_DL_CHUNK_MAX + HSPI_DL_RESP_HDR];
      size_t n = 0;
      if (s_has_hooks && s_hooks_copy.read_dl_data) s_hooks_copy.read_dl_data(want, out, &n);
      fill_response(HSPI_CMD_READ_DL_DATA, out, n);
      break;
    }
    case HSPI_CMD_WIFI_SCAN: {
      static uint8_t out[1024]; size_t n = 0;
      if (s_has_hooks && s_hooks_copy.wifi_scan) s_hooks_copy.wifi_scan(out, &n);
      fill_response(HSPI_CMD_WIFI_SCAN, out, n);
      break;
    }
    case HSPI_CMD_WRITE_CFG: {
      uint8_t ack = (s_has_hooks && s_hooks_copy.write_cfg)
                        ? s_hooks_copy.write_cfg(payload, plen)
                        : HSPI_ACK_INVALID;
      fill_response(HSPI_CMD_WRITE_CFG, &ack, 1);
      break;
    }
    case HSPI_CMD_GNSS_READ: {
      hspi_gnss_packet_t pkt = {};
      if (s_has_hooks && s_hooks_copy.read_gnss) {
        s_hooks_copy.read_gnss(&pkt);
      } else {
        pkt.age_sec = 0xFFFFu;
      }
      fill_response(HSPI_CMD_GNSS_READ, (const uint8_t*)&pkt, sizeof(pkt));
      break;
    }
    case HSPI_CMD_ASR_CTRL: {
      static uint8_t out[1536];
      size_t n = 0;
      if (s_has_hooks && s_hooks_copy.asr_ctrl) {
        s_hooks_copy.asr_ctrl(hdr->param, out, &n);
      }
      fill_response(HSPI_CMD_ASR_CTRL, out, n);
      break;
    }
    case HSPI_CMD_ASR_PCM: {
      uint16_t free_slots = 0;
      uint8_t ack = (s_has_hooks && s_hooks_copy.asr_pcm)
                        ? s_hooks_copy.asr_pcm(payload, plen, &free_slots)
                        : HSPI_ACK_INVALID;
      fill_response_param(HSPI_CMD_ASR_PCM, free_slots, &ack, 1);
      break;
    }
    case HSPI_CMD_BT_CTRL: {
      static uint8_t out[1536];
      size_t n = 0;
      if (s_has_hooks && s_hooks_copy.bt_ctrl) {
        s_hooks_copy.bt_ctrl(hdr->param, payload, plen, out, &n);
      }
      fill_response(HSPI_CMD_BT_CTRL, out, n);
      break;
    }
    case HSPI_CMD_READ_RANDOM: {
      uint8_t out[32] = {0}; size_t n = 0;
      if (s_has_hooks && s_hooks_copy.read_random) s_hooks_copy.read_random(out, &n);
      fill_response(HSPI_CMD_READ_RANDOM, out, n);
      break;
    }
  }
}

void hspi_slave_init(const GatewayHooks* hooks) {
  if (hooks != nullptr) {
    s_hooks_copy = *hooks;
    s_has_hooks = true;
  } else {
    memset(&s_hooks_copy, 0, sizeof(s_hooks_copy));
    s_has_hooks = false;
  }

  spi_bus_config_t buscfg = {};
  buscfg.mosi_io_num = HSPI_MOSI;
  buscfg.miso_io_num = HSPI_MISO;
  buscfg.sclk_io_num = HSPI_CLK;
  buscfg.quadwp_io_num = -1;
  buscfg.quadhd_io_num = -1;
  buscfg.max_transfer_sz = HSPI_MTU;

  spi_slave_interface_config_t slvcfg = {};
  slvcfg.mode = 0;
  slvcfg.spics_io_num = HSPI_CS;
  slvcfg.queue_size = 2;
  slvcfg.flags = 0;

  gpio_set_pull_mode((gpio_num_t)HSPI_MOSI, GPIO_PULLUP_ONLY);
  gpio_set_pull_mode((gpio_num_t)HSPI_CLK, GPIO_PULLUP_ONLY);
  gpio_set_pull_mode((gpio_num_t)HSPI_CS, GPIO_PULLUP_ONLY);

  esp_err_t ret = spi_slave_initialize(HSPI_HOST, &buscfg, &slvcfg, SPI_DMA_CH_AUTO);
  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "slave init fail 0x%x", ret);
    return;
  }
  fill_response(HSPI_CMD_PING, nullptr, 0);
  ESP_LOGI(TAG, "HSPI slave ready (MISO=19)");
}

void task_hspi_slave(void* pv) {
  while (1) {
    spi_slave_transaction_t t = {};
    t.length = HSPI_MTU * 8;
    t.tx_buffer = s_tx;
    t.rx_buffer = s_rx;
    esp_err_t ret = spi_slave_transmit(HSPI_HOST, &t, portMAX_DELAY);
    if (ret == ESP_OK) {
      hspi_cmd_header_t hdr;
      memcpy(&hdr, s_rx, sizeof(hdr));
      if (hdr.magic == 0xAA) {
        size_t plen = hdr.payload_len;
        if (plen > HSPI_MTU - sizeof(hdr)) plen = HSPI_MTU - sizeof(hdr);
        handle_command(&hdr, s_rx + sizeof(hdr), plen);
      }
    }
  }
}
