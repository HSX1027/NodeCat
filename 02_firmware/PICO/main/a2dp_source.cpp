/**
 * @file a2dp_source.cpp
 * @brief PICO A2DP 音频源实现（ESP-IDF · Bluedroid）：
 *        CoD 过滤扫描列表、指定连接、NVS 记忆耳机、片上 44.1kHz《欢乐颂》合成提示音
 */

#include "a2dp_source.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "cpet_compat.h"

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_bt_device.h"
#include "esp_gap_bt_api.h"
#include "esp_a2dp_api.h"
#include "nvs.h"
#include "gateway.h"
#include "pico_net.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char* TAG = "A2DP";

/* ── 加固环形缓冲（锁保护 + PSRAM优先 + 4B对齐 + 10ms淡入）── */
#define A2DP_PSRAM_RING_SIZE   (256u * 1024u)
#define A2DP_PREFILL_PSRAM     (32u * 1024u)
#define A2DP_PREFILL_INTERNAL  (4u * 1024u)
#define A2DP_FADE_SAMPLES      441u   /* 10 ms @ 44.1 kHz */

static SemaphoreHandle_t s_ring_lock = NULL;
static uint8_t*          s_ring_buf  = NULL;
static uint32_t          s_ring_size = 0;
static uint32_t          s_prefill   = A2DP_PREFILL_INTERNAL;
static volatile uint32_t s_wr        = 0;
static volatile uint32_t s_rd        = 0;
static volatile uint32_t s_drops     = 0;
static volatile uint32_t s_underruns = 0;
static volatile uint32_t s_ring_fix  = 0;
static bool              s_started   = false;
static uint32_t          s_fade      = A2DP_FADE_SAMPLES;

static volatile int64_t  s_last_audio_ms      = 0;
static volatile int64_t  s_last_resume_try_ms = 0;
static volatile bool     s_media_suspended    = false;
static volatile bool     s_media_suspend_req = false;
static volatile bool     s_media_resume_req  = false;

static inline int64_t bt_now_ms(void) {
    return esp_timer_get_time() / 1000LL;
}

static void bt_set_scan_quiet(void) {
    (void)esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
}

static void ring_init_once(void) {
    if (s_ring_buf) return;
    if (!s_ring_lock) {
        s_ring_lock = xSemaphoreCreateMutex();
    }
    uint8_t* p = (uint8_t*)heap_caps_malloc(A2DP_PSRAM_RING_SIZE, MALLOC_CAP_SPIRAM);
    if (p) {
        s_ring_size = A2DP_PSRAM_RING_SIZE;
        s_prefill   = A2DP_PREFILL_PSRAM;
        ESP_LOGI(TAG, "A2DP 环缓已分配 %u B (PSRAM)", (unsigned)s_ring_size);
    } else {
        p = (uint8_t*)heap_caps_malloc(A2DP_RING_SIZE, MALLOC_CAP_8BIT);
        if (!p) {
            ESP_LOGE(TAG, "❌ A2DP 环缓分配失败 (%u B)", (unsigned)A2DP_RING_SIZE);
            return;
        }
        s_ring_size = A2DP_RING_SIZE;
        s_prefill   = A2DP_PREFILL_INTERNAL;
        ESP_LOGW(TAG, "PSRAM 不可用，降级为内部 RAM 环缓 %u B", (unsigned)s_ring_size);
    }
    memset(p, 0, s_ring_size);
    s_ring_buf = p;
    s_wr = s_rd = 0;
    s_started = false;
    s_fade = 0;
}

static void ring_reset_gate(void) {
    if (s_ring_lock) xSemaphoreTake(s_ring_lock, portMAX_DELAY);
    s_wr = s_rd = 0;
    s_started = false;
    s_fade = 0;
    if (s_ring_lock) xSemaphoreGive(s_ring_lock);
}

static uint32_t ring_used_unlocked(void) {
    if (!s_ring_buf || s_ring_size == 0) return 0;
    uint32_t used = s_wr - s_rd;
    if (used > s_ring_size) used = s_ring_size;
    return used;
}

size_t a2dp_source_write(const uint8_t* pcm, size_t len) {
    if (!pcm || len == 0 || !s_ring_buf || s_ring_size == 0) return 0;
    if (s_ring_lock) xSemaphoreTake(s_ring_lock, portMAX_DELAY);

    uint32_t used = s_wr - s_rd;
    if (used > s_ring_size) {
        s_wr = s_rd = 0;
        used = 0;
        s_ring_fix++;
    }
    uint32_t space = s_ring_size - used;
    uint32_t n = (uint32_t)len;
    if (n > space) {
        s_drops++;
        n = space & ~3u;
        if (n == 0) {
            if (s_ring_lock) xSemaphoreGive(s_ring_lock);
            return 0;
        }
    }
    uint32_t wr = s_wr % s_ring_size;
    uint32_t first = s_ring_size - wr;
    if (first > n) first = n;
    memcpy(s_ring_buf + wr, pcm, first);
    if (n > first) memcpy(s_ring_buf, pcm + first, n - first);
    s_wr += n;
    s_last_audio_ms = bt_now_ms();
    if (s_media_suspended || s_media_suspend_req) {
        s_media_resume_req = true;
        gateway_wake_loop();
    }

    if (s_ring_lock) xSemaphoreGive(s_ring_lock);
    return n;
}

