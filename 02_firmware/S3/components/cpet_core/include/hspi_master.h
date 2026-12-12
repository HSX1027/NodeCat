#pragma once
/**
 * @file hspi_master.h
 * @brief S3 侧 HSPI 主端驱动（ESP-IDF 版，40MHz 全双工）
 *
 * 迁移自 Arduino 版 `hspi_master.cpp`：`SPIClass` → `driver/spi_master.h`
 *
 * 协议：固定 16B 头 `hspi_cmd_header_t` + 变长 payload（见 `hspi_protocol.h`）
 * 取应答：两段式（下发命令 → 再发 PING 取回从机"上一事务"准备好的应答）
 *
 * 🔴 **跨域信号**：本链路 4 根 + `CPET_PICO_INT_GPIO` 在 PICO 断电前
 *    必须置高阻（见 `power_mgr.c` 的 `release_hspi_gpio()`），否则倒灌。
 */

#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
#include "hspi_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t hspi_master_init(void);
bool      hspi_master_ready(void);

/** 下发命令并取回应答。`out_hdr` 必填；payload 可为空 */
esp_err_t hspi_transact(uint8_t cmd, uint16_t param,
                        const uint8_t* payload, size_t payload_len,
                        hspi_cmd_header_t* out_hdr,
                        uint8_t* out_payload, size_t out_cap, size_t* out_len);

/** 心跳 */
esp_err_t hspi_ping(void);

/** PICO 通过 PING 响应回传的状态字（conn/ring%/drops/frames） */
uint32_t hspi_dev_status(void);
/** Raw stats block from PICO (HSPI_CMD_STAT2). */
esp_err_t hspi_read_pico_stats(hspi_pico_stats_t* out);
/** Read compact GNSS snapshot from PICO (HSPI_CMD_GNSS_READ). */
esp_err_t hspi_master_read_gnss(hspi_gnss_packet_t *out);
/** Point the PICO at a specific A2DP sink (6-byte BD address). */
esp_err_t hspi_set_bt_target(const uint8_t mac[6]);

/** 省电协调：请 PICO 把传感器置待机/恢复（`HSPI_CMD_WRITE_POWER`）
 *  `standby=true` 进待机；`false` 恢复。`ready_out` 回填 sensors_ready 标志 */
esp_err_t hspi_power_sync(bool standby, bool* ready_out);

/** 经 HSPI 下发动作 JSON（led / a2dp / usb_host_mode 等） */
esp_err_t hspi_write_io_json(const char* json);
esp_err_t hspi_write_hid_json(const char* json);

/** v0.12.0：本机 Wi-Fi 扫描、配网凭据下发与 PICO 射频真随机数拉取 */
esp_err_t hspi_wifi_scan(char* out_json, size_t cap);
esp_err_t hspi_write_cfg_json(const char* json);
esp_err_t hspi_read_random(uint8_t out_32[32]);

/** 🔴 释放/恢复本链路 GPIO（PICO 断电前后必须调用） */
void hspi_release_gpio(void);
/** SAFETY: float all 6 cross-domain pins; call before cutting PICO power */
void hspi_float_cross_domain_pins(void);
esp_err_t hspi_restore_gpio(void);

/** 音频流：把一段 PCM（44.1k 立体声 16bit）当一帧发给 PICO（只写不读）。
 *  单帧 payload 上限 HSPI_MTU-16 = 2032 字节；调用方自己按实时节奏调用。 */
esp_err_t hspi_audio_send(const void* pcm, uint32_t len);
esp_err_t hspi_audio_clock(int hz);
void hspi_audio_stats(uint32_t* ok, uint32_t* fail);

/** 语音流式识别（Seed-ASR Realtime 2.0 透传） */
esp_err_t hspi_asr_ctrl(uint16_t op, char* out_json, size_t cap);
esp_err_t hspi_asr_send_pcm(const int16_t* pcm_16k, size_t samples, uint8_t* out_ack);

/** 蓝牙 A2DP 耳机控制（STATUS/SCAN/CONNECT/DISCONNECT/CHIME_SET/TEST_CHIME） */
esp_err_t hspi_bt_ctrl(uint16_t op, const uint8_t* payload, size_t plen, char* out_json, size_t cap);

#ifdef __cplusplus
}
#endif
