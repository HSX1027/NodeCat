/**
 * @file pico_asr.cpp
 * @brief ByteDance Seed-ASR Realtime 2.0 RFC6455 WSS 客户端实现 (ESP32 + esp_tls)
 */
#include "pico_asr.h"
#include "hspi_protocol.h"
#include "pico_net.h"

#include <ArduinoJson.h>
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"

#include <lwip/sockets.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>

static const char* TAG = "PICO_ASR";

#define ASR_HOST            "openspeech.bytedance.com"
#define ASR_PORT            443
#define ASR_PATH            "/api/v3/speech-to-text/realtime"

#define ASR_RING_SLOTS      24
#define ASR_PCM_SLOT_MAX    1400
#define ASR_TEXT_CAP        512
#define ASR_ERR_CAP         128
#define ASR_RX_FRAME_CAP    6144
#define ASR_TX_FRAME_CAP    2600

typedef struct {
    uint16_t len;
    uint8_t  data[ASR_PCM_SLOT_MAX];
} asr_pcm_slot_t;

typedef struct {
    esp_tls_t* tls;
    int        fd;
    uint8_t    pre[1024];
    size_t     pre_len;
    size_t     pre_pos;
} ws_conn_t;

static pico_asr_key_fn  s_key_fn     = nullptr;
static SemaphoreHandle_t s_mux       = nullptr;
static TaskHandle_t     s_worker     = nullptr;

static asr_pcm_slot_t*  s_ring       = nullptr;
static uint16_t         s_r_head     = 0;
static uint16_t         s_r_tail     = 0;
static uint16_t         s_r_count    = 0;

static char*            s_tx_buf     = nullptr;
static char*            s_rx_buf     = nullptr;
static char*            s_b64_buf    = nullptr;
static ws_conn_t*       s_ws_conn    = nullptr;
static uint8_t*         s_pcm_tmp    = nullptr;
static size_t           s_frag_len   = 0;

static volatile int     s_state      = HSPI_ASR_ST_IDLE;
static volatile bool    s_req_start  = false;
static volatile bool    s_req_stop   = false;
static volatile bool    s_req_abort  = false;
static volatile bool    s_tls_busy   = false;
static volatile bool    s_completed  = false;
static uint32_t         s_session_gen = 0;

static char s_committed[ASR_TEXT_CAP];
static char s_partial[ASR_TEXT_CAP];
static char s_live[ASR_TEXT_CAP];
static char s_final[ASR_TEXT_CAP];
static char s_err[ASR_ERR_CAP];

static void* alloc_psram_or_heap(size_t sz) {
    void* p = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = malloc(sz);
    if (p) memset(p, 0, sz);
    return p;
}