size_t a2dp_source_read(uint8_t* dst, size_t len) {
    if (!dst || len == 0) return 0;
    if (!s_ring_buf || s_ring_size == 0) {
        memset(dst, 0, len);
        return 0;
    }
    if (s_ring_lock) xSemaphoreTake(s_ring_lock, portMAX_DELAY);

    uint32_t used = s_wr - s_rd;
    if (used > s_ring_size) {
        s_wr = s_rd = 0;
        used = 0;
        s_ring_fix++;
    }
    if (!s_started) {
        if (used >= s_prefill) {
            s_started = true;
            s_fade = 0;
        } else {
            memset(dst, 0, len);
            if (s_ring_lock) xSemaphoreGive(s_ring_lock);
            return 0;
        }
    }

    uint32_t want = (uint32_t)len;
    uint32_t n = (used < want) ? used : want;
    n &= ~3u;
    uint32_t rd = s_rd % s_ring_size;
    uint32_t first = s_ring_size - rd;
    if (first > n) first = n;
    memcpy(dst, s_ring_buf + rd, first);
    if (n > first) memcpy(dst + first, s_ring_buf, n - first);
    s_rd += n;
    if (n > 0) s_last_audio_ms = bt_now_ms();

    if (s_fade < A2DP_FADE_SAMPLES && n >= 4u) {
        int16_t* s = (int16_t*)dst;
        uint32_t frames = n / 4u;
        for (uint32_t i = 0; i < frames && s_fade < A2DP_FADE_SAMPLES; i++, s_fade++) {
            int32_t g = (int32_t)((s_fade * 256u) / A2DP_FADE_SAMPLES);
            s[2u * i]      = (int16_t)((s[2u * i] * g) / 256);
            s[2u * i + 1u] = (int16_t)((s[2u * i + 1u] * g) / 256);
        }
    }

    if (n < want) {
        memset(dst + n, 0, want - n);
        s_underruns++;
        s_fade = 0;
    }
    if (s_ring_lock) xSemaphoreGive(s_ring_lock);
    return n;
}

uint8_t a2dp_source_fill_pct(void) {
    if (!s_ring_buf || s_ring_size == 0) return 0;
    return (uint8_t)((uint64_t)ring_used_unlocked() * 100u / s_ring_size);
}

size_t a2dp_source_free(void) {
    if (!s_ring_buf || s_ring_size == 0) return 0;
    return s_ring_size - ring_used_unlocked();
}

/* ══════════════════════════════════════════════════════════════════════════
 * 片上 44.1kHz《欢乐颂》提示音合成器（1024 点查表，零 sinf / 零 malloc / 零阻塞）
 * ══════════════════════════════════════════════════════════════════════════ */
#define BT_SINE_BITS       10u
#define BT_SINE_SIZE       (1u << BT_SINE_BITS)
#define CHIME_LEAD_SAMPLES 13230u /* 300ms 前导静音，防耳机首音吞字 */
#define CHIME_UNIT_SAMPLES 5733u  /* 130ms/半拍 @ 44.1kHz */
#define CHIME_ATTACK_SMP   441u   /* 10ms 淡入 */
#define CHIME_RELEASE_SMP  1543u  /* 35ms 淡出 */

typedef struct { uint16_t freq_hz; uint8_t units; } chime_note_t;
static const chime_note_t s_ode_notes[] = {
    {330, 2}, {330, 2}, {349, 2}, {392, 2},
    {392, 2}, {349, 2}, {330, 2}, {294, 2},
    {262, 2}, {262, 2}, {294, 2}, {330, 2},
    {330, 3}, {294, 1}, {294, 4},
};
#define ODE_NOTE_COUNT ((uint8_t)(sizeof(s_ode_notes) / sizeof(s_ode_notes[0])))

static int16_t           s_sine[BT_SINE_SIZE];
static bool              s_sine_ready    = false;
static volatile bool     s_chime_enabled = true;
static volatile bool     s_chime_pending = false;
static volatile bool     s_chime_active  = false;
static uint32_t          s_chime_lead    = 0;
static uint8_t           s_chime_idx     = 0;
static uint32_t          s_chime_pos     = 0;
static uint32_t          s_chime_len     = 0;
static uint32_t          s_chime_phase   = 0;
static uint32_t          s_chime_step    = 0;

static void chime_init_sine(void) {
    if (s_sine_ready) return;
    for (uint32_t i = 0; i < BT_SINE_SIZE; ++i) {
        /* 27% 满幅 (~8800)，柔和清亮不刺耳 */
        s_sine[i] = (int16_t)(8800.0f * sinf(2.0f * 3.14159265f * (float)i / (float)BT_SINE_SIZE));
    }
    s_sine_ready = true;
}

