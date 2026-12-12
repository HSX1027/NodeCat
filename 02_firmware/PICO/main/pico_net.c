/**
 * @file pico_net.c
 * @brief PICO 网关真实网络栈实现（esp_wifi STA + esp_http_client）
 *
 * 取代 cpet_net_compat.h 的 stub。PICO 是「网关」，这是它的核心职责。
 */

#include "pico_net.h"

#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <time.h>
#include <ctype.h>

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"   /* MIG(ML-0101): 挂载根证书包，修复 HTTPS 必然失败 */
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"

static const char* TAG = "NET";

static void on_sntp_sync_cb(struct timeval* tv) {
    int64_t ts = tv ? (int64_t)tv->tv_sec : (int64_t)time(NULL);
    ESP_LOGI(TAG, "SNTP synced ts=%lld", (long long)ts);
    pico_net_notify_net_task();
}

#define NVS_NS                     "cpet_net"
#define BIT_GOT_IP                 BIT0
#define BIT_SCAN_DONE              BIT1
#define PICO_WIFI_MAX_TX_POWER_QDBM 72 /* 18 dBm (单位 0.25 dBm, 范围 8..84) */
#define PICO_PS_IDLE_HOLD_US       (4000ULL * 1000ULL)

static EventGroupHandle_t s_evt   = NULL;
static bool               s_inited = false;
static char               s_ssid[64] = {0};
static char               s_pass[64] = {0};
static char               s_primary_ssid[64] = {0};
static char               s_primary_pass[64] = {0};
static bool               s_is_default_wifi = false;
static char               s_err[192] = "未初始化";
static int                s_retry    = 0;
static int                s_consec_conn_fail = 0;
static bool               s_manual_disconnect = false;

#define WIFI_LIST_MAGIC   0x57494631u
#define WIFI_LIST_NVS_KEY "wifi_list"
typedef struct __attribute__((packed)) {
    uint32_t          magic;
    uint8_t           count;
    uint8_t           rsv[3];
    pico_wifi_entry_t items[PICO_NET_WIFI_MAX_SAVED];
} wifi_list_blob_t;

static SemaphoreHandle_t  s_wifi_mux = NULL;
static pico_wifi_entry_t  s_wifi_list[PICO_NET_WIFI_MAX_SAVED];
static size_t             s_wifi_count = 0;

#define SCAN_MODE_USER    (1u << 0)
#define SCAN_MODE_AUTO    (1u << 1)
static SemaphoreHandle_t  s_scan_mux = NULL;
static volatile bool      s_scan_running = false;
static volatile uint8_t   s_scan_mode = 0;
static volatile bool      s_scan_ready = false;
static volatile bool      s_scan_pause_connect = false;
static volatile bool      s_auto_select_req = false;
static volatile bool      s_auto_select_force = false;
static uint32_t           s_last_auto_scan_ms = 0;
static uint32_t           s_scan_start_ms = 0;
static char               s_scan_json[1024] = "{\"aps\":[]}";

static SemaphoreHandle_t  s_ps_mux = NULL;
static uint32_t           s_ps_mask = 0;
static wifi_ps_type_t     s_cur_ps = WIFI_PS_MIN_MODEM;
static int64_t            s_ps_hold_until_us = 0;
static esp_timer_handle_t s_ps_idle_timer = NULL;
static esp_timer_handle_t s_reconn_timer = NULL;
static TaskHandle_t       s_net_task = NULL;

static const uint32_t s_reconn_backoff_ms[] = {
    1000u, 1000u, 2000u, 4000u, 8000u, 15000u, 30000u
};

static void apply_wifi_tx_power_cap(void) {
    esp_err_t e = esp_wifi_set_max_tx_power(PICO_WIFI_MAX_TX_POWER_QDBM);
    int8_t actual = 0;
    if (esp_wifi_get_max_tx_power(&actual) == ESP_OK) {
        ESP_LOGI(TAG, "WiFi TX 功率上限=%d (0.25dBm, 目标=%d): %s",
                 (int)actual, PICO_WIFI_MAX_TX_POWER_QDBM, esp_err_to_name(e));
    } else {
        ESP_LOGW(TAG, "WiFi TX 功率上限设置=%d: %s",
                 PICO_WIFI_MAX_TX_POWER_QDBM, esp_err_to_name(e));
    }
}

static const char* ps_name(wifi_ps_type_t ps) {
    switch (ps) {
    case WIFI_PS_NONE:      return "NONE";
    case WIFI_PS_MIN_MODEM: return "MIN_MODEM";
    case WIFI_PS_MAX_MODEM: return "MAX_MODEM";
    default:                return "UNKNOWN";
    }
}

static void ps_evaluate_locked(void) {
    if (!s_inited) return;
    int64_t now_us = esp_timer_get_time();
    bool has_data_req = (s_ps_mask & (PICO_NET_PS_HTTPS | PICO_NET_PS_ASR |
                                      PICO_NET_PS_DL | PICO_NET_PS_SCAN)) != 0;
    bool has_a2dp = (s_ps_mask & PICO_NET_PS_A2DP) != 0;

    wifi_ps_type_t target = WIFI_PS_MIN_MODEM;
    if (has_data_req) {
        /* BT 共存时保持 MIN_MODEM 以兼顾共存调度；无 A2DP 时用 NONE 获最低延迟 */
        target = has_a2dp ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE;
    } else if (has_a2dp || now_us < s_ps_hold_until_us) {
        target = WIFI_PS_MIN_MODEM;
    }

    if (target != s_cur_ps) {
        esp_err_t e = esp_wifi_set_ps(target);
        if (e == ESP_OK) {
            s_cur_ps = target;
            ESP_LOGI(TAG, "WiFi PS -> %s (mask=0x%lx)",
                     ps_name(target), (unsigned long)s_ps_mask);
        } else {
            ESP_LOGW(TAG, "WiFi PS -> %s 失败: %s",
                     ps_name(target), esp_err_to_name(e));
        }
    }
}

static void on_ps_idle_timer(void* arg) {
    (void)arg;
    if (!s_ps_mux) return;
    xSemaphoreTake(s_ps_mux, portMAX_DELAY);
    ps_evaluate_locked();
    xSemaphoreGive(s_ps_mux);
}

void pico_net_ps_acquire(uint32_t mask) {
    if (!mask) return;
    if (!s_ps_mux) {
        s_ps_mask |= mask;
        return;
    }
    xSemaphoreTake(s_ps_mux, portMAX_DELAY);
    s_ps_mask |= mask;
    if (s_ps_idle_timer) esp_timer_stop(s_ps_idle_timer);
    s_ps_hold_until_us = 0;
    ps_evaluate_locked();
    xSemaphoreGive(s_ps_mux);
}

void pico_net_ps_release(uint32_t mask) {
    if (!mask) return;
    if (!s_ps_mux) {
        s_ps_mask &= ~mask;
        return;
    }
    xSemaphoreTake(s_ps_mux, portMAX_DELAY);
    s_ps_mask &= ~mask;
    if (s_ps_mask == 0) {
        s_ps_hold_until_us = esp_timer_get_time() + (int64_t)PICO_PS_IDLE_HOLD_US;
        if (s_ps_idle_timer) {
            esp_timer_stop(s_ps_idle_timer);
            esp_timer_start_once(s_ps_idle_timer, PICO_PS_IDLE_HOLD_US);
        }
    }
    ps_evaluate_locked();
    xSemaphoreGive(s_ps_mux);
}

