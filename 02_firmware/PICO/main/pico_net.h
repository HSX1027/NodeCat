#pragma once
/**
 * @file pico_net.h
 * @brief PICO 网关真实网络栈 —— esp_wifi (STA) + esp_http_client
 *
 * 取代 `cpet_net_compat.h` 里的 WiFi/HTTPClient **stub**。
 * 这是 PICO 作为「网关」的核心职责：S3 一切出网经本机代理。
 *
 * 架构：
 *   S3 ──HSPI──▶ pico_net_https_post() ──esp_http_client──▶ 云端
 *
 * 凭据：**从 NVS 读取，不进源码**（namespace `cpet_net`，键 `ssid`/`pass`）。
 *   首次配网：`pico_net_set_credentials("SSID","PASS")` 会写入 NVS。
 *   空凭据 ⇒ 不联网（`pico_net_is_connected()` 恒 false，代理返回明确错误）。
 *
 * ⚠️ TLS：已在 MIG(ML-0101) 修复 —— 挂载 `esp_crt_bundle_attach` 根证书包
 *    （`CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y`，200 张根证书）。
 *    修复前因"无 CA 来源 + 未开不安全模式"，**每次 HTTPS 请求都必然失败**。
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 出厂默认校园开放 WiFi（NVS 未设置自定义热点时自动使用） */
#define PICO_NET_DEFAULT_SSID "Campus-Open"
#define PICO_NET_DEFAULT_PASS ""

/** 多 Wi-Fi 优先级持久化上限与条目结构（数值越小优先级越高: 0=校园网Campus-Open, 1=热点, 2=家中, 3=其他） */
#define PICO_NET_WIFI_MAX_SAVED 8
typedef struct __attribute__((packed)) {
    char    ssid[33];
    char    pass[65];
    uint8_t priority;
} pico_wifi_entry_t;

/** 初始化：netif + 事件循环 + esp_wifi（STA）。幂等。 */
esp_err_t pico_net_init(void);

/** 是否已拿到 IP */
bool pico_net_is_connected(void);

/** 阻塞等待 Wi-Fi 拿到 IP（已连上则立即返回 true） */
bool pico_net_wait_connected(uint32_t timeout_ms);

/** Wi-Fi 省电状态持有掩码（按需退出 MAX_MODEM，空闲 4s 后自动回退） */
#define PICO_NET_PS_HTTPS  (1u << 0)
#define PICO_NET_PS_ASR    (1u << 1)
#define PICO_NET_PS_DL     (1u << 2)
#define PICO_NET_PS_A2DP   (1u << 3)
#define PICO_NET_PS_SCAN   (1u << 4)

void pico_net_ps_acquire(uint32_t mask);
void pico_net_ps_release(uint32_t mask);
bool pico_net_ps_has(uint32_t mask);

/** 注册/唤醒网络代理任务（GOT_IP 或 ASR 结束时立即唤醒） */
void pico_net_set_net_task(TaskHandle_t task);
void pico_net_notify_net_task(void);

/** 当前是否持有可用 WiFi 凭据（含出厂默认网络 Campus-Open） */
bool pico_net_has_credentials(void);

/** 当前是否使用出厂默认网络 Campus-Open（NVS 中未保存自定义热点） */
bool pico_net_is_default_wifi(void);

/** 获取当前生效的 WiFi SSID */
const char* pico_net_current_ssid(void);

/** 恢复出厂默认网络 Campus-Open（清除 NVS 自定义热点并立即重连 Campus-Open） */
esp_err_t pico_net_restore_default_wifi(void);

/** 主动发起连接（凭据为空则不做任何事） */
void pico_net_connect(void);

/** 断开（省电用；L3 关 PICO 前 S3 会先通知） */
void pico_net_disconnect(void);

/** 写/更新凭据到 NVS 并重连。任一方为空串则清除凭据。 */
esp_err_t pico_net_set_credentials(const char* ssid, const char* pass);

/** 带优先级 (0..3) upsert 到多 Wi-Fi 列表并持久化到 NVS，同时立即切换连接该 Wi-Fi。 */
esp_err_t pico_net_set_credentials_prio(const char* ssid, const char* pass, uint8_t priority);

/** 从多 Wi-Fi 列表删除自定义条目（不允许删除默认 Campus-Open）。 */
esp_err_t pico_net_remove_wifi(const char* ssid);

/** 立即触发按优先级扫描当前可见 AP 并连接最优已保存 Wi-Fi（扫描无果回退主选 SSID）。 */
void pico_net_auto_select_connect(void);