static void chime_load_note(uint8_t idx) {
    s_chime_idx = idx;
    s_chime_pos = 0;
    if (idx >= ODE_NOTE_COUNT) {
        s_chime_active = false;
        return;
    }
    s_chime_len = (uint32_t)s_ode_notes[idx].units * CHIME_UNIT_SAMPLES;
    s_chime_step = (uint32_t)(((uint64_t)s_ode_notes[idx].freq_hz << 32) / A2DP_SAMPLE_RATE);
}

static void chime_begin_playback(void) {
    chime_init_sine();
    s_chime_lead = CHIME_LEAD_SAMPLES;
    s_chime_phase = 0;
    chime_load_note(0);
    s_chime_active = true;
    s_last_audio_ms = bt_now_ms();
}

static void chime_render_block(int16_t* dst, uint32_t frames) {
    if (s_chime_active) s_last_audio_ms = bt_now_ms();
    for (uint32_t i = 0; i < frames; ++i) {
        if (!s_chime_active) {
            dst[2u * i] = 0;
            dst[2u * i + 1u] = 0;
            continue;
        }
        if (s_chime_lead > 0u) {
            s_chime_lead--;
            dst[2u * i] = 0;
            dst[2u * i + 1u] = 0;
            continue;
        }
        if (s_chime_pos >= s_chime_len) {
            chime_load_note((uint8_t)(s_chime_idx + 1u));
            if (!s_chime_active) {
                dst[2u * i] = 0;
                dst[2u * i + 1u] = 0;
                continue;
            }
        }
        int32_t env = 256;
        if (s_chime_pos < CHIME_ATTACK_SMP) {
            env = (int32_t)((s_chime_pos * 256u) / CHIME_ATTACK_SMP);
        } else {
            uint32_t rem = s_chime_len - s_chime_pos;
            if (rem < CHIME_RELEASE_SMP) {
                env = (int32_t)((rem * 256u) / CHIME_RELEASE_SMP);
            }
        }
        int16_t raw = s_sine[(s_chime_phase >> 22) & (BT_SINE_SIZE - 1u)];
        int16_t smp = (int16_t)(((int32_t)raw * env) >> 8);
        dst[2u * i]      = smp;
        dst[2u * i + 1u] = smp;
        s_chime_phase += s_chime_step;
        s_chime_pos++;
    }
}

/* ══════════════════════════════════════════════════════════════════════════
 * 设备扫描列表、NVS 记忆配对与真实 Bluedroid 状态机
 * ══════════════════════════════════════════════════════════════════════════ */
#define BT_SCAN_LIST_MAX 8u
#define BT_NVS_NS        "cpet_net"

enum {
    BT_ST_IDLE       = 0,
    BT_ST_SCANNING   = 1,
    BT_ST_CONNECTING = 2,
    BT_ST_CONNECTED  = 3,
};

typedef struct {
    uint8_t bda[ESP_BD_ADDR_LEN];
    char    name[32];
    int8_t  rssi;
} bt_scan_item_t;

static portMUX_TYPE     s_bt_mux       = portMUX_INITIALIZER_UNLOCKED;
static volatile uint8_t s_bt_state     = BT_ST_IDLE;
static volatile bool    s_bt_scanning  = false;
static volatile bool    s_connected    = false;
static volatile bool    s_streaming    = false;
static volatile bool    s_stack_ready  = false;
static esp_bd_addr_t    s_peer              = {0};
static bool             s_peer_valid        = false;
static char             s_peer_name[32]     = {0};
static esp_bd_addr_t    s_saved_peer        = {0};
static bool             s_saved_peer_valid  = false;
static char             s_saved_peer_name[32] = {0};
static bt_scan_item_t   s_scan_list[BT_SCAN_LIST_MAX];
static uint8_t          s_scan_count   = 0;

static void nvs_load_bt_prefs(bool* out_has_bda) {
    if (out_has_bda) *out_has_bda = false;
    nvs_handle_t h;
    if (nvs_open(BT_NVS_NS, NVS_READONLY, &h) != ESP_OK) return;

    uint8_t chime_u8 = 1;
    if (nvs_get_u8(h, "bt_chime", &chime_u8) == ESP_OK) {
        s_chime_enabled = (chime_u8 != 0);
    }
    size_t blen = ESP_BD_ADDR_LEN;
    uint8_t bda[ESP_BD_ADDR_LEN] = {0};
    if (nvs_get_blob(h, "bt_bda", bda, &blen) == ESP_OK && blen == ESP_BD_ADDR_LEN) {
        portENTER_CRITICAL(&s_bt_mux);
        memcpy(s_peer, bda, ESP_BD_ADDR_LEN);
        s_peer_valid = true;
        memcpy(s_saved_peer, bda, ESP_BD_ADDR_LEN);
        s_saved_peer_valid = true;
        portEXIT_CRITICAL(&s_bt_mux);
        if (out_has_bda) *out_has_bda = true;
    }
    size_t nlen = sizeof(s_peer_name);
    char nbuf[32] = {0};
    if (nvs_get_str(h, "bt_name", nbuf, &nlen) == ESP_OK && nbuf[0]) {
        portENTER_CRITICAL(&s_bt_mux);
        snprintf(s_peer_name, sizeof(s_peer_name), "%s", nbuf);
        snprintf(s_saved_peer_name, sizeof(s_saved_peer_name), "%s", nbuf);
        portEXIT_CRITICAL(&s_bt_mux);
    }
    nvs_close(h);
}