static void utf8_safe_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t sl = strlen(src);
    if (sl < cap) {
        memcpy(dst, src, sl + 1);
        return;
    }
    size_t n = cap - 1;
    while (n > 0 && ((unsigned char)src[n] & 0xC0u) == 0x80u) {
        --n;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void append_committed(const char* seg) {
    if (!seg) return;
    while (*seg == ' ' || *seg == '\t' || *seg == '\r' || *seg == '\n') ++seg;
    if (!seg[0]) return;
    size_t cur = strlen(s_committed);
    if (cur + 1 >= ASR_TEXT_CAP) return;
    size_t add = strlen(seg);
    size_t avail = ASR_TEXT_CAP - 1 - cur;
    if (add > avail) add = avail;
    while (add > 0 && ((unsigned char)seg[add] & 0xC0u) == 0x80u && add < strlen(seg)) {
        --add;
    }
    if (add > 0) {
        memcpy(s_committed + cur, seg, add);
        s_committed[cur + add] = '\0';
    }
}

static void rebuild_live_and_final(bool update_final) {
    if (s_partial[0]) {
        snprintf(s_live, sizeof(s_live), "%s%s", s_committed, s_partial);
    } else {
        utf8_safe_copy(s_live, sizeof(s_live), s_committed);
    }
    if (update_final) {
        utf8_safe_copy(s_final, sizeof(s_final), s_committed);
    }
}

static void set_error_msg(const char* msg) {
    if (s_mux) xSemaphoreTake(s_mux, portMAX_DELAY);
    utf8_safe_copy(s_err, sizeof(s_err), msg ? msg : "ASR error");
    if (s_mux) xSemaphoreGive(s_mux);
}

static int ws_read_exact(ws_conn_t* c, uint8_t* dst, size_t need, uint32_t timeout_ms) {
    size_t got = 0;
    int64_t deadline_us = esp_timer_get_time() + (int64_t)timeout_ms * 1000LL;
    while (got < need) {
        if (s_req_abort) return -2;
        if (c->pre_pos < c->pre_len) {
            size_t avail = c->pre_len - c->pre_pos;
            size_t take = (avail < (need - got)) ? avail : (need - got);
            memcpy(dst + got, c->pre + c->pre_pos, take);
            c->pre_pos += take;
            got += take;
            if (got > 0 && timeout_ms == 0) {
                deadline_us = esp_timer_get_time() + 50000LL;
            }
            continue;
        }
        int64_t rem_us = deadline_us - esp_timer_get_time();
        if (got > 0 && rem_us <= 0) return -1;

        if (esp_tls_get_bytes_avail(c->tls) <= 0 && c->fd >= 0) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(c->fd, &rfds);
            uint32_t wait_ms = (rem_us > 0) ? (uint32_t)(rem_us / 1000LL) : 0u;
            if (wait_ms > 40) wait_ms = 40;
            struct timeval tv = {
                .tv_sec  = (time_t)(wait_ms / 1000u),
                .tv_usec = (suseconds_t)((wait_ms % 1000u) * 1000u),
            };
            int sr = lwip_select(c->fd + 1, &rfds, NULL, NULL, &tv);
            if (sr < 0) return -1;
            if (sr == 0) {
                if (esp_timer_get_time() >= deadline_us) return (got == 0) ? 0 : -1;
                continue;
            }
        } else if (rem_us <= 0 && esp_tls_get_bytes_avail(c->tls) <= 0) {
            return (got == 0) ? 0 : -1;
        }

        int r = esp_tls_conn_read(c->tls, (char*)(dst + got), need - got);
        if (r > 0) {
            got += (size_t)r;
            if (timeout_ms == 0) {
                deadline_us = esp_timer_get_time() + 50000LL;
            }
        } else if (r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) {
            if (esp_timer_get_time() >= deadline_us) return (got == 0) ? 0 : -1;
            vTaskDelay(pdMS_TO_TICKS(5));
        } else {
            return -1;
        }
    }
    return (int)got;
}

static bool tls_write_all(esp_tls_t* tls, const uint8_t* data, size_t len) {
    size_t off = 0;
    uint32_t tries = 0;
    while (off < len) {
        if (s_req_abort) return false;
        int w = esp_tls_conn_write(tls, data + off, len - off);
        if (w > 0) {
            off += (size_t)w;
            tries = 0;
        } else if (w == ESP_TLS_ERR_SSL_WANT_WRITE || w == ESP_TLS_ERR_SSL_WANT_READ) {
            if (++tries > 200) return false;
            vTaskDelay(pdMS_TO_TICKS(5));
        } else {
            return false;
        }
    }
    return true;
}

static bool ws_send_frame(ws_conn_t* c, uint8_t opcode, const char* text, size_t len) {
    if (!c || !c->tls) return false;
    uint8_t hdr[10];
    size_t hlen = 0;
    hdr[0] = (uint8_t)(0x80u | (opcode & 0x0Fu));
    if (len < 126u) {
        hdr[1] = (uint8_t)(0x80u | (uint8_t)len);
        hlen = 2;
    } else if (len <= 65535u) {
        hdr[1] = (uint8_t)(0x80u | 126u);
        hdr[2] = (uint8_t)((len >> 8) & 0xFFu);
        hdr[3] = (uint8_t)(len & 0xFFu);
        hlen = 4;
    } else {
        return false;
    }
    uint32_t r = esp_random();
    uint8_t mask[4] = {
        (uint8_t)(r & 0xFFu),
        (uint8_t)((r >> 8) & 0xFFu),
        (uint8_t)((r >> 16) & 0xFFu),
        (uint8_t)((r >> 24) & 0xFFu),
    };
    memcpy(hdr + hlen, mask, 4);
    hlen += 4;

    if (!tls_write_all(c->tls, hdr, hlen)) return false;
    if (len == 0) return true;

    /* 分块 XOR 掩码发送，避免污染调用方缓冲 */
    uint8_t chunk[256];
    size_t off = 0;
    while (off < len) {
        size_t n = len - off;
        if (n > sizeof(chunk)) n = sizeof(chunk);
        for (size_t i = 0; i < n; ++i) {
            chunk[i] = ((uint8_t)text[off + i]) ^ mask[(off + i) & 3u];
        }
        if (!tls_write_all(c->tls, chunk, n)) return false;
        off += n;
    }
    return true;
}