bool pico_net_ps_has(uint32_t mask) {
    if (!mask) return false;
    if (!s_ps_mux) return (s_ps_mask & mask) != 0;
    xSemaphoreTake(s_ps_mux, portMAX_DELAY);
    bool active = (s_ps_mask & mask) != 0;
    xSemaphoreGive(s_ps_mux);
    return active;
}

void pico_net_set_net_task(TaskHandle_t task) {
    s_net_task = task;
}

void pico_net_notify_net_task(void) {
    if (s_net_task) {
        xTaskNotifyGive(s_net_task);
    }
}

static void cancel_reconnect(void) {
    if (s_reconn_timer) {
        esp_timer_stop(s_reconn_timer);
    }
}

static void schedule_reconnect(void);

static void on_reconn_timer(void* arg) {
    (void)arg;
    if (!s_inited || s_scan_pause_connect || s_manual_disconnect || !s_ssid[0]) return;
    if (pico_net_is_connected()) return;
    if (s_retry >= 2 && (s_ps_mask & PICO_NET_PS_A2DP) == 0) {
        ESP_LOGI(TAG, "WiFi 第 %d 次重连触发扫描择优…", s_retry);
        s_auto_select_req = true;
        return;
    }
    ESP_LOGI(TAG, "执行 WiFi 第 %d 次退避重连…", s_retry);
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) {
        ESP_LOGW(TAG, "退避重连 esp_wifi_connect 失败 (%s)，重新调度", esp_err_to_name(err));
        schedule_reconnect();
    }
}

static void schedule_reconnect(void) {
    if (!s_inited || s_scan_pause_connect || s_manual_disconnect || !s_ssid[0]) return;
    s_retry++;
    size_t n = sizeof(s_reconn_backoff_ms) / sizeof(s_reconn_backoff_ms[0]);
    size_t idx = (size_t)(s_retry - 1);
    if (idx >= n) idx = n - 1;
    uint32_t delay_ms = s_reconn_backoff_ms[idx];
    snprintf(s_err, sizeof(s_err), "WiFi 断开，%lums 后第 %d 次重连…",
             (unsigned long)delay_ms, s_retry);
    ESP_LOGW(TAG, "%s", s_err);
    if (s_reconn_timer) {
        esp_timer_stop(s_reconn_timer);
        esp_timer_start_once(s_reconn_timer, (uint64_t)delay_ms * 1000ULL);
    } else {
        esp_wifi_connect();
    }
}

/* ══════════════════════════════════════════════════════════════════════════
 * 凭据：NVS
 * ══════════════════════════════════════════════════════════════════════════ */
static void apply_sta_config_and_connect(void) {
    if (!s_inited || !s_ssid[0]) return;
    s_manual_disconnect = false;
    cancel_reconnect();
    wifi_config_t wc = {0};
    snprintf((char*)wc.sta.ssid, sizeof(wc.sta.ssid), "%s", s_ssid);
    snprintf((char*)wc.sta.password, sizeof(wc.sta.password), "%s", s_pass);
    wc.sta.threshold.authmode = s_pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable  = true;
    wc.sta.pmf_cfg.required = false;
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    s_retry = 0;
    esp_wifi_connect();
}

static bool str_contains_ci(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (size_t i = 0; hay[i]; i++) {
        size_t j = 0;
        while (j < nlen && hay[i + j]) {
            unsigned char a = (unsigned char)hay[i + j];
            unsigned char b = (unsigned char)needle[j];
            if (tolower(a) != tolower(b)) break;
            j++;
        }
        if (j == nlen) return true;
    }
    return false;
}

uint8_t pico_net_infer_priority(const char* ssid) {
    if (!ssid || !ssid[0] || strcmp(ssid, PICO_NET_DEFAULT_SSID) == 0) return 0u;
    static const char* const k_hotspot_kw[] = {
        "iPhone", "Xiaomi", "Redmi", "HUAWEI", "Honor", "OPPO", "vivo", "Pixel", "热点"
    };
    for (size_t i = 0; i < sizeof(k_hotspot_kw) / sizeof(k_hotspot_kw[0]); i++) {
        if (str_contains_ci(ssid, k_hotspot_kw[i])) return 1u;
    }
    return 2u;
}

static void wifi_list_lock(void) {
    if (s_wifi_mux) xSemaphoreTake(s_wifi_mux, portMAX_DELAY);
}

static void wifi_list_unlock(void) {
    if (s_wifi_mux) xSemaphoreGive(s_wifi_mux);
}

static int wifi_list_find_locked(const char* ssid) {
    if (!ssid || !ssid[0]) return -1;
    for (size_t i = 0; i < s_wifi_count; i++) {
        if (strcmp(s_wifi_list[i].ssid, ssid) == 0) return (int)i;
    }
    return -1;
}

static bool wifi_list_ensure_default_locked(void) {
    int idx = wifi_list_find_locked(PICO_NET_DEFAULT_SSID);
    if (idx >= 0) {
        bool changed = (s_wifi_list[idx].priority != 0u || s_wifi_list[idx].pass[0] != '\0');
        s_wifi_list[idx].pass[0] = '\0';
        s_wifi_list[idx].priority = 0u;
        return changed;
    }
    size_t dst = s_wifi_count;
    if (dst >= PICO_NET_WIFI_MAX_SAVED) {
        dst = PICO_NET_WIFI_MAX_SAVED - 1;
        uint8_t worst = 0;
        for (size_t i = 0; i < s_wifi_count; i++) {
            if (s_wifi_list[i].priority >= worst) {
                worst = s_wifi_list[i].priority;
                dst = i;
            }
        }
    } else {
        s_wifi_count++;
    }
    memset(&s_wifi_list[dst], 0, sizeof(s_wifi_list[dst]));
    snprintf(s_wifi_list[dst].ssid, sizeof(s_wifi_list[dst].ssid), "%s", PICO_NET_DEFAULT_SSID);
    s_wifi_list[dst].priority = 0u;
    return true;
}

static void wifi_list_upsert_locked(const char* ssid, const char* pass, uint8_t priority) {
    if (!ssid || !ssid[0]) return;
    if (priority > 3u) priority = 3u;
    const char* p = pass ? pass : "";
    if (strcmp(ssid, PICO_NET_DEFAULT_SSID) == 0 && p[0] == '\0') priority = 0u;

    int idx = wifi_list_find_locked(ssid);
    if (idx >= 0) {
        snprintf(s_wifi_list[idx].pass, sizeof(s_wifi_list[idx].pass), "%s", p);
        s_wifi_list[idx].priority = priority;
        wifi_list_ensure_default_locked();
        return;
    }

    size_t dst = s_wifi_count;
    if (dst >= PICO_NET_WIFI_MAX_SAVED) {
        dst = 0;
        int best_evict = -1;
        uint8_t worst = 0;
        for (size_t i = 0; i < s_wifi_count; i++) {
            if (strcmp(s_wifi_list[i].ssid, PICO_NET_DEFAULT_SSID) == 0) continue;
            if (best_evict < 0 || s_wifi_list[i].priority >= worst) {
                worst = s_wifi_list[i].priority;
                best_evict = (int)i;
            }
        }
        dst = (best_evict >= 0) ? (size_t)best_evict : (PICO_NET_WIFI_MAX_SAVED - 1);
    } else {
        s_wifi_count++;
    }
    memset(&s_wifi_list[dst], 0, sizeof(s_wifi_list[dst]));
    snprintf(s_wifi_list[dst].ssid, sizeof(s_wifi_list[dst].ssid), "%s", ssid);
    snprintf(s_wifi_list[dst].pass, sizeof(s_wifi_list[dst].pass), "%s", p);
    s_wifi_list[dst].priority = priority;
    wifi_list_ensure_default_locked();
}