static void nvs_save_bt_peer(const uint8_t bda[6], const char* name) {
    portENTER_CRITICAL(&s_bt_mux);
    memcpy(s_saved_peer, bda, ESP_BD_ADDR_LEN);
    s_saved_peer_valid = true;
    if (name && name[0]) {
        snprintf(s_saved_peer_name, sizeof(s_saved_peer_name), "%s", name);
    }
    portEXIT_CRITICAL(&s_bt_mux);
    nvs_handle_t h;
    if (nvs_open(BT_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    (void)nvs_set_blob(h, "bt_bda", bda, ESP_BD_ADDR_LEN);
    if (name && name[0]) {
        (void)nvs_set_str(h, "bt_name", name);
    }
    (void)nvs_commit(h);
    nvs_close(h);
}

static void nvs_save_bt_chime(bool en) {
    nvs_handle_t h;
    if (nvs_open(BT_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    (void)nvs_set_u8(h, "bt_chime", en ? 1u : 0u);
    (void)nvs_commit(h);
    nvs_close(h);
}

static void sanitize_bt_name(const char* src, size_t len, char* dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src || len == 0) return;
    size_t w = 0;
    for (size_t i = 0; i < len && src[i] != '\0' && w + 1 < cap; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x20u || c == 0x7Fu || c == '"' || c == '\\') continue;
        dst[w++] = (char)c;
    }
    dst[w] = '\0';
}

static void scan_list_upsert(const uint8_t bda[6], const char* name, int8_t rssi) {
    portENTER_CRITICAL(&s_bt_mux);
    for (uint8_t i = 0; i < s_scan_count; ++i) {
        if (memcmp(s_scan_list[i].bda, bda, ESP_BD_ADDR_LEN) == 0) {
            if (name && name[0]) {
                snprintf(s_scan_list[i].name, sizeof(s_scan_list[i].name), "%s", name);
            }
            if (rssi != 0) s_scan_list[i].rssi = rssi;
            portEXIT_CRITICAL(&s_bt_mux);
            return;
        }
    }
    int slot = -1;
    if (s_scan_count < BT_SCAN_LIST_MAX) {
        slot = s_scan_count++;
    } else {
        int worst_idx = 0;
        for (uint8_t i = 1; i < BT_SCAN_LIST_MAX; ++i) {
            if (s_scan_list[i].rssi < s_scan_list[worst_idx].rssi) worst_idx = i;
        }
        if (rssi > s_scan_list[worst_idx].rssi) slot = worst_idx;
    }
    if (slot >= 0) {
        memcpy(s_scan_list[slot].bda, bda, ESP_BD_ADDR_LEN);
        s_scan_list[slot].rssi = rssi ? rssi : -75;
        if (name && name[0]) {
            snprintf(s_scan_list[slot].name, sizeof(s_scan_list[slot].name), "%s", name);
        } else {
            snprintf(s_scan_list[slot].name, sizeof(s_scan_list[slot].name),
                     "BT-%02X%02X", bda[4], bda[5]);
        }
    }
    portEXIT_CRITICAL(&s_bt_mux);
}

static int32_t a2d_data_cb(uint8_t* buf, int32_t len) {
    if (len <= 0 || !buf) return 0;
    if (s_chime_active) {
        uint32_t frames = (uint32_t)len / 4u;
        chime_render_block((int16_t*)buf, frames);
        uint32_t rem = (uint32_t)len - frames * 4u;
        if (rem > 0u) memset(buf + frames * 4u, 0, rem);
        return len;
    }
    (void)a2dp_source_read(buf, (size_t)len);
    return len;
}

static void a2d_evt_cb(esp_a2d_cb_event_t event, esp_a2d_cb_param_t* param) {
    switch (event) {
    case ESP_A2D_CONNECTION_STATE_EVT:
        if (param->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
            s_connected = true;
            s_bt_state = BT_ST_CONNECTED;
            ring_reset_gate();

            /* 更新当前耳机名（优先已有扫描表命中名） */
            portENTER_CRITICAL(&s_bt_mux);
            memcpy(s_peer, param->conn_stat.remote_bda, ESP_BD_ADDR_LEN);
            s_peer_valid = true;
            for (uint8_t i = 0; i < s_scan_count; ++i) {
                if (memcmp(s_scan_list[i].bda, s_peer, ESP_BD_ADDR_LEN) == 0 && s_scan_list[i].name[0]) {
                    snprintf(s_peer_name, sizeof(s_peer_name), "%s", s_scan_list[i].name);
                    break;
                }
            }
            if (!s_peer_name[0]) {
                snprintf(s_peer_name, sizeof(s_peer_name),
                         "耳机-%02X%02X", s_peer[4], s_peer[5]);
            }
            portEXIT_CRITICAL(&s_bt_mux);

            nvs_save_bt_peer(s_peer, s_peer_name);
            (void)esp_bt_gap_read_remote_name(s_peer);

            if (s_chime_enabled) {
                s_chime_pending = true;
            }
            s_last_audio_ms = bt_now_ms();
            s_media_suspended = false;
            s_media_suspend_req = false;
            s_media_resume_req = false;
            bt_set_scan_quiet();
            ESP_LOGI(TAG, "已连接耳机 [%s]；检查媒体通道就绪", s_peer_name);
            esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY);
        } else if (param->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
            s_connected = false;
            s_streaming = false;
            s_chime_active = false;
            s_chime_pending = false;
            s_media_suspended = false;
            s_media_suspend_req = false;
            s_media_resume_req = false;
            s_bt_state = s_bt_scanning ? BT_ST_SCANNING : BT_ST_IDLE;
            ring_reset_gate();
            pico_net_ps_release(PICO_NET_PS_A2DP);
            if (!s_bt_scanning) bt_set_scan_quiet();
            ESP_LOGW(TAG, "耳机已断开");
        } else if (param->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTING) {
            s_bt_state = BT_ST_CONNECTING;
        }
        break;

    case ESP_A2D_AUDIO_STATE_EVT:
        if (param->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED) {
            s_streaming = true;
            s_media_suspended = false;
            s_media_suspend_req = false;
            s_last_audio_ms = bt_now_ms();
            pico_net_ps_acquire(PICO_NET_PS_A2DP);
            if (s_chime_pending) {
                s_chime_pending = false;
                chime_begin_playback();
                ESP_LOGI(TAG, "♪ 播放蓝牙连机《欢乐颂》提示音");
            }
        } else if (param->audio_stat.state == ESP_A2D_AUDIO_STATE_STOPPED ||
                   param->audio_stat.state == ESP_A2D_AUDIO_STATE_REMOTE_SUSPEND) {
            s_streaming = false;
            s_media_suspended = true;
            s_media_suspend_req = false;
            s_chime_active = false;
            if (!s_media_resume_req) {
                ring_reset_gate();
            } else {
                gateway_wake_loop();
            }
            pico_net_ps_release(PICO_NET_PS_A2DP);
        }
        ESP_LOGI(TAG, "音频流状态 -> %d (streaming=%d)", param->audio_stat.state, s_streaming);
        break;

    case ESP_A2D_MEDIA_CTRL_ACK_EVT:
        if (param->media_ctrl_stat.cmd == ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY &&
            param->media_ctrl_stat.status == ESP_A2D_MEDIA_CTRL_ACK_SUCCESS) {
            esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_START);
            ESP_LOGI(TAG, "媒体通道已 START，开始推流");
        } else if (param->media_ctrl_stat.cmd == ESP_A2D_MEDIA_CTRL_START &&
                   param->media_ctrl_stat.status == ESP_A2D_MEDIA_CTRL_ACK_SUCCESS) {
            s_media_suspended = false;
            s_media_resume_req = false;
            s_last_audio_ms = bt_now_ms();
        } else if (param->media_ctrl_stat.cmd == ESP_A2D_MEDIA_CTRL_SUSPEND) {
            s_media_suspend_req = false;
            if (param->media_ctrl_stat.status == ESP_A2D_MEDIA_CTRL_ACK_SUCCESS) {
                s_streaming = false;
                s_media_suspended = true;
                pico_net_ps_release(PICO_NET_PS_A2DP);
                if (s_media_resume_req) gateway_wake_loop();
                ESP_LOGI(TAG, "A2DP 媒体已 SUSPEND（停止静音推流，等待 Bluedroid 空闲进 Sniff）");
            }
        }
        break;

    default:
        break;
    }
}