static bool ws_handshake(ws_conn_t* c, const char* asr_key) {
    uint8_t rnd[16];
    esp_fill_random(rnd, sizeof(rnd));
    char ws_key[40] = {0};
    size_t ws_key_len = 0;
    if (mbedtls_base64_encode((unsigned char*)ws_key, sizeof(ws_key),
                              &ws_key_len, rnd, sizeof(rnd)) != 0) {
        return false;
    }
    ws_key[ws_key_len] = '\0';

    int n = snprintf(s_tx_buf, ASR_TX_FRAME_CAP,
                     "GET %s HTTP/1.1\r\n"
                     "Host: %s\r\n"
                     "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: %s\r\n"
                     "Sec-WebSocket-Version: 13\r\n"
                     "X-Api-Key: %s\r\n"
                     "\r\n",
                     ASR_PATH, ASR_HOST, ws_key, asr_key);
    if (n <= 0 || n >= ASR_TX_FRAME_CAP) return false;
    if (!tls_write_all(c->tls, (const uint8_t*)s_tx_buf, (size_t)n)) {
        set_error_msg("WS 握手请求发送失败");
        return false;
    }

    char* hdr_buf = s_rx_buf;
    const size_t hdr_cap = ASR_RX_FRAME_CAP;
    hdr_buf[0] = '\0';
    size_t pos = 0;
    char* hdr_end = nullptr;
    const int64_t deadline = esp_timer_get_time() + 6000000LL;
    while (pos + 1 < hdr_cap) {
        if (s_req_abort) return false;
        if (esp_timer_get_time() > deadline) {
            set_error_msg("WS 握手超时");
            return false;
        }
        int r = esp_tls_conn_read(c->tls, hdr_buf + pos, hdr_cap - 1 - pos);
        if (r > 0) {
            pos += (size_t)r;
            hdr_buf[pos] = '\0';
            hdr_end = strstr(hdr_buf, "\r\n\r\n");
            if (hdr_end) break;
        } else if (r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) {
            vTaskDelay(pdMS_TO_TICKS(10));
        } else {
            set_error_msg("WS 握手读取失败");
            return false;
        }
    }
    if (!hdr_end) {
        set_error_msg("WS 握手响应头异常");
        return false;
    }
    if (strncasecmp(hdr_buf, "HTTP/1.1 101", 12) != 0 &&
        strncasecmp(hdr_buf, "HTTP/1.0 101", 12) != 0) {
        char first_line[80] = {0};
        const char* cr = strstr(hdr_buf, "\r\n");
        size_t fl = cr ? (size_t)(cr - hdr_buf) : 64;
        if (fl >= sizeof(first_line)) fl = sizeof(first_line) - 1;
        memcpy(first_line, hdr_buf, fl);
        set_error_msg(first_line[0] ? first_line : "WS 握手非 101");
        ESP_LOGW(TAG, "WS 握手拒绝: %s", first_line);
        return false;
    }

    size_t hdr_bytes = (size_t)((hdr_end + 4) - hdr_buf);
    if (pos > hdr_bytes) {
        size_t rem = pos - hdr_bytes;
        if (rem > sizeof(c->pre)) rem = sizeof(c->pre);
        memcpy(c->pre, hdr_buf + hdr_bytes, rem);
        c->pre_len = rem;
        c->pre_pos = 0;
    }
    return true;
}