static esp_err_t wifi_list_save_nvs_locked(nvs_handle_t h) {
    wifi_list_blob_t blob;
    memset(&blob, 0, sizeof(blob));
    blob.magic = WIFI_LIST_MAGIC;
    blob.count = (uint8_t)(s_wifi_count > PICO_NET_WIFI_MAX_SAVED ? PICO_NET_WIFI_MAX_SAVED : s_wifi_count);
    for (size_t i = 0; i < blob.count; i++) {
        blob.items[i] = s_wifi_list[i];
    }
    return nvs_set_blob(h, WIFI_LIST_NVS_KEY, &blob, sizeof(blob));
}

static void set_active_ssid_pass(const char* ssid, const char* pass) {
    snprintf(s_ssid, sizeof(s_ssid), "%s", ssid ? ssid : "");
    snprintf(s_pass, sizeof(s_pass), "%s", pass ? pass : "");
    s_is_default_wifi = (strcmp(s_ssid, PICO_NET_DEFAULT_SSID) == 0 && s_pass[0] == '\0');
}

static void load_default_campus_wifi(void) {
    snprintf(s_primary_ssid, sizeof(s_primary_ssid), "%s", PICO_NET_DEFAULT_SSID);
    s_primary_pass[0] = '\0';
    set_active_ssid_pass(PICO_NET_DEFAULT_SSID, "");
}

static void load_credentials(void) {
    wifi_list_lock();
    memset(s_wifi_list, 0, sizeof(s_wifi_list));
    s_wifi_count = 0;

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        wifi_list_ensure_default_locked();
        load_default_campus_wifi();
        wifi_list_unlock();
        ESP_LOGI(TAG, "NVS 无 '%s' 命名空间 ⇒ 自动使用出厂默认校园网 SSID=%s（开放网络）",
                 NVS_NS, s_ssid);
        return;
    }

    bool need_save = false;
    wifi_list_blob_t blob;
    size_t blen = sizeof(blob);
    if (nvs_get_blob(h, WIFI_LIST_NVS_KEY, &blob, &blen) == ESP_OK &&
        blen == sizeof(blob) && blob.magic == WIFI_LIST_MAGIC &&
        blob.count <= PICO_NET_WIFI_MAX_SAVED) {
        for (uint8_t i = 0; i < blob.count; i++) {
            blob.items[i].ssid[sizeof(blob.items[i].ssid) - 1] = '\0';
            blob.items[i].pass[sizeof(blob.items[i].pass) - 1] = '\0';
            if (!blob.items[i].ssid[0]) continue;
            if (blob.items[i].priority > 3u) blob.items[i].priority = 3u;
            s_wifi_list[s_wifi_count++] = blob.items[i];
        }
    } else {
        need_save = true;
    }
    if (wifi_list_ensure_default_locked()) {
        need_save = true;
    }

    char leg_ssid[64] = {0};
    char leg_pass[64] = {0};
    size_t n = sizeof(leg_ssid);
    if (nvs_get_str(h, "ssid", leg_ssid, &n) != ESP_OK) leg_ssid[0] = '\0';
    n = sizeof(leg_pass);
    if (nvs_get_str(h, "pass", leg_pass, &n) != ESP_OK) leg_pass[0] = '\0';
    nvs_close(h);

    if (leg_ssid[0] && strcmp(leg_ssid, PICO_NET_DEFAULT_SSID) != 0) {
        int existing = wifi_list_find_locked(leg_ssid);
        if (existing < 0) {
            uint8_t prio = pico_net_infer_priority(leg_ssid);
            wifi_list_upsert_locked(leg_ssid, leg_pass, prio);
            need_save = true;
            ESP_LOGI(TAG, "迁移旧 NVS WiFi 至多条列表: SSID=%s prio=%u", leg_ssid, (unsigned)prio);
        } else if (strcmp(s_wifi_list[existing].pass, leg_pass) != 0) {
            wifi_list_upsert_locked(leg_ssid, leg_pass, s_wifi_list[existing].priority);
            need_save = true;
        }
    }

    if (need_save) {
        nvs_handle_t hw;
        if (nvs_open(NVS_NS, NVS_READWRITE, &hw) == ESP_OK) {
            if (wifi_list_save_nvs_locked(hw) == ESP_OK) nvs_commit(hw);
            nvs_close(hw);
        }
    }

    if (leg_ssid[0]) {
        snprintf(s_primary_ssid, sizeof(s_primary_ssid), "%s", leg_ssid);
        snprintf(s_primary_pass, sizeof(s_primary_pass), "%s", leg_pass);
        set_active_ssid_pass(leg_ssid, leg_pass);
    } else {
        load_default_campus_wifi();
    }
    ESP_LOGI(TAG, "已加载多 WiFi 列表 (%u 条, 主选=%s, 默认=%d)",
             (unsigned)s_wifi_count, s_primary_ssid, s_is_default_wifi ? 1 : 0);
    wifi_list_unlock();
}

esp_err_t pico_net_set_credentials_prio(const char* ssid, const char* pass, uint8_t priority) {
    if (!ssid || !ssid[0]) {
        return pico_net_restore_default_wifi();
    }
    if (priority > 3u) priority = 3u;
    const char* p = pass ? pass : "";

    nvs_handle_t h;
    esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (e != ESP_OK) return e;

    wifi_list_lock();
    wifi_list_upsert_locked(ssid, p, priority);
    e = wifi_list_save_nvs_locked(h);
    if (e == ESP_OK) {
        nvs_set_str(h, "ssid", ssid);
        nvs_set_str(h, "pass", p);
        nvs_commit(h);
    }
    snprintf(s_primary_ssid, sizeof(s_primary_ssid), "%s", ssid);
    snprintf(s_primary_pass, sizeof(s_primary_pass), "%s", p);
    set_active_ssid_pass(ssid, p);
    wifi_list_unlock();
    nvs_close(h);

    s_auto_select_req = false;
    s_auto_select_force = false;
    ESP_LOGI(TAG, "WiFi 凭据已 upsert (SSID=%s, prio=%u, count=%u)",
             ssid, (unsigned)priority, (unsigned)s_wifi_count);
    apply_sta_config_and_connect();
    return e;
}