static void a2d_gap_cb(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t* param) {
    if (event == ESP_BT_GAP_DISC_RES_EVT) {
        uint32_t cod = 0;
        bool has_cod = false;
        int8_t rssi = -70;
        char name_buf[32] = {0};

        for (int i = 0; i < param->disc_res.num_prop; ++i) {
            esp_bt_gap_dev_prop_t* p = &param->disc_res.prop[i];
            if (p->type == ESP_BT_GAP_DEV_PROP_COD && p->len >= 4) {
                cod = *(const uint32_t*)p->val;
                has_cod = true;
            } else if (p->type == ESP_BT_GAP_DEV_PROP_RSSI && p->len >= 1) {
                rssi = *(const int8_t*)p->val;
            } else if (p->type == ESP_BT_GAP_DEV_PROP_BDNAME && p->val && p->len > 0) {
                sanitize_bt_name((const char*)p->val, (size_t)p->len, name_buf, sizeof(name_buf));
            } else if (p->type == ESP_BT_GAP_DEV_PROP_EIR && p->val && !name_buf[0]) {
                uint8_t nlen = 0;
                uint8_t* en = esp_bt_gap_resolve_eir_data((uint8_t*)p->val,
                                                          ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME, &nlen);
                if (!en || nlen == 0) {
                    en = esp_bt_gap_resolve_eir_data((uint8_t*)p->val,
                                                     ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME, &nlen);
                }
                if (en && nlen > 0) {
                    sanitize_bt_name((const char*)en, (size_t)nlen, name_buf, sizeof(name_buf));
                }
            }
        }

        const bool is_audio_cod = has_cod &&
            (((cod & 0x00240000u) != 0u) || (((cod >> 8) & 0x1Fu) == 0x04u));
        if (is_audio_cod || name_buf[0] != '\0') {
            scan_list_upsert(param->disc_res.bda, name_buf, rssi);
        }
    } else if (event == ESP_BT_GAP_DISC_STATE_CHANGED_EVT) {
        s_bt_scanning = (param->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STARTED);
        if (!s_bt_scanning && !s_connected && s_bt_state == BT_ST_SCANNING) {
            s_bt_state = BT_ST_IDLE;
        }
        if (!s_bt_scanning && s_bt_state != BT_ST_CONNECTING) {
            bt_set_scan_quiet();
        }
        ESP_LOGI(TAG, "蓝牙发现状态 -> %s (候选 %u)",
                 s_bt_scanning ? "SCANNING" : "STOPPED", (unsigned)s_scan_count);
    } else if (event == ESP_BT_GAP_READ_REMOTE_NAME_EVT) {
        if (param->read_rmt_name.stat == ESP_BT_STATUS_SUCCESS) {
            char rname[32] = {0};
            sanitize_bt_name((const char*)param->read_rmt_name.rmt_name,
                             ESP_BT_GAP_MAX_BDNAME_LEN, rname, sizeof(rname));
            if (rname[0]) {
                portENTER_CRITICAL(&s_bt_mux);
                snprintf(s_peer_name, sizeof(s_peer_name), "%s", rname);
                portEXIT_CRITICAL(&s_bt_mux);
                if (s_peer_valid) nvs_save_bt_peer(s_peer, s_peer_name);
            }
        }
    } else if (event == ESP_BT_GAP_PIN_REQ_EVT) {
        esp_bt_pin_code_t pin = { '0', '0', '0', '0' };
        esp_bt_gap_pin_reply(param->pin_req.bda, true, 4, pin);
    } else if (event == ESP_BT_GAP_CFM_REQ_EVT) {
        esp_bt_gap_ssp_confirm_reply(param->cfm_req.bda, true);
    } else if (event == ESP_BT_GAP_MODE_CHG_EVT) {
        const char* mstr = "OTHER";
        if (param->mode_chg.mode == ESP_BT_PM_MD_ACTIVE) mstr = "ACTIVE";
        else if (param->mode_chg.mode == ESP_BT_PM_MD_HOLD) mstr = "HOLD";
        else if (param->mode_chg.mode == ESP_BT_PM_MD_SNIFF) mstr = "SNIFF";
        else if (param->mode_chg.mode == ESP_BT_PM_MD_PARK) mstr = "PARK";
        ESP_LOGI(TAG, "BT 链路功耗模式 -> %s (mode=%d, interval=%u slots ≈ %.1fms)",
                 mstr, (int)param->mode_chg.mode, (unsigned)param->mode_chg.interval,
                 (double)param->mode_chg.interval * 0.625);
    }
}