static void handle_asr_json(const char* json, size_t len,
                            bool* out_created, bool* out_closed, bool* out_fatal) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len) != DeserializationError::Ok) return;
    const char* tp = doc["type"] | "";
    if (strcmp(tp, "session.created") == 0) {
        if (out_created) *out_created = true;
        ESP_LOGI(TAG, "ASR session.created ok");
        return;
    }
    if (strcmp(tp, "session.closed") == 0) {
        if (out_closed) *out_closed = true;
        if (s_state != HSPI_ASR_ST_CLOSING) {
            set_error_msg("ASR 服务端关闭会话");
        }
        ESP_LOGI(TAG, "ASR session.closed (state=%d)", (int)s_state);
        return;
    }
    if (strcmp(tp, "conversation.item.input_audio_transcription.partial") == 0) {
        const char* pt = doc["partial_transcript"] | "";
        if (s_mux) xSemaphoreTake(s_mux, portMAX_DELAY);
        utf8_safe_copy(s_partial, sizeof(s_partial), pt);
        rebuild_live_and_final(false);
        if (s_mux) xSemaphoreGive(s_mux);
        return;
    }
    if (strcmp(tp, "conversation.item.input_audio_transcription.completed") == 0) {
        const char* tr = doc["transcript"] | "";
        if (s_mux) xSemaphoreTake(s_mux, portMAX_DELAY);
        append_committed(tr);
        s_partial[0] = '\0';
        rebuild_live_and_final(true);
        if (s_mux) xSemaphoreGive(s_mux);
        s_completed = true;
        ESP_LOGI(TAG, "ASR completed: %s", tr);
        return;
    }
    if (strcmp(tp, "error") == 0) {
        const char* em = doc["error"]["message"] | (doc["message"] | "ASR 服务端报错");
        set_error_msg(em);
        ESP_LOGW(TAG, "ASR error event: %s", em);
        if (out_fatal) *out_fatal = true;
    }
}

/* 返回: 1=收到并处理一帧, 0=超时无完整帧, -1=连接关闭/错误 */
static int ws_poll_recv(ws_conn_t* c, uint32_t wait_ms,
                        bool* out_created, bool* out_closed, bool* out_fatal) {
    uint8_t h2[2];
    int r = ws_read_exact(c, h2, 2, wait_ms);
    if (r == 0) return 0;
    if (r < 0) return -1;

    uint8_t fin = (h2[0] >> 7) & 1u;
    uint8_t op  = h2[0] & 0x0Fu;
    uint8_t msk = (h2[1] >> 7) & 1u;
    uint64_t plen = (uint64_t)(h2[1] & 0x7Fu);

    if (plen == 126u) {
        uint8_t b2[2];
        if (ws_read_exact(c, b2, 2, 1000) != 2) return -1;
        plen = ((uint64_t)b2[0] << 8) | b2[1];
    } else if (plen == 127u) {
        uint8_t b8[8];
        if (ws_read_exact(c, b8, 8, 1000) != 8) return -1;
        plen = 0;
        for (int i = 0; i < 8; ++i) plen = (plen << 8) | b8[i];
    }

    uint8_t mkey[4] = {0};
    if (msk) {
        if (ws_read_exact(c, mkey, 4, 1000) != 4) return -1;
    }

    if (op != 0x0u && op < 0x8u) s_frag_len = 0;

    if (op >= 0x8u) {
        /* 控制帧最大 125 B */
        uint8_t ctrl[128];
        size_t clen = (plen < sizeof(ctrl)) ? (size_t)plen : sizeof(ctrl);
        if (clen > 0 && ws_read_exact(c, ctrl, clen, 1000) != (int)clen) return -1;
        if (msk) {
            for (size_t i = 0; i < clen; ++i) ctrl[i] ^= mkey[i & 3u];
        }
        if (op == 0x9u) { /* Ping -> Pong */
            (void)ws_send_frame(c, 0xAu, (const char*)ctrl, clen);
            return 1;
        }
        if (op == 0x8u) { /* Close */
            if (out_closed) *out_closed = true;
            return -1;
        }
        return 1;
    }

    size_t to_read = (size_t)plen;
    size_t room = (ASR_RX_FRAME_CAP - 1) - s_frag_len;
    size_t keep = (to_read <= room) ? to_read : room;
    if (keep > 0) {
        if (ws_read_exact(c, (uint8_t*)(s_rx_buf + s_frag_len), keep, 1500) != (int)keep) return -1;
        if (msk) {
            for (size_t i = 0; i < keep; ++i) s_rx_buf[s_frag_len + i] ^= mkey[i & 3u];
        }
        s_frag_len += keep;
    }
    /* 丢弃超出缓冲的尾部字节，保持帧同步 */
    uint8_t trash[64];
    size_t rem = to_read - keep;
    while (rem > 0) {
        size_t chunk = (rem < sizeof(trash)) ? rem : sizeof(trash);
        if (ws_read_exact(c, trash, chunk, 1000) != (int)chunk) return -1;
        rem -= chunk;
    }
    if (fin) {
        s_rx_buf[s_frag_len] = '\0';
        handle_asr_json(s_rx_buf, s_frag_len, out_created, out_closed, out_fatal);
        s_frag_len = 0;
    }
    return 1;
}