/** 基于 SSID 关键字推断默认优先级 (Campus-Open=0, 手机热点=1, 其他=2)。 */
uint8_t pico_net_infer_priority(const char* ssid);

/** v0.12.0：扫描周围 2.4GHz Wi-Fi 热点并输出 JSON {"aps":[{"ssid":"...","rssi":-45,"auth":3},...]} */
size_t pico_net_scan_json(char* out, size_t cap);

/** 非阻塞 Wi-Fi 扫描（供 HSPI 从机任务零阻塞应答 S3） */
esp_err_t pico_net_scan_start_async(void);
void      pico_net_scan_poll(void);
bool      pico_net_scan_is_running(void);
bool      pico_net_scan_pop_json(char* out, size_t cap, size_t* out_len);

/** 最近一次错误描述（供 net_respond_error 回给 S3） */
const char* pico_net_last_error(void);

/**
 * HTTPS POST —— 同步阻塞，内部走 esp_http_client。
 * @param url        完整 URL
 * @param headers    JSON 对象字符串，形如 {"Authorization":"Bearer x"}（可为 NULL）
 * @param body       请求体（可为 NULL）
 * @param out        响应缓冲
 * @param out_cap    响应缓冲容量
 * @param out_len    实际写入长度（不含结尾 NUL）
 * @param timeout_ms 超时
 * @return HTTP 状态码；<=0 表示失败（详见 pico_net_last_error()）
 */
int pico_net_https_post(const char* url,
                        const char* headers_json,
                        const char* body,
                        char* out, size_t out_cap, size_t* out_len,
                        int timeout_ms);

/**
 * v0.16.0：通用 HTTPS 请求（支持 GET / POST + 自定义鉴权 Header / Cookie + 自动跟随重定向）。
 */
int pico_net_https_request(const char* method,
                           const char* url,
                           const char* headers_json,
                           const char* body,
                           char* out, size_t out_cap, size_t* out_len,
                           int timeout_ms);

/* ══════════════════════════════════════════════════════════════════════════
 * 流式下载（MIG(ML-0141)）—— 供"下载音乐/图片"使用
 *
 * 为什么单独一套而不是复用 https_post：音乐/图片是 MB 级，
 * 而 https_post 把响应整体收进调用方缓冲（受 4 KB/8 KB 限制）。
 * 这里改为 **HTTP GET + open/read 流式**：PICO 只持有一个小缓冲，
 * 由 S3 按 HSPI 事务节奏逐块拉走，形成天然背压。
 * ══════════════════════════════════════════════════════════════════════════ */

/** 下载状态码（与 hspi_protocol.h 的 HSPI_DL_STATUS_* 一一对应） */
#define PICO_DL_OK      0
#define PICO_DL_EOF     1
#define PICO_DL_HTTP    2
#define PICO_DL_TIMEOUT 3
#define PICO_DL_BADURL  4
#define PICO_DL_IDLE    5
#define PICO_DL_NOSPACE 6

/**
 * @brief 开始一次流式下载（HTTP GET）。
 * @param url          完整 URL（必须 http:// 或 https://）
 * @param expect_bytes 预期长度（0 = 未知）；仅用于日志与上限保护
 * @param timeout_ms   单次读取超时
 * @return 0 成功；其余为 PICO_DL_* 错误码
 */
int pico_net_dl_begin(const char* url, uint32_t expect_bytes, int timeout_ms);

/**
 * v0.16.0：带自定义鉴权头（Authorization / Cookie / X-Api-Key）与 301/302 重定向跟随的流式下载。
 */
int pico_net_dl_begin_ex(const char* url, const char* headers_json,
                         uint32_t expect_bytes, int timeout_ms);

/**
 * @brief 拉取一块数据。
 * @param out        输出缓冲
 * @param want       期望最多取多少字节
 * @param got        实际取到的字节数
 * @param total_out  累计已产出字节数（可为 NULL）
 * @param http_out   最近 HTTP 状态码（可为 NULL）
 * @return PICO_DL_OK（还有数据）/ PICO_DL_EOF（正常结束）/ 其它 = 错误
 */
int pico_net_dl_read(uint8_t* out, uint32_t want, uint32_t* got,
                     uint32_t* total_out, int* http_out);

/** 中止并释放（幂等；下载结束/失败后都应调用） */
void pico_net_dl_abort(void);

/** 是否有正在进行的下载 */
bool pico_net_dl_active(void);

/** SNTP 是否已完成校时（time(NULL) > 1700000000），有效时写出 Unix 秒时间戳 */
bool pico_net_time_valid(int64_t *out_unix_sec);

#ifdef __cplusplus
}
#endif