bool a2dp_source_begin(void) {
    esp_err_t e;

    ring_init_once();
    chime_init_sine();

    esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    e = esp_bt_controller_init(&cfg);
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "❌ 控制器 init 失败：%s (%d)", esp_err_to_name(e), (int)e);
        return false;
    }
    e = esp_bt_controller_enable((esp_bt_mode_t)cfg.mode);
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "❌ 控制器 enable 失败：%s (%d)", esp_err_to_name(e), (int)e);
        return false;
    }
    {
        esp_err_t tp_err = esp_bredr_tx_power_set(ESP_PWR_LVL_N3, ESP_PWR_LVL_P3);
        esp_power_level_t tp_min = ESP_PWR_LVL_N12, tp_max = ESP_PWR_LVL_N12;
        (void)esp_bredr_tx_power_get(&tp_min, &tp_max);
        ESP_LOGI(TAG, "BT BR/EDR TX 功率范围=[%d, %d] (%s)",
                 (int)tp_min, (int)tp_max, esp_err_to_name(tp_err));
    }
    e = esp_bluedroid_init();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "❌ bluedroid init 失败：%s (%d)", esp_err_to_name(e), (int)e);
        return false;
    }
    e = esp_bluedroid_enable();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "❌ bluedroid enable 失败：%s (%d)", esp_err_to_name(e), (int)e);
        return false;
    }

    if ((e = esp_bt_gap_register_callback(a2d_gap_cb)) != ESP_OK) return false;
    if ((e = esp_a2d_register_callback(a2d_evt_cb)) != ESP_OK) return false;
    if ((e = esp_a2d_source_init()) != ESP_OK) return false;
    if ((e = esp_a2d_source_register_data_callback(a2d_data_cb)) != ESP_OK) return false;

    esp_bt_gap_set_device_name("CyberPet");
    bt_set_scan_quiet();
    s_stack_ready = true;

    bool has_saved_bda = false;
    nvs_load_bt_prefs(&has_saved_bda);

    ESP_LOGI(TAG, "A2DP Source 就绪（%dHz/%dch/%dbit，环缓 %u B，提示音=%s）",
             A2DP_SAMPLE_RATE, A2DP_CHANNELS, A2DP_BITS,
             (unsigned)s_ring_size, s_chime_enabled ? "ON" : "OFF");

    if (has_saved_bda) {
        ESP_LOGI(TAG, "尝试回连记忆耳机 " ESP_BD_ADDR_STR " (%s)",
                 ESP_BD_ADDR_HEX(s_peer), s_peer_name[0] ? s_peer_name : "未命名");
        s_bt_state = BT_ST_CONNECTING;
        (void)esp_a2d_source_connect(s_peer);
    } else {
        s_bt_state = BT_ST_IDLE;
        ESP_LOGI(TAG, "无历史配对耳机，保持空闲等待用户扫描选择");
    }
    return true;
}