static bool ring_pop(uint8_t* out, size_t* out_len) {
    bool ok = false;
    if (s_mux) xSemaphoreTake(s_mux, portMAX_DELAY);
    if (s_r_count > 0) {
        asr_pcm_slot_t* slot = &s_ring[s_r_head];
        size_t n = slot->len;
        if (n > ASR_PCM_SLOT_MAX) n = ASR_PCM_SLOT_MAX;
        memcpy(out, slot->data, n);
        *out_len = n;
        s_r_head = (uint16_t)((s_r_head + 1u) % ASR_RING_SLOTS);
        --s_r_count;
        ok = true;
    }
    if (s_mux) xSemaphoreGive(s_mux);
    return ok;
}

static void ring_clear(void) {
    if (s_mux) xSemaphoreTake(s_mux, portMAX_DELAY);
    s_r_head = s_r_tail = s_r_count = 0;
    if (s_mux) xSemaphoreGive(s_mux);
}

static void run_asr_session(uint32_t my_gen) {
    s_frag_len = 0;
    if (!s_ws_conn || !s_pcm_tmp) {
        set_error_msg("ASR 缓冲未初始化");
        s_state = HSPI_ASR_ST_ERROR;
        return;
    }
    char asr_key[256] = {0};
    if (!s_key_fn || !s_key_fn(asr_key, sizeof(asr_key)) || !asr_key[0]) {
        set_error_msg("未配置 asr_key（请先用 ASRKEY 写入）");
        s_state = HSPI_ASR_ST_ERROR;
        return;
    }
    if (!pico_net_is_connected()) {
        set_error_msg("WiFi 未连接");
        s_state = HSPI_ASR_ST_ERROR;
        return;
    }

    s_tls_busy = true;
    pico_net_ps_acquire(PICO_NET_PS_ASR);
    esp_tls_cfg_t tcfg = {};
    tcfg.crt_bundle_attach = esp_crt_bundle_attach;
    tcfg.timeout_ms = 8000;

    ws_conn_t* ws = s_ws_conn;
    memset(ws, 0, sizeof(*ws));
    ws->fd = -1;
    ws->tls = esp_tls_init();
    if (!ws->tls) {
        s_tls_busy = false;
        pico_net_ps_release(PICO_NET_PS_ASR);
        pico_net_notify_net_task();
        set_error_msg("TLS 分配失败");
        s_state = HSPI_ASR_ST_ERROR;
        return;
    }

    ESP_LOGI(TAG, "连接 ByteDance ASR WSS (gen=%lu)...", (unsigned long)my_gen);
    if (esp_tls_conn_new_sync(ASR_HOST, (int)strlen(ASR_HOST), ASR_PORT, &tcfg, ws->tls) != 1) {
        esp_tls_conn_destroy(ws->tls);
        s_tls_busy = false;
        pico_net_ps_release(PICO_NET_PS_ASR);
        pico_net_notify_net_task();
        set_error_msg("ASR TLS 建连失败");
        s_state = HSPI_ASR_ST_ERROR;
        return;
    }
    ESP_LOGI(TAG, "ASR TLS ok");
    (void)esp_tls_get_conn_sockfd(ws->tls, &ws->fd);

    if (!ws_handshake(ws, asr_key)) {
        esp_tls_conn_destroy(ws->tls);
        s_tls_busy = false;
        pico_net_ps_release(PICO_NET_PS_ASR);
        pico_net_notify_net_task();
        s_state = HSPI_ASR_ST_ERROR;
        return;
    }
    ESP_LOGI(TAG, "ASR WS 101 ok");
    if (ws->fd >= 0) {
        struct timeval tv = { .tv_sec = 0, .tv_usec = 50000 };
        setsockopt(ws->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    }

    static const char* kSessionCreate =
        "{\"type\":\"session.create\",\"event_id\":\"evt_1\","
        "\"session\":{\"type\":\"transcription\","
        "\"audio\":{\"input\":{\"format\":{\"type\":\"pcm\",\"rate\":16000},"
        "\"transcription\":{\"model\":\"seed-asr-realtime-2.0\",\"delay\":\"high\"},"
        "\"turn_detection\":{\"type\":\"server_vad\",\"silence_duration_ms\":800}}}}}";
    if (!ws_send_frame(ws, 0x1u, kSessionCreate, strlen(kSessionCreate))) {
        esp_tls_conn_destroy(ws->tls);
        s_tls_busy = false;
        pico_net_ps_release(PICO_NET_PS_ASR);
        pico_net_notify_net_task();
        set_error_msg("发送 session.create 失败");
        s_state = HSPI_ASR_ST_ERROR;
        return;
    }
    ESP_LOGI(TAG, "ASR session.create sent");

    bool created = false, closed = false, fatal = false;
    const int64_t wait_create_end = esp_timer_get_time() + 5000000LL;
    while (!created && !closed && !fatal && !s_req_abort && !s_req_start && !s_req_stop) {
        if (esp_timer_get_time() > wait_create_end) {
            set_error_msg("等待 session.created 超时");
            fatal = true;
            break;
        }
        int rr = ws_poll_recv(ws, 50, &created, &closed, &fatal);
        if (rr < 0) {
            if (!s_err[0] && !closed && !s_req_abort && !s_req_start && !s_req_stop) {
                set_error_msg("ASR 连接中断(eof)");
            }
            ESP_LOGW(TAG, "ASR 等待 session.created 读帧终止 (rr=%d closed=%d err=%s)",
                     rr, closed ? 1 : 0, s_err[0] ? s_err : "-");
            fatal = true;
            break;
        }
    }

    if (!created || fatal || s_req_abort || s_req_start || s_req_stop) {
        if (!s_err[0] && !s_req_abort) {
            set_error_msg(s_req_start ? "ASR 被新请求打断"
                          : (s_req_stop ? "ASR 已提前停止" : "ASR 会话创建失败"));
        }
        esp_tls_conn_destroy(ws->tls);
        s_tls_busy = false;
        pico_net_ps_release(PICO_NET_PS_ASR);
        pico_net_notify_net_task();
        s_state = (s_req_abort) ? HSPI_ASR_ST_IDLE : HSPI_ASR_ST_ERROR;
        return;
    }

    s_state = HSPI_ASR_ST_STREAMING;
    s_completed = false;
    uint32_t evt_seq = 2;
    uint8_t* pcm_tmp = s_pcm_tmp;

    while (!s_req_abort && !s_req_start && !closed && !fatal) {
        size_t pcm_len = 0;
        if (ring_pop(pcm_tmp, &pcm_len)) {
            size_t b64_len = 0;
            if (mbedtls_base64_encode((unsigned char*)s_b64_buf, 2048,
                                      &b64_len, pcm_tmp, pcm_len) == 0) {
                s_b64_buf[b64_len] = '\0';
                int jn = snprintf(s_tx_buf, ASR_TX_FRAME_CAP,
                                  "{\"type\":\"input_audio_buffer.append\","
                                  "\"event_id\":\"evt_%lu\",\"audio\":\"%s\"}",
                                  (unsigned long)evt_seq++, s_b64_buf);
                if (jn > 0 && jn < ASR_TX_FRAME_CAP) {
                    if (!ws_send_frame(ws, 0x1u, s_tx_buf, (size_t)jn)) {
                        set_error_msg("发送音频帧失败");
                        fatal = true;
                        break;
                    }
                }
            }
            /* 发送后非阻塞排空最多 8 帧下行字幕，防止 RX 积压 */
            for (int drain = 0; drain < 8 && !closed && !fatal && !s_req_abort && !s_req_start; ++drain) {
                int rr = ws_poll_recv(ws, 0, &created, &closed, &fatal);
                if (rr <= 0) {
                    if (rr < 0 && !closed) fatal = true;
                    break;
                }
            }
            continue;
        }

        if (s_req_stop) break;
        int rr = ws_poll_recv(ws, 20, &created, &closed, &fatal);
        if (rr < 0) {
            if (!closed) fatal = true;
            break;
        }
        for (int drain = 0; drain < 7 && !closed && !fatal && !s_req_abort && !s_req_start; ++drain) {
            int dr = ws_poll_recv(ws, 0, &created, &closed, &fatal);
            if (dr <= 0) {
                if (dr < 0 && !closed) fatal = true;
                break;
            }
        }
    }

    if (!s_req_abort && !s_req_start && !closed && !fatal) {
        s_state = HSPI_ASR_ST_CLOSING;
        /* 补发 ~880ms 静音尾帧（22 帧 × 40ms 零 PCM）触发 server_vad 端点，再等 completed */
        memset(pcm_tmp, 0, 1280);
        size_t sil_b64_len = 0;
        if (mbedtls_base64_encode((unsigned char*)s_b64_buf, 2048,
                                  &sil_b64_len, pcm_tmp, 1280) == 0) {
            s_b64_buf[sil_b64_len] = '\0';
            for (int sf = 0; sf < 22 && !s_completed && !closed && !fatal && !s_req_abort && !s_req_start; ++sf) {
                int jn = snprintf(s_tx_buf, ASR_TX_FRAME_CAP,
                                  "{\"type\":\"input_audio_buffer.append\","
                                  "\"event_id\":\"evt_%lu\",\"audio\":\"%s\"}",
                                  (unsigned long)evt_seq++, s_b64_buf);
                if (jn > 0 && jn < ASR_TX_FRAME_CAP) {
                    if (!ws_send_frame(ws, 0x1u, s_tx_buf, (size_t)jn)) {
                        break;
                    }
                }
                for (int drain = 0; drain < 4 && !s_completed && !closed && !fatal; ++drain) {
                    int rr = ws_poll_recv(ws, drain == 0 ? 5 : 0, &created, &closed, &fatal);
                    if (rr <= 0) {
                        if (rr < 0 && !closed) fatal = true;
                        break;
                    }
                }
            }
        }
        /* 等待 completed/closed 收敛：无中间文本最多 900ms，有文本最多 1500ms（S3 总等待预算 4.0s） */
        bool has_interim = (s_live[0] != '\0' || s_partial[0] != '\0' || s_committed[0] != '\0');
        const int64_t comp_budget_us = has_interim ? 1500000LL : 900000LL;
        const int64_t comp_end = esp_timer_get_time() + comp_budget_us;
        while (!s_completed && !closed && !fatal && !s_req_abort && !s_req_start &&
               esp_timer_get_time() < comp_end) {
            int rr = ws_poll_recv(ws, 40, &created, &closed, &fatal);
            if (rr < 0) {
                if (!closed) fatal = true;
                break;
            }
        }
        if (!closed && !fatal && !s_req_abort && !s_req_start) {
            static const char* kSessionClose = "{\"type\":\"session.close\",\"event_id\":\"evt_end\"}";
            if (ws_send_frame(ws, 0x1u, kSessionClose, strlen(kSessionClose))) {
                const int64_t close_end = esp_timer_get_time() + 250000LL;
                while (!closed && !fatal && !s_req_abort && !s_req_start &&
                       esp_timer_get_time() < close_end) {
                    int rr = ws_poll_recv(ws, 25, &created, &closed, &fatal);
                    if (rr < 0) break;
                }
            }
        }
    }

    esp_tls_conn_destroy(ws->tls);
    s_tls_busy = false;
    pico_net_ps_release(PICO_NET_PS_ASR);
    pico_net_notify_net_task();

    if (s_req_abort || s_req_start) {
        if (s_req_abort) s_state = HSPI_ASR_ST_IDLE;
        return;
    }

    if (s_mux) xSemaphoreTake(s_mux, portMAX_DELAY);
    if (!s_final[0] && s_live[0]) {
        utf8_safe_copy(s_final, sizeof(s_final), s_live);
    }
    const bool has_text = (s_final[0] != '\0');
    if (s_mux) xSemaphoreGive(s_mux);

    s_state = (fatal && !has_text) ? HSPI_ASR_ST_ERROR : HSPI_ASR_ST_DONE;
    ESP_LOGI(TAG, "ASR 会话结束 state=%d text=%s", (int)s_state, s_final);
}

static void asr_worker_task(void* arg) {
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
        if (s_req_abort) {
            s_req_abort = false;
            s_req_start = false;
            s_req_stop  = false;
            ring_clear();
            s_state = HSPI_ASR_ST_IDLE;
            continue;
        }
        if (s_req_start) {
            s_req_start = false;
            uint32_t gen = s_session_gen;
            run_asr_session(gen);
        }
    }
}