esp_err_t pico_net_set_credentials(const char* ssid, const char* pass) {
    if (!ssid || !ssid[0]) {
        return pico_net_restore_default_wifi();
    }
    uint8_t prio = pico_net_infer_priority(ssid);
    wifi_list_lock();
    int idx = wifi_list_find_locked(ssid);
    if (idx >= 0) prio = s_wifi_list[idx].priority;
    wifi_list_unlock();
    return pico_net_set_credentials_prio(ssid, pass, prio);
}

esp_err_t pico_net_remove_wifi(const char* ssid) {
    if (!ssid || !ssid[0] || strcmp(ssid, PICO_NET_DEFAULT_SSID) == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    wifi_list_lock();
    int idx = wifi_list_find_locked(ssid);
    if (idx < 0) {
        wifi_list_unlock();
        return ESP_ERR_NOT_FOUND;
    }
    for (size_t i = (size_t)idx; i + 1 < s_wifi_count; i++) {
        s_wifi_list[i] = s_wifi_list[i + 1];
    }
    if (s_wifi_count > 0) {
        memset(&s_wifi_list[s_wifi_count - 1], 0, sizeof(s_wifi_list[0]));
        s_wifi_count--;
    }
    wifi_list_ensure_default_locked();

    nvs_handle_t h;
    esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = wifi_list_save_nvs_locked(h);
        char leg_ssid[64] = {0};
        size_t n = sizeof(leg_ssid);
        if (nvs_get_str(h, "ssid", leg_ssid, &n) == ESP_OK && strcmp(leg_ssid, ssid) == 0) {
            nvs_erase_key(h, "ssid");
            nvs_erase_key(h, "pass");
        }
        nvs_commit(h);
        nvs_close(h);
    }
    bool removed_primary = (strcmp(s_primary_ssid, ssid) == 0);
    bool removed_active = (strcmp(s_ssid, ssid) == 0);
    if (removed_primary) {
        snprintf(s_primary_ssid, sizeof(s_primary_ssid), "%s", PICO_NET_DEFAULT_SSID);
        s_primary_pass[0] = '\0';
    }
    if (removed_active) {
        set_active_ssid_pass(s_primary_ssid, s_primary_pass);
    }
    wifi_list_unlock();
    ESP_LOGI(TAG, "已删除自定义 WiFi: %s (remaining=%u)", ssid, (unsigned)s_wifi_count);
    if (removed_active) {
        if (s_inited) esp_wifi_disconnect();
        pico_net_auto_select_connect();
    }
    return e;
}

void pico_net_auto_select_connect(void) {
    s_manual_disconnect = false;
    cancel_reconnect();
    s_auto_select_force = true;
    s_auto_select_req = true;
}

esp_err_t pico_net_restore_default_wifi(void) {
    nvs_handle_t h;
    esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (e != ESP_OK) return e;
    nvs_erase_key(h, "ssid");
    nvs_erase_key(h, "pass");
    wifi_list_lock();
    wifi_list_ensure_default_locked();
    wifi_list_save_nvs_locked(h);
    load_default_campus_wifi();
    wifi_list_unlock();
    nvs_commit(h);
    nvs_close(h);
    s_auto_select_req = false;
    s_auto_select_force = false;
    ESP_LOGI(TAG, "自定义凭据已清除，回退默认校园网 SSID=%s", s_ssid);
    apply_sta_config_and_connect();
    return ESP_OK;
}

bool pico_net_has_credentials(void) {
    return s_ssid[0] != '\0';
}

bool pico_net_is_default_wifi(void) {
    return s_is_default_wifi;
}

const char* pico_net_current_ssid(void) {
    return s_ssid;
}

/* ══════════════════════════════════════════════════════════════════════════
 * 事件处理
 * ══════════════════════════════════════════════════════════════════════════ */
static void on_wifi_event(void* arg, esp_event_base_t base,
                          int32_t id, void* data) {
    (void)arg;
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_START:
            apply_wifi_tx_power_cap();
            if (s_ssid[0] && !s_manual_disconnect) {
                if ((s_ps_mask & PICO_NET_PS_A2DP) == 0) {
                    s_auto_select_force = true;
                    s_auto_select_req = true;
                } else {
                    esp_wifi_connect();
                }
            }
            break;
        case WIFI_EVENT_STA_DISCONNECTED: {
            xEventGroupClearBits(s_evt, BIT_GOT_IP);
            s_consec_conn_fail = 0;
            if (s_scan_pause_connect || s_manual_disconnect) {
                cancel_reconnect();
                break;
            }
            if (s_ssid[0]) {
                schedule_reconnect();
            }
            break;
        }
        case WIFI_EVENT_SCAN_DONE:
            if (s_evt) xEventGroupSetBits(s_evt, BIT_SCAN_DONE);
            break;
        default: break;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* ev = (ip_event_got_ip_t*)data;
        cancel_reconnect();
        s_retry = 0;
        s_consec_conn_fail = 0;
        snprintf(s_err, sizeof(s_err), "已连接");
        xEventGroupSetBits(s_evt, BIT_GOT_IP);
        ESP_LOGI(TAG, "✅ 已联网  IP=" IPSTR, IP2STR(&ev->ip_info.ip));
        {
            static bool s_sntp_started = false;
            if (!s_sntp_started) {
                s_sntp_started = true;
                esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
                esp_sntp_setservername(0, "ntp.aliyun.com");
                esp_sntp_setservername(1, "cn.pool.ntp.org");
                esp_sntp_setservername(2, "pool.ntp.org");
                esp_sntp_set_time_sync_notification_cb(on_sntp_sync_cb);
                esp_sntp_init();
            }
        }
        pico_net_notify_net_task();
    }
}

/* ══════════════════════════════════════════════════════════════════════════
 * 初始化
 * ══════════════════════════════════════════════════════════════════════════ */
esp_err_t pico_net_init(void) {
    if (s_inited) return ESP_OK;

    s_evt = xEventGroupCreate();
    if (!s_evt) return ESP_ERR_NO_MEM;
    s_wifi_mux = xSemaphoreCreateMutex();
    if (!s_wifi_mux) return ESP_ERR_NO_MEM;
    s_scan_mux = xSemaphoreCreateMutex();
    if (!s_scan_mux) return ESP_ERR_NO_MEM;
    s_ps_mux = xSemaphoreCreateMutex();
    if (!s_ps_mux) return ESP_ERR_NO_MEM;

    load_credentials();

    const esp_timer_create_args_t ps_tmr_args = {
        .callback = &on_ps_idle_timer,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "wifi_ps_idle",
        .skip_unhandled_events = true,
    };
    ESP_ERROR_CHECK(esp_timer_create(&ps_tmr_args, &s_ps_idle_timer));

    const esp_timer_create_args_t reconn_tmr_args = {
        .callback = &on_reconn_timer,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "wifi_reconn",
        .skip_unhandled_events = true,
    };
    ESP_ERROR_CHECK(esp_timer_create(&reconn_tmr_args, &s_reconn_timer));

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &on_wifi_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &on_wifi_event, NULL, NULL));

    wifi_config_t wc = {};
    if (s_ssid[0]) {
        snprintf((char*)wc.sta.ssid, sizeof(wc.sta.ssid), "%s", s_ssid);
        snprintf((char*)wc.sta.password, sizeof(wc.sta.password), "%s", s_pass);
    }
    wc.sta.threshold.authmode = s_pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    /* 省电：空闲默认 MIN_MODEM（每 DTIM 收 beacon/deauth）；有请求/ASR 时自动切至 NONE */
    wc.sta.pmf_cfg.capable  = true;
    wc.sta.pmf_cfg.required = false;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    apply_wifi_tx_power_cap();

    s_manual_disconnect = false;
    s_cur_ps = WIFI_PS_MIN_MODEM;
    esp_wifi_set_ps(s_cur_ps);

    s_inited = true;
    xSemaphoreTake(s_ps_mux, portMAX_DELAY);
    ps_evaluate_locked();
    xSemaphoreGive(s_ps_mux);

    ESP_LOGI(TAG, "网络栈已初始化（STA / 动态 Modem sleep / TX<=18dBm / 退避重连）");
    if (!s_ssid[0]) {
        snprintf(s_err, sizeof(s_err), "wifi 未配置");
    }
    return ESP_OK;
}