bool    a2dp_source_connected(void) { return s_connected; }
bool    a2dp_source_streaming(void) { return s_streaming; }
bool    a2dp_source_scanning(void)  { return s_bt_scanning; }
uint8_t a2dp_source_state(void)     { return s_bt_state; }

bool a2dp_source_start_scan(void) {
    if (!s_stack_ready) return false;
    if (s_bt_scanning) return true;
    if (s_bt_state == BT_ST_CONNECTING && !s_connected) {
        (void)esp_a2d_source_disconnect(s_peer);
        s_bt_state = BT_ST_IDLE;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    (void)esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
    portENTER_CRITICAL(&s_bt_mux);
    s_scan_count = 0;
    memset(s_scan_list, 0, sizeof(s_scan_list));
    portEXIT_CRITICAL(&s_bt_mux);
    if (!s_connected) s_bt_state = BT_ST_SCANNING;
    /* 11 * 1.28s = 14.08s (~14s 扫描窗口，兼容 WiFi/BT 共存调度) */
    esp_err_t e = esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 11, 0);
    if (e != ESP_OK) {
        if (!s_connected) s_bt_state = BT_ST_IDLE;
        bt_set_scan_quiet();
        return false;
    }
    s_bt_scanning = true;
    return true;
}

bool a2dp_source_connect_bda(const uint8_t bda[6], const char* opt_name) {
    if (!s_stack_ready || !bda) return false;
    if (s_bt_scanning) {
        (void)esp_bt_gap_cancel_discovery();
        s_bt_scanning = false;
    }
    if (s_connected) {
        (void)esp_a2d_source_disconnect(s_peer);
    }
    portENTER_CRITICAL(&s_bt_mux);
    memcpy(s_peer, bda, ESP_BD_ADDR_LEN);
    s_peer_valid = true;
    s_peer_name[0] = '\0';
    if (opt_name && opt_name[0]) {
        sanitize_bt_name(opt_name, strlen(opt_name), s_peer_name, sizeof(s_peer_name));
    } else {
        for (uint8_t i = 0; i < s_scan_count; ++i) {
            if (memcmp(s_scan_list[i].bda, bda, ESP_BD_ADDR_LEN) == 0 && s_scan_list[i].name[0]) {
                snprintf(s_peer_name, sizeof(s_peer_name), "%s", s_scan_list[i].name);
                break;
            }
        }
        if (!s_peer_name[0] && s_saved_peer_valid &&
            memcmp(s_saved_peer, bda, ESP_BD_ADDR_LEN) == 0 && s_saved_peer_name[0]) {
            snprintf(s_peer_name, sizeof(s_peer_name), "%s", s_saved_peer_name);
        }
    }
    portEXIT_CRITICAL(&s_bt_mux);
    s_bt_state = BT_ST_CONNECTING;
    return (esp_a2d_source_connect(s_peer) == ESP_OK);
}

bool a2dp_source_disconnect(void) {
    if (!s_stack_ready) return false;
    s_chime_active = false;
    s_chime_pending = false;
    if (!s_connected && !s_peer_valid) return true;
    esp_err_t e = esp_a2d_source_disconnect(s_peer);
    if (!s_connected) s_bt_state = BT_ST_IDLE;
    return (e == ESP_OK || e == ESP_ERR_INVALID_STATE);
}