void pico_asr_init(pico_asr_key_fn key_fn) {
    s_key_fn = key_fn;
    if (!s_mux) s_mux = xSemaphoreCreateMutex();
    if (!s_ring) s_ring = (asr_pcm_slot_t*)alloc_psram_or_heap(sizeof(asr_pcm_slot_t) * ASR_RING_SLOTS);
    if (!s_tx_buf) s_tx_buf = (char*)alloc_psram_or_heap(ASR_TX_FRAME_CAP);
    if (!s_rx_buf) s_rx_buf = (char*)alloc_psram_or_heap(ASR_RX_FRAME_CAP);
    if (!s_b64_buf) s_b64_buf = (char*)alloc_psram_or_heap(2048);
    if (!s_ws_conn) s_ws_conn = (ws_conn_t*)alloc_psram_or_heap(sizeof(ws_conn_t));
    if (!s_pcm_tmp) s_pcm_tmp = (uint8_t*)alloc_psram_or_heap(ASR_PCM_SLOT_MAX);

    if (!s_ring || !s_tx_buf || !s_rx_buf || !s_b64_buf || !s_ws_conn || !s_pcm_tmp) {
        ESP_LOGE(TAG, "ASR 内存缓冲分配失败");
        return;
    }
    if (!s_worker) {
        xTaskCreatePinnedToCore(asr_worker_task, "pico_asr", 10240, nullptr, 4, &s_worker, 1);
    }
    ESP_LOGI(TAG, "✅ PICO 流式 ASR 客户端已就绪 (ring=%d slots)", ASR_RING_SLOTS);
}