bool pico_net_is_connected(void) {
    if (!s_evt) return false;
    return (xEventGroupGetBits(s_evt) & BIT_GOT_IP) != 0;
}

bool pico_net_wait_connected(uint32_t timeout_ms) {
    if (pico_net_is_connected()) return true;
    if (!s_evt || !s_inited || !s_ssid[0] || s_manual_disconnect) return false;
    EventBits_t b = xEventGroupWaitBits(
        s_evt, BIT_GOT_IP, pdFALSE, pdTRUE, pdMS_TO_TICKS(timeout_ms));
    return (b & BIT_GOT_IP) != 0;
}

void pico_net_connect(void) {
    if (!s_inited || !s_ssid[0]) return;
    if (pico_net_is_connected()) return;
    s_manual_disconnect = false;
    cancel_reconnect();
    s_retry = 0;
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) {
        ESP_LOGW(TAG, "pico_net_connect 触发连接失败 (%s)，重新调度重连", esp_err_to_name(err));
        schedule_reconnect();
    }
}

void pico_net_disconnect(void) {
    if (!s_inited) return;
    s_manual_disconnect = true;
    s_consec_conn_fail = 0;
    cancel_reconnect();
    esp_wifi_disconnect();
    xEventGroupClearBits(s_evt, BIT_GOT_IP);
}

const char* pico_net_last_error(void) {
    if (!s_inited) return "网络栈未初始化";
    if (!s_ssid[0]) return "wifi 未配置";
    if (!pico_net_is_connected()) return s_err[0] ? s_err : "WiFi 未连接";
    return s_err[0] ? s_err : "未知网络错误";
}

static size_t format_aps_to_json(const wifi_ap_record_t* aps, uint16_t ap_num, char* out, size_t cap) {
    if (!out || cap < 16) return 0;
    size_t pos = (size_t)snprintf(out, cap, "{\"aps\":[");
    for (uint16_t i = 0; i < ap_num && pos + 80 < cap; i++) {
        if (aps[i].ssid[0] == '\0') continue;
        /* 简单过滤引号防 JSON 破损 */
        char safe_ssid[34];
        size_t w = 0;
        for (int k = 0; k < 32 && aps[i].ssid[k]; k++) {
            char c = (char)aps[i].ssid[k];
            if (c == '"' || c == '\\' || (unsigned char)c < 0x20) continue;
            safe_ssid[w++] = c;
        }
        safe_ssid[w] = '\0';
        int n = snprintf(out + pos, cap - pos,
                         "%s{\"ssid\":\"%s\",\"rssi\":%d,\"auth\":%d}",
                         (pos > 8) ? "," : "",
                         safe_ssid, (int)aps[i].rssi, (int)aps[i].authmode);
        if (n > 0) pos += (size_t)n;
    }
    if (pos + 3 < cap) {
        pos += (size_t)snprintf(out + pos, cap - pos, "]}");
    }
    return pos;
}

static size_t format_scan_records_json(char* out, size_t cap) {
    if (!out || cap < 16) return 0;
    uint16_t ap_num = 12;
    wifi_ap_record_t* aps = (wifi_ap_record_t*)heap_caps_malloc(
        ap_num * sizeof(wifi_ap_record_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!aps) aps = (wifi_ap_record_t*)malloc(ap_num * sizeof(wifi_ap_record_t));
    if (!aps) {
        return (size_t)snprintf(out, cap, "{\"aps\":[]}");
    }
    memset(aps, 0, ap_num * sizeof(wifi_ap_record_t));
    if (esp_wifi_scan_get_ap_records(&ap_num, aps) != ESP_OK) {
        ap_num = 0;
    }
    size_t n = format_aps_to_json(aps, ap_num, out, cap);
    free(aps);
    return n;
}

static bool select_best_wifi_from_aps(const wifi_ap_record_t* aps, uint16_t ap_num,
                                      pico_wifi_entry_t* out_entry, int8_t* out_rssi) {
    if (!aps || ap_num == 0 || !out_entry) return false;
    bool found = false;
    pico_wifi_entry_t best = {0};
    int8_t best_rssi = -127;
    wifi_list_lock();
    for (size_t i = 0; i < s_wifi_count; i++) {
        const pico_wifi_entry_t* cand = &s_wifi_list[i];
        if (!cand->ssid[0]) continue;
        for (uint16_t j = 0; j < ap_num; j++) {
            if (!aps[j].ssid[0]) continue;
            if (strcmp((const char*)aps[j].ssid, cand->ssid) == 0) {
                if (!found || cand->priority < best.priority ||
                    (cand->priority == best.priority && aps[j].rssi > best_rssi)) {
                    best = *cand;
                    best_rssi = aps[j].rssi;
                    found = true;
                }
            }
        }
    }
    wifi_list_unlock();
    if (found) {
        *out_entry = best;
        if (out_rssi) *out_rssi = best_rssi;
    }
    return found;
}

static void auto_connect_fallback_primary(void) {
    if (s_manual_disconnect || pico_net_is_connected()) return;
    wifi_list_lock();
    char fb_ssid[64], fb_pass[64];
    snprintf(fb_ssid, sizeof(fb_ssid), "%s", s_primary_ssid[0] ? s_primary_ssid : PICO_NET_DEFAULT_SSID);
    snprintf(fb_pass, sizeof(fb_pass), "%s", s_primary_ssid[0] ? s_primary_pass : "");
    bool diff = (strcmp(s_ssid, fb_ssid) != 0 || strcmp(s_pass, fb_pass) != 0);
    if (diff) set_active_ssid_pass(fb_ssid, fb_pass);
    wifi_list_unlock();
    if (diff) {
        apply_sta_config_and_connect();
    } else {
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) {
            schedule_reconnect();
        }
    }
}