void a2dp_source_set_chime(bool en) {
    s_chime_enabled = en;
    nvs_save_bt_chime(en);
    if (!en) {
        s_chime_pending = false;
        s_chime_active = false;
    }
}

bool a2dp_source_get_chime(void) {
    return s_chime_enabled;
}

void a2dp_source_trigger_chime(void) {
    if (!s_connected) return;
    s_last_audio_ms = bt_now_ms();
    if (s_streaming && !s_media_suspended && !s_media_suspend_req) {
        chime_begin_playback();
    } else {
        s_chime_pending = true;
        if (s_media_suspended || s_media_suspend_req) {
            s_media_resume_req = true;
            gateway_wake_loop();
        } else {
            (void)esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY);
        }
    }
}

void a2dp_source_poll(void) {
    if (!s_stack_ready || !s_connected) return;

    if (s_media_resume_req) {
        if (!s_streaming || s_media_suspended) {
            int64_t now = bt_now_ms();
            if (now - s_last_resume_try_ms >= 100LL) {
                s_last_resume_try_ms = now;
                s_last_audio_ms = now;
                esp_err_t e = esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_START);
                if (e == ESP_OK) {
                    s_media_resume_req = false;
                    s_media_suspend_req = false;
                    ESP_LOGI(TAG, "A2DP 媒体恢复 START");
                } else {
                    ESP_LOGW(TAG, "A2DP 媒体恢复 START 失败(%s)，稍后重试", esp_err_to_name(e));
                }
            }
        } else if (!s_media_suspend_req) {
            s_media_resume_req = false;
        }
        return;
    }

    if (s_streaming && !s_media_suspended && !s_media_suspend_req &&
        !s_chime_active && !s_chime_pending) {
        if (ring_used_unlocked() == 0 && (bt_now_ms() - s_last_audio_ms) >= 2000LL) {
            s_media_suspend_req = true;
            esp_err_t e = esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_SUSPEND);
            if (e != ESP_OK) {
                s_media_suspend_req = false;
            }
        }
    }
}

size_t a2dp_source_status_json(char* out, size_t cap) {
    if (!out || cap < 64) return 0;

    uint8_t st;
    bool chime;
    char cname[32] = {0};
    uint8_t cmac[6] = {0};
    bool has_mac = false;
    char sname[32] = {0};
    uint8_t smac[6] = {0};
    bool has_saved = false;
    bt_scan_item_t items[BT_SCAN_LIST_MAX];
    uint8_t cnt = 0;

    portENTER_CRITICAL(&s_bt_mux);
    st = s_bt_state;
    chime = s_chime_enabled;
    snprintf(cname, sizeof(cname), "%s", s_peer_name);
    if (s_peer_valid) {
        memcpy(cmac, s_peer, 6);
        has_mac = true;
    }
    snprintf(sname, sizeof(sname), "%s", s_saved_peer_name);
    if (s_saved_peer_valid) {
        memcpy(smac, s_saved_peer, 6);
        has_saved = true;
    }
    cnt = s_scan_count;
    if (cnt > BT_SCAN_LIST_MAX) cnt = BT_SCAN_LIST_MAX;
    if (cnt > 0) memcpy(items, s_scan_list, cnt * sizeof(bt_scan_item_t));
    portEXIT_CRITICAL(&s_bt_mux);

    char mac_str[18] = "";
    if (has_mac) {
        snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
                 cmac[0], cmac[1], cmac[2], cmac[3], cmac[4], cmac[5]);
    }
    char smac_str[18] = "";
    if (has_saved) {
        snprintf(smac_str, sizeof(smac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
                 smac[0], smac[1], smac[2], smac[3], smac[4], smac[5]);
    }
    int w = snprintf(out, cap,
                     "{\"st\":%u,\"chime\":%u,\"name\":\"%s\",\"mac\":\"%s\","
                     "\"saved_name\":\"%s\",\"saved_mac\":\"%s\",\"list\":[",
                     (unsigned)st, chime ? 1u : 0u, cname, mac_str, sname, smac_str);
    if (w < 0 || (size_t)w >= cap) return 0;

    for (uint8_t i = 0; i < cnt; ++i) {
        char imac[18];
        snprintf(imac, sizeof(imac), "%02X:%02X:%02X:%02X:%02X:%02X",
                 items[i].bda[0], items[i].bda[1], items[i].bda[2],
                 items[i].bda[3], items[i].bda[4], items[i].bda[5]);
        int n = snprintf(out + w, cap - (size_t)w, "%s{\"mac\":\"%s\",\"name\":\"%s\",\"rssi\":%d}",
                         (i > 0) ? "," : "", imac, items[i].name, (int)items[i].rssi);
        if (n < 0 || (size_t)(w + n + 4) >= cap) break;
        w += n;
    }
    int tail = snprintf(out + w, cap - (size_t)w, "]}");
    if (tail < 0 || (size_t)(w + tail) >= cap) return 0;
    return (size_t)(w + tail);
}
