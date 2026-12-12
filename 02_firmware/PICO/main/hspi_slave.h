#ifndef HSPI_SLAVE_H
#define HSPI_SLAVE_H

/**
 * @file hspi_slave.h
 * @brief PICO 网关 HSPI 从机驱动 (40MHz, 双向 MTU 全双工)。
 *
 * 应答"落后一拍"标准模型: 从机在每事务完成后处理命令并准备下一事务的应答;
 * 主端用两段式(下发命令 -> PING 取回)取应答。
 * 具体业务通过 GatewayHooks 注入, 保持驱动与业务解耦(可扩展)。
 */

#include <stdint.h>
#include <stddef.h>
#include "hspi_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  /* READ_SENSORS: 输出遥测载荷 (hspi_telemetry_packet_t) */
  void (*read_sensors)(uint8_t* out, size_t* out_len);
  /* READ_EVENT: 输出事件 JSON {"events":[...]} */
  void (*read_events)(uint8_t* out, size_t* out_len);
  /* WRITE_IO: 处理动作 JSON (led/a2dp) */
  void (*write_io)(const uint8_t* payload, size_t len);
  /* WRITE_A2DP: 主脑推 PCM 音频流 */
  void (*write_a2dp)(const uint8_t* payload, size_t len);
  /* WRITE_HID: 主脑下发蓝牙 HID 动作 JSON */
  void (*write_hid)(const uint8_t* payload, size_t len);
  /* WRITE_NET_REQ: 处理 HTTP 代理请求 */
  void (*write_net_req)(const uint8_t* payload, size_t len);
  /* WRITE_NET_REQ_CHUNK: 超 2000 B 分片重组，返回 HSPI_ACK_* */
  uint8_t (*write_net_req_chunk)(const uint8_t* payload, size_t len);
  /* READ_NET_RESP: 输出代理响应 JSON */
  void (*read_net_resp)(uint8_t* out, size_t* out_len);
  /* READ_NET_RESP_CHUNK (0x27): 按 4B offset 分片拉取完整代理响应 (12B头 + <=2020B数据) */
  void (*read_net_resp_chunk)(const uint8_t* payload, size_t plen, uint8_t* out, size_t* out_len);
  /* PROG_XFER: 处理程序/规则分块, 返回 ACK 码 (HSPI_ACK_*) */
  uint8_t (*prog_xfer)(uint16_t param, const uint8_t* payload, size_t len);
  /* WRITE_POWER: 省电协调（S3 主脑 → PICO）。
   * 载荷 = `hspi_power_req_t`，实现方回填 `hspi_power_ack_t`。
   * 🔴 **四颗传感器挂在 PICO 的 `DPS_I2C` 上 ⇒ 它们的待机命令只能由 PICO 执行**
   *    （S3 无法直连）；而它们的**供电由 PMIC 控制**（在 S3 的 `TP_I2C` 上）。
   * 见 `Shared_Protocol/hspi_protocol.h` 的 `HSPI_CMD_WRITE_POWER`。 */
  void (*write_power)(const uint8_t* payload, size_t len,
                      uint8_t* ack_out, size_t* ack_len);
  /* ── 媒体下载流（MIG(ML-0142)）──
   * WRITE_DL_BEGIN: payload 为 JSON {"url","type","expect","timeout_ms"}；
   *                 data_out 回填空对象（或错误信息 JSON），data_len 出参。
   * READ_DL_DATA:   want = 主脑本次最多接受的字节数；
   *                 out 需按 [8B 头 + 最多 want 字节] 写入，out_len 出参。
   *                 8B 头 = seq(u16) status(u8) http(u8) total(u32)。
   * WRITE_DL_ABORT: 无载荷，幂等中止。 */
  void (*write_dl_begin)(const uint8_t* payload, size_t len,
                         uint8_t* data_out, size_t* data_len);
  void (*read_dl_data)(uint32_t want, uint8_t* out, size_t* out_len);
  void (*write_dl_abort)(void);
  /* READ_RADAR(0x11) 复用为**凭据拉取**（MIG(ML-0171)，雷达未实现前）：
   * 输出 {"apikey":"...","wifi":0|1,"has":0|1}，供 S3 注入 network_ai。 */
  void (*read_creds)(uint8_t* out, size_t* out_len);
  /* v0.12.0：本机 Wi-Fi 扫描、凭据下发与射频真随机数拉取 */
  void (*wifi_scan)(uint8_t* out, size_t* out_len);
  uint8_t (*write_cfg)(const uint8_t* payload, size_t len);
  void (*read_random)(uint8_t* out, size_t* out_len);
  /* GNSS_READ (0x66): 读取当前 GNSS 定位快照 */
  void (*read_gnss)(hspi_gnss_packet_t* out);
  /* ASR_CTRL (0x67) & ASR_PCM (0x68): 实时流式语音识别控制与 16kHz PCM 推送 */
  void (*asr_ctrl)(uint16_t op, uint8_t* out, size_t* out_len);
  uint8_t (*asr_pcm)(const uint8_t* payload, size_t len, uint16_t* out_free);
  /* BT_CTRL (0x69): A2DP ??????/????/????? */
  void (*bt_ctrl)(uint16_t op, const uint8_t* payload, size_t len, uint8_t* out, size_t* out_len);
} GatewayHooks;

void hspi_slave_init(const GatewayHooks* hooks);
void task_hspi_slave(void* pv);

#ifdef __cplusplus
}
#endif

#endif /* HSPI_SLAVE_H */