static esp_err_t start_scan_internal(uint8_t mode) {
    if (!s_inited) return ESP_ERR_INVALID_STATE;
    if (s_scan_running) {
        s_scan_mode |= mode;
        return ESP_OK;
    }
    if (s_evt) xEventGroupClearBits(s_evt, BIT_SCAN_DONE);
    if ((mode & SCAN_MODE_USER) && s_scan_mux) {
        xSemaphoreTake(s_scan_mux, portMAX_DELAY);
        s_scan_ready = false;
        xSemaphoreGive(s_scan_mux);
    }
    cancel_reconnect();
    wifi_scan_config_t sc = {0};
    sc.show_hidden = false;
    sc.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    esp_err_t err = esp_wifi_scan_start(&sc, false);
    if (err == ESP_ERR_WIFI_STATE && !pico_net_is_connected()) {
        s_scan_pause_connect = true;
        esp_wifi_disconnect();
        err = esp_wifi_scan_start(&sc, false);
    }
    if (err == ESP_OK) {
        s_scan_mode = mode;
        s_scan_running = true;
        s_scan_start_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
        pico_net_ps_acquire(PICO_NET_PS_SCAN);
        return ESP_OK;
    }
    s_scan_pause_connect = false;
    return err;
}

size_t pico_net_scan_json(char* out, size_t cap) {
    if (!out || cap < 16) return 0;
    if (!s_inited) {
        return (size_t)snprintf(out, cap, "{\"aps\":[]}");
    }
    wifi_scan_config_t sc = {0};
    sc.show_hidden = false;
    sc.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    esp_wifi_scan_start(&sc, true);
    return format_scan_records_json(out, cap);
}