void pico_asr_ctrl(uint16_t op, uint8_t* out_json, size_t* out_len, size_t out_cap) {
    static int64_t s_last_start_us = 0;
    if (op == HSPI_ASR_CTRL_START) {
        const int64_t now_us = esp_timer_get_time();
        if (s_mux) xSemaphoreTake(s_mux, portMAX_DELAY);
        if ((s_state == HSPI_ASR_ST_CONNECTING || s_req_start) &&
            s_last_start_us > 0 && (now_us - s_last_start_us) < 1500000LL) {
            if (s_mux) xSemaphoreGive(s_mux);
            ESP_LOGW(TAG, "ASR 忽略 1.5s 内重复抖动 START");
        } else {
            s_last_start_us = now_us;
            s_committed[0] = '\0';
            s_partial[0]   = '\0';
            s_live[0]      = '\0';
            s_final[0]     = '\0';
            s_err[0]       = '\0';
            s_r_head = s_r_tail = s_r_count = 0;
            ++s_session_gen;
            s_req_abort = false;
            s_req_stop  = false;
            s_req_start = true;
            s_state     = HSPI_ASR_ST_CONNECTING;
            if (s_mux) xSemaphoreGive(s_mux);
            if (s_worker) xTaskNotifyGive(s_worker);
        }
    } else if (op == HSPI_ASR_CTRL_STOP) {
        s_req_stop = true;
    } else if (op == HSPI_ASR_CTRL_ABORT) {
        s_req_abort = true;
        s_req_start = false;
        ring_clear();
        if (s_worker) xTaskNotifyGive(s_worker);
    }

    if (out_json && out_len && out_cap > 32) {
        JsonDocument doc;
        if (s_mux) xSemaphoreTake(s_mux, portMAX_DELAY);
        doc["st"]    = (int)s_state;
        doc["live"]  = s_live;
        doc["final"] = s_final;
        doc["err"]   = s_err;
        if (s_mux) xSemaphoreGive(s_mux);
        size_t n = serializeJson(doc, (char*)out_json, out_cap - 1);
        out_json[n] = '\0';
        *out_len = n;
    } else if (out_len) {
        *out_len = 0;
    }
}

uint8_t pico_asr_push_pcm(const uint8_t* pcm, size_t len, uint16_t* out_free_slots) {
    if (!pcm || len == 0 || len > ASR_PCM_SLOT_MAX || !s_ring) {
        if (out_free_slots) *out_free_slots = 0;
        return HSPI_ACK_INVALID;
    }
    uint8_t ack = HSPI_ACK_BUSY;
    uint16_t free_n = 0;
    if (s_mux && xSemaphoreTake(s_mux, pdMS_TO_TICKS(5)) == pdTRUE) {
        if (s_r_count < ASR_RING_SLOTS) {
            asr_pcm_slot_t* slot = &s_ring[s_r_tail];
            slot->len = (uint16_t)len;
            memcpy(slot->data, pcm, len);
            s_r_tail = (uint16_t)((s_r_tail + 1u) % ASR_RING_SLOTS);
            ++s_r_count;
            ack = HSPI_ACK_OK;
        }
        free_n = (uint16_t)(ASR_RING_SLOTS - s_r_count);
        xSemaphoreGive(s_mux);
    }
    if (out_free_slots) *out_free_slots = free_n;
    return ack;
}

bool pico_asr_is_busy(void) {
    return s_tls_busy;
}
