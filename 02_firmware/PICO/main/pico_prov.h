/**
 * @file pico_prov.h
 * @brief 首次配网门户（SoftAP + HTTP 配置页）—— 解决"到手即用"的第一步。
 *
 * 问题：全树原先**没有任何配网通道**。`pico_net_set_credentials()` 只有定义、
 *       零调用者；`gateway.cpp` 把 `WIFI_SSID` 硬编码为空串，导致
 *       `pico_net_connect()` 永不可达 ⇒ 用户拿到板子后**无法把 WiFi 告诉它**。
 *
 * 方案（零 App、零额外硬件，只用手机浏览器）：
 *   1. 开机时 NVS 里没有 WiFi 凭据 ⇒ 起 **SoftAP**（默认 SSID `CyberPet-Setup`）
 *      并在 `192.168.4.1` 起一个极小 HTTP 服务；
 *   2. 用户手机连上该热点 → 访问 `http://192.168.4.1/` → 填 WiFi 名/密码/（可选）LLM API key；
 *   3. 提交后写入 NVS，然后**重启**（重启后走正常 STA 流程）。
 *
 * 安全考虑：
 *   · 配置页只在**未配网**时开放，且不提供任何读取已存密码的接口（只写不读）；
 *   · API key 与 WiFi 密码都只写进 NVS，不回显、不进源码；
 *   · 门户默认 5 分钟后自动关闭并重试 STA（避免热点长期暴露）。
 *
 * ⚠️ 本模块与 `pico_net` 共用 WiFi 栈：调用方必须先 `pico_net_init()`。
 */
#ifndef PICO_PROV_H
#define PICO_PROV_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 默认热点名（手机看到的 WiFi 名称） */
#define PICO_PROV_AP_SSID  "CyberPet-Setup"
/** 门户地址（连上热点后浏览器访问） */
#define PICO_PROV_AP_IP    "192.168.4.1"
/** 门户最长开放时间（毫秒）；超时自动关闭以降低暴露面 */
#define PICO_PROV_TIMEOUT_MS  (5u * 60u * 1000u)

/** 是否需要配网（NVS 里没有 WiFi 凭据）。须在 pico_net_init() 之后调用。 */
bool pico_prov_needed(void);

/**
 * @brief 启动配置门户（SoftAP + HTTP）。
 * @return ESP_OK 成功；其它 = 失败（见日志）
 */
esp_err_t pico_prov_start(void);

/** 停止门户（关闭 AP 与 HTTP 服务）。幂等。 */
void pico_prov_stop(void);

/** 门户是否正在运行 */
bool pico_prov_running(void);

/** 已运行时长（毫秒），用于超时判定 */
uint32_t pico_prov_uptime_ms(void);

/**
 * @brief 门户周期维护：超时自动关闭。应在主循环里定期调用。
 * @return true = 本次调用关闭了门户（调用方通常应随之重启或重试 STA）
 */
bool pico_prov_tick(void);

/**
 * @brief 读取用户配置的 LLM API key（供 S3 经 HSPI 拉取注入 network_ai）。
 * @return ESP_OK 成功；ESP_ERR_NVS_NOT_FOUND = 用户没填（S3 应回退到离线能力）
 *
 * ⚠️ 只暴露 API key，**不提供读取 WiFi 密码的接口**（只写不读，降低泄露面）。
 */
esp_err_t pico_prov_get_apikey(char* out, size_t cap);

/** v0.12.0：由 S3 经 HSPI_CMD_WRITE_CFG 直接写入 API key / 语音合成 key */
esp_err_t pico_prov_set_apikey(const char* apikey);
esp_err_t pico_prov_set_asr_key(const char* asr_key);
esp_err_t pico_prov_get_asr_key(char* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif  /* PICO_PROV_H */