esp_err_t pico_net_scan_start_async(void) {
    if (!s_inited) {
        if (s_scan_mux) xSemaphoreTake(s_scan_mux, portMAX_DELAY);
        snprintf(s_scan_json, sizeof(s_scan_json), "{\"aps\":[]}");
        s_scan_ready = true;
        if (s_scan_mux) xSemaphoreGive(s_scan_mux);
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = start_scan_internal(SCAN_MODE_USER);
    if (err != ESP_OK) {
        if (s_scan_mux) xSemaphoreTake(s_scan_mux, portMAX_DELAY);
        snprintf(s_scan_json, sizeof(s_scan_json), "{\"aps\":[],\"err\":\"%s\"}", esp_err_to_name(err));
        s_scan_ready = true;
        if (s_scan_mux) xSemaphoreGive(s_scan_mux);
    }
    return err;
}

bool pico_net_scan_is_running(void) {
    return s_scan_running || s_auto_select_req;
}

void pico_net_scan_poll(void) {
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    if (s_auto_select_req && !s_scan_running) {
        bool force = s_auto_select_force;
        if ((s_ps_mask & PICO_NET_PS_A2DP) != 0) {
            s_auto_select_req = false;
            s_auto_select_force = false;
            if (!pico_net_is_connected() && !s_manual_disconnect && s_ssid[0]) {
                esp_wifi_connect();
            }
        } else if (!force && s_last_auto_scan_ms != 0 && (now_ms - s_last_auto_scan_ms) < 15000u) {
            s_auto_select_req = false;
            if (!pico_net_is_connected() && !s_manual_disconnect && s_ssid[0]) {
                esp_wifi_connect();
            }
        } else {
            s_auto_select_req = false;
            s_auto_select_force = false;
            s_last_auto_scan_ms = now_ms;
            if (start_scan_internal(SCAN_MODE_AUTO) != ESP_OK) {
                auto_connect_fallback_primary();
            }
        }
    }

    if (!s_scan_running) return;
    bool done = s_evt && ((xEventGroupGetBits(s_evt) & BIT_SCAN_DONE) != 0);
    if (!done && (now_ms - s_scan_start_ms) < 8000u) return;

    if (s_evt) xEventGroupClearBits(s_evt, BIT_SCAN_DONE);
    uint8_t mode = s_scan_mode;
    s_scan_mode = 0;
    s_scan_running = false;
    pico_net_ps_release(PICO_NET_PS_SCAN);
    bool resume_conn = s_scan_pause_connect;
    s_scan_pause_connect = false;

    uint16_t ap_num = 24;
    wifi_ap_record_t* aps = (wifi_ap_record_t*)heap_caps_malloc(
        ap_num * sizeof(wifi_ap_record_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!aps) aps = (wifi_ap_record_t*)malloc(ap_num * sizeof(wifi_ap_record_t));
    if (aps) {
        memset(aps, 0, ap_num * sizeof(wifi_ap_record_t));
    }
    if (done && aps) {
        if (esp_wifi_scan_get_ap_records(&ap_num, aps) != ESP_OK) ap_num = 0;
    } else {
        ap_num = 0;
        esp_wifi_scan_stop();
    }

    if (mode & SCAN_MODE_USER) {
        if (s_scan_mux) xSemaphoreTake(s_scan_mux, portMAX_DELAY);
        if (done && aps) {
            format_aps_to_json(aps, ap_num, s_scan_json, sizeof(s_scan_json));
        } else {
            snprintf(s_scan_json, sizeof(s_scan_json), "{\"aps\":[],\"err\":\"%s\"}",
                     done ? "no_mem" : "scan_timeout");
        }
        s_scan_ready = true;
        if (s_scan_mux) xSemaphoreGive(s_scan_mux);
    }

    if (mode & SCAN_MODE_AUTO) {
        pico_wifi_entry_t best = {0};
        int8_t best_rssi = -127;
        if (done && aps && select_best_wifi_from_aps(aps, ap_num, &best, &best_rssi)) {
            ESP_LOGI(TAG, "扫描择优选中 WiFi: SSID=%s (prio=%u, rssi=%d)",
                     best.ssid, (unsigned)best.priority, (int)best_rssi);
            if (!(pico_net_is_connected() && strcmp(s_ssid, best.ssid) == 0)) {
                wifi_list_lock();
                set_active_ssid_pass(best.ssid, best.pass);
                wifi_list_unlock();
                apply_sta_config_and_connect();
            }
        } else {
            ESP_LOGW(TAG, "扫描未命中已保存 WiFi，回退尝试主选 SSID=%s",
                     s_primary_ssid[0] ? s_primary_ssid : PICO_NET_DEFAULT_SSID);
            auto_connect_fallback_primary();
        }
    } else if (resume_conn && s_ssid[0] && !s_manual_disconnect && !pico_net_is_connected()) {
        s_retry = 0;
        esp_wifi_connect();
    }
    if (aps) free(aps);
}

bool pico_net_scan_pop_json(char* out, size_t cap, size_t* out_len) {
    if (out_len) *out_len = 0;
    if (!out || cap < 16 || !s_scan_mux) return false;
    bool got = false;
    xSemaphoreTake(s_scan_mux, portMAX_DELAY);
    if (s_scan_ready) {
        size_t n = strlen(s_scan_json);
        if (n >= cap) n = cap - 1;
        memcpy(out, s_scan_json, n);
        out[n] = '\0';
        if (out_len) *out_len = n;
        s_scan_ready = false;
        got = true;
    }
    xSemaphoreGive(s_scan_mux);
    return got;
}

/* ══════════════════════════════════════════════════════════════════════════
 * HTTPS POST
 * ══════════════════════════════════════════════════════════════════════════ */
typedef struct {
    char*  buf;
    size_t cap;
    size_t len;
} resp_ctx_t;

static esp_err_t http_evt(esp_http_client_event_t* e) {
    if (e->event_id == HTTP_EVENT_ON_DATA) {
        resp_ctx_t* c = (resp_ctx_t*)e->user_data;
        if (!c || !c->buf) return ESP_OK;
        size_t room = c->cap - 1 - c->len;
        size_t n = ((size_t)e->data_len < room) ? (size_t)e->data_len : room;
        if (n) {
            memcpy(c->buf + c->len, e->data, n);
            c->len += n;
            c->buf[c->len] = 0;
        }
    }
    return ESP_OK;
}

/* 极简 JSON 头解析：从 {"k":"v",...} 提取并 set_header。
 * 只支持字符串值 —— 够用且不引入依赖（S3 侧组装的 headers 都是字符串）。*/
static void apply_headers(esp_http_client_handle_t cli, const char* json) {
    if (!json) return;
    const char* p = json;
    while ((p = strchr(p, '"')) != NULL) {
        const char* k0 = p + 1;
        const char* k1 = strchr(k0, '"');
        if (!k1) break;
        const char* c = strchr(k1, ':');
        if (!c) break;
        const char* v0 = strchr(c, '"');
        if (!v0) break;
        const char* v1 = strchr(v0 + 1, '"');
        if (!v1) break;

        char key[64], val[256];
        size_t kn = (size_t)(k1 - k0); if (kn >= sizeof(key)) kn = sizeof(key) - 1;
        size_t vn = (size_t)(v1 - (v0 + 1)); if (vn >= sizeof(val)) vn = sizeof(val) - 1;
        memcpy(key, k0, kn); key[kn] = 0;
        memcpy(val, v0 + 1, vn); val[vn] = 0;
        esp_http_client_set_header(cli, key, val);
        p = v1 + 1;
    }
}

static bool is_transport_conn_fail(esp_err_t e, int le) {
    if (e == ESP_ERR_HTTP_CONNECT || e == ESP_ERR_HTTP_CONNECTING ||
        e == ESP_ERR_HTTP_EAGAIN || e == ESP_ERR_HTTP_CONNECTION_CLOSED ||
        e == ESP_ERR_TIMEOUT) {
        return true;
    }
    return (le == ETIMEDOUT || le == ECONNRESET || le == EHOSTUNREACH ||
            le == ENETUNREACH || le == ECONNABORTED || le == ENOTCONN);
}

int pico_net_https_request(const char* method, const char* url,
                           const char* headers_json,
                           const char* body,
                           char* out, size_t out_cap, size_t* out_len,
                           int timeout_ms) {
    if (out_len) *out_len = 0;
    if (out && out_cap) out[0] = 0;

    if (!url || (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0)) {
        snprintf(s_err, sizeof(s_err), "URL 非法（需 http/https 前缀）");
        return -2;
    }

    if (!pico_net_is_connected()) {
        snprintf(s_err, sizeof(s_err), "%s", pico_net_last_error());
        return -1;
    }
    s_err[0] = '\0';
    pico_net_ps_acquire(PICO_NET_PS_HTTPS);

    resp_ctx_t ctx = { out, out_cap, 0 };
    bool is_get = (method && (strcmp(method, "GET") == 0 || strcmp(method, "get") == 0));

    int eff_timeout = timeout_ms > 0 ? timeout_ms : 45000;
    if (strstr(url, "api.deepseek.com") != NULL && eff_timeout < 45000) {
        eff_timeout = 45000;
    }

    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.method = is_get ? HTTP_METHOD_GET : HTTP_METHOD_POST;
    cfg.event_handler = http_evt;
    cfg.user_data = &ctx;
    cfg.timeout_ms = eff_timeout;
    cfg.keep_alive_enable = false;
    cfg.max_redirection_count = 4;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 2048;

    esp_http_client_handle_t cli = esp_http_client_init(&cfg);
    if (!cli) {
        snprintf(s_err, sizeof(s_err), "http client 初始化失败");
        pico_net_ps_release(PICO_NET_PS_HTTPS);
        return -1;
    }

    esp_http_client_set_header(cli, "User-Agent", "CyberPet/1.0");
    if (!is_get) {
        esp_http_client_set_header(cli, "Content-Type", "application/json");
    }
    apply_headers(cli, headers_json);
    if (!is_get && body && body[0] != '\0') {
        esp_http_client_set_post_field(cli, body, (int)strlen(body));
    }

    esp_err_t e = esp_http_client_perform(cli);
    int status = 0;
    bool trigger_zombie_recovery = false;
    if (e == ESP_OK) {
        status = esp_http_client_get_status_code(cli);
        if (out_len) *out_len = ctx.len;
        if (status <= 0) {
            int le = esp_http_client_get_errno(cli);
            unsigned heap_all = (unsigned)esp_get_free_heap_size();
            unsigned heap_int = (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            snprintf(s_err, sizeof(s_err),
                     "HTTP status=%d errno=%d heap=%u int=%u",
                     status, le, heap_all, heap_int);
            ESP_LOGW(TAG, "%s", s_err);
            if (is_transport_conn_fail(ESP_OK, le)) {
                s_consec_conn_fail++;
                if (s_consec_conn_fail >= 2) {
                    trigger_zombie_recovery = true;
                    s_consec_conn_fail = 0;
                }
            }
        } else {
            s_consec_conn_fail = 0;
            if (status >= 400) {
                ESP_LOGW(TAG, "HTTPS %s -> status=%d len=%u", url, status, (unsigned)ctx.len);
            }
        }
    } else {
        int le = esp_http_client_get_errno(cli);
        unsigned heap_all = (unsigned)esp_get_free_heap_size();
        unsigned heap_int = (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        snprintf(s_err, sizeof(s_err),
                 "HTTP 失败: %s (err=0x%x errno=%d heap=%u int=%u)",
                 esp_err_to_name(e), (unsigned)e, le, heap_all, heap_int);
        ESP_LOGW(TAG, "%s", s_err);
        if (is_transport_conn_fail(e, le)) {
            s_consec_conn_fail++;
            if (s_consec_conn_fail >= 2) {
                trigger_zombie_recovery = true;
                s_consec_conn_fail = 0;
            }
        }
        status = -1;
    }
    esp_http_client_cleanup(cli);
    pico_net_ps_release(PICO_NET_PS_HTTPS);
    if (trigger_zombie_recovery && !s_manual_disconnect) {
        ESP_LOGW(TAG, "[NET] 连续连接失败，疑似假在线，主动 disconnect 重连");
        xEventGroupClearBits(s_evt, BIT_GOT_IP);
        esp_wifi_disconnect();
        schedule_reconnect();
    }
    return status;
}

int pico_net_https_post(const char* url, const char* headers_json,
                        const char* body,
                        char* out, size_t out_cap, size_t* out_len,
                        int timeout_ms) {
    return pico_net_https_request("POST", url, headers_json, body,
                                  out, out_cap, out_len, timeout_ms);
}

/* ══════════════════════════════════════════════════════════════════════════
 * 流式下载（MIG(ML-0141)）
 *
 * 用途：把"音乐/图片"这类 MB 级文件**边下边送**给 S3（S3 再落 TF 卡）。
 * 设计要点：
 *   1. 用 esp_http_client_open/perfom 的**流式读**接口，PICO 只持一个小缓冲，
 *      天然形成背压（S3 不来拉，PICO 就不读）⇒ 不会撑爆 PICO 的 RAM；
 *   2. 状态机放在 pico_net 内部（单实例）：`begin` 建连并抓头，`read` 逐块取，
 *      `abort` 兜底释放。任何异常路径都必须能回到 IDLE，避免连接泄漏；
 *   3. 与 https_post 共用 TLS 配置（挂根证书包）。
 * ══════════════════════════════════════════════════════════════════════════ */

typedef struct {
  esp_http_client_handle_t cli;
  bool     active;
  bool     eof;
  uint32_t total;
  uint32_t expect;
  int      http_status;
  int      last_err;      /* PICO_DL_* */
  int      timeout_ms;
} dl_ctx_t;

static dl_ctx_t s_dl = { NULL, false, false, 0, 0, 0, PICO_DL_IDLE, 30000 };

bool pico_net_dl_active(void) { return s_dl.active; }

int pico_net_dl_begin_ex(const char* url, const char* headers_json,
                         uint32_t expect_bytes, int timeout_ms) {
  /* 幂等：先清掉上一次 */
  if (s_dl.active) pico_net_dl_abort();

  if (!url || (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0)) {
    snprintf(s_err, sizeof(s_err), "URL 非法（需 http/https 前缀）");
    s_dl.last_err = PICO_DL_BADURL;
    return PICO_DL_BADURL;
  }
  if (!pico_net_is_connected()) {
    snprintf(s_err, sizeof(s_err), "WiFi 未连接（未配网或断开）");
    s_dl.last_err = PICO_DL_HTTP;
    return PICO_DL_HTTP;
  }

  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.method = HTTP_METHOD_GET;
  cfg.timeout_ms = timeout_ms > 0 ? timeout_ms : 30000;
  cfg.keep_alive_enable = false;
  cfg.max_redirection_count = 4;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;   /* 同 ML-0101：必须挂 CA */
  cfg.buffer_size = 2048;                          /* 小块流式，省 RAM */
  cfg.buffer_size_tx = 512;

  esp_http_client_handle_t cli = esp_http_client_init(&cfg);
  if (!cli) {
    snprintf(s_err, sizeof(s_err), "http client 初始化失败");
    s_dl.last_err = PICO_DL_HTTP;
    return PICO_DL_HTTP;
  }

  pico_net_ps_acquire(PICO_NET_PS_DL);
  esp_http_client_set_header(cli, "User-Agent", "CyberPet/1.0");
  if (headers_json && headers_json[0] != '\0') {
    apply_headers(cli, headers_json);
  }

  /* 流式建连并支持最多 3 次 301/302/303/307/308 重定向（例如 Pollinations/HuggingFace/CDN 跳转） */
  int64_t clen = 0;
  int status = 0;
  for (int redir = 0; redir <= 3; redir++) {
    esp_err_t e = esp_http_client_open(cli, 0);
    if (e != ESP_OK) {
      snprintf(s_err, sizeof(s_err), "连接失败: %s", esp_err_to_name(e));
      esp_http_client_cleanup(cli);
      pico_net_ps_release(PICO_NET_PS_DL);
      s_dl.last_err = PICO_DL_HTTP;
      return PICO_DL_HTTP;
    }
    clen = esp_http_client_fetch_headers(cli);
    status = esp_http_client_get_status_code(cli);
    if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) && redir < 3) {
      esp_http_client_set_redirection(cli);
      esp_http_client_close(cli);
      continue;
    }
    break;
  }

  if (status < 200 || status >= 300) {
    snprintf(s_err, sizeof(s_err), "HTTP %d（%lld 字节）", status, (long long)clen);
    ESP_LOGW(TAG, "%s", s_err);
    esp_http_client_close(cli);
    esp_http_client_cleanup(cli);
    pico_net_ps_release(PICO_NET_PS_DL);
    s_dl.last_err = PICO_DL_HTTP;
    s_dl.http_status = status;
    return PICO_DL_HTTP;
  }

  s_dl.cli = cli;
  s_dl.active = true;
  s_dl.eof = false;
  s_dl.total = 0;
  s_dl.expect = expect_bytes;
  s_dl.http_status = status;
  s_dl.last_err = PICO_DL_OK;
  s_dl.timeout_ms = cfg.timeout_ms;
  ESP_LOGI(TAG, "下载开始：%s（Content-Length=%lld，expect=%u）",
           url, (long long)clen, (unsigned)expect_bytes);
  return PICO_DL_OK;
}

int pico_net_dl_begin(const char* url, uint32_t expect_bytes, int timeout_ms) {
  return pico_net_dl_begin_ex(url, NULL, expect_bytes, timeout_ms);
}

int pico_net_dl_read(uint8_t* out, uint32_t want, uint32_t* got,
                     uint32_t* total_out, int* http_out) {
  if (got) *got = 0;
  if (total_out) *total_out = s_dl.total;
  if (http_out) *http_out = s_dl.http_status;

  if (!s_dl.active || !s_dl.cli) { s_dl.last_err = PICO_DL_IDLE; return PICO_DL_IDLE; }
  if (!out || want == 0) { s_dl.last_err = PICO_DL_HTTP; return PICO_DL_HTTP; }
  if (s_dl.eof) return PICO_DL_EOF;

  int n = esp_http_client_read(s_dl.cli, (char*)out, (int)want);
  if (n > 0) {
    s_dl.total += (uint32_t)n;
    if (got) *got = (uint32_t)n;
    if (total_out) *total_out = s_dl.total;
    s_dl.last_err = PICO_DL_OK;
    return PICO_DL_OK;
  }
  if (n == 0) {
    /* 读回 0：正常结束（分块/短读）*/
    s_dl.eof = true;
    if (total_out) *total_out = s_dl.total;
    s_dl.last_err = PICO_DL_EOF;
    pico_net_ps_release(PICO_NET_PS_DL);
    ESP_LOGI(TAG, "下载结束：累计 %u 字节（expect=%u）",
             (unsigned)s_dl.total, (unsigned)s_dl.expect);
    return PICO_DL_EOF;
  }
  /* n < 0：错误。区分超时与其它 */
  int le = esp_http_client_get_errno(s_dl.cli);
  s_dl.last_err = (le == 0) ? PICO_DL_TIMEOUT : PICO_DL_HTTP;
  snprintf(s_err, sizeof(s_err), "读取失败 n=%d errno=%d（累计 %u）",
           n, le, (unsigned)s_dl.total);
  ESP_LOGE(TAG, "%s", s_err);
  return s_dl.last_err;
}

void pico_net_dl_abort(void) {
  if (s_dl.cli) {
    esp_http_client_close(s_dl.cli);
    esp_http_client_cleanup(s_dl.cli);
    s_dl.cli = NULL;
  }
  if (s_dl.active) {
    ESP_LOGW(TAG, "下载中止：累计 %u 字节", (unsigned)s_dl.total);
  }
  s_dl.active = false;
  s_dl.eof = false;
  s_dl.last_err = PICO_DL_IDLE;
  pico_net_ps_release(PICO_NET_PS_DL);
}

bool pico_net_time_valid(int64_t* out_unix_sec) {
  time_t now = time(NULL);
  if (now <= 1700000000) return false;
  if (out_unix_sec) *out_unix_sec = (int64_t)now;
  return true;
}
