/**
 * @file net_proxy.cpp
 * @brief S3 侧网络代理实现（ESP-IDF 版）
 *
 * 架构（与 v29「PICO 是网关」一致）：
 *   S3 **不带 WiFi**，一切出网经 **PICO 网关**：
 *     组装请求 -> HSPI_CMD_WRITE_NET_REQ -> PICO 走 HTTPS -> HSPI_CMD_READ_NET_RESP
 *   好处：可插拔后端（换网关/换云只改 PICO 侧）；且省电层 L3 关 PICO 即断网。
 *
 * 迁移：旧 Arduino 版用 C++ 类 `hspi.transact()`；
 *       IDF 版 `hspi_master.h` 是 C 接口 `hspi_transact()`，返回 `esp_err_t`。
 */
#include "net_proxy.h"
#include "esp_attr.h"
#include "hspi_master.h"
#include "network_ai.h"
#include "utf8_safe.h"
#include <ArduinoJson.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef ESP_PLATFORM
#include "config_store.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#endif

extern "C" {
#include "esp_err.h"
#include "esp_log.h"
}

namespace {
/* RAII 响应缓冲：hspi_transact 内部使用静态 DMA 对齐缓冲 s_rx 后 memcpy 拷出，
 * 此缓冲不直接参与 SPI DMA，ESP32-S3 上优先走 PSRAM 并支持回退内部 RAM。 */
struct NetRespBuf {
    uint8_t* ptr = nullptr;
    size_t   cap = 0;

    explicit NetRespBuf(size_t n) : cap(n) {
#ifdef ESP_PLATFORM
        ptr = static_cast<uint8_t*>(
            heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!ptr) {
            ptr = static_cast<uint8_t*>(heap_caps_malloc(n, MALLOC_CAP_8BIT));
        }
#else
        ptr = static_cast<uint8_t*>(std::malloc(n));
#endif
    }
    ~NetRespBuf() {
        if (ptr) {
#ifdef ESP_PLATFORM
            heap_caps_free(ptr);
#else
            std::free(ptr);
#endif
            ptr = nullptr;
        }
    }
    NetRespBuf(const NetRespBuf&) = delete;
    NetRespBuf& operator=(const NetRespBuf&) = delete;
    bool ok() const { return ptr != nullptr; }
};

/* 大 JSON 文档（<=64 KB 响应体与请求体）在 ESP32-S3 上优先走 PSRAM 分配池，
 * 避免 ArduinoJson v7 DefaultAllocator 走 malloc (<8KB 阈值) 挤占内部 DRAM。 */
struct PsramJsonAllocator final : ArduinoJson::Allocator {
    void* allocate(size_t size) override {
#ifdef ESP_PLATFORM
        void* p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return p ? p : heap_caps_malloc(size, MALLOC_CAP_8BIT);
#else
        return std::malloc(size);
#endif
    }
    void deallocate(void* ptr) override {
#ifdef ESP_PLATFORM
        heap_caps_free(ptr);
#else
        std::free(ptr);
#endif
    }
    void* reallocate(void* ptr, size_t new_size) override {
#ifdef ESP_PLATFORM
        void* p = heap_caps_realloc(ptr, new_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return p ? p : heap_caps_realloc(ptr, new_size, MALLOC_CAP_8BIT);
#else
        return std::realloc(ptr, new_size);
#endif
    }
    static PsramJsonAllocator* instance() {
        static PsramJsonAllocator alloc;
        return &alloc;
    }
};

static bool read_one_resp_chunk(uint32_t offset,
                                hspi_net_resp_chunk_hdr_t& out_ch,
                                const uint8_t*& out_data,
                                NetRespBuf& pkt_rx) {
    hspi_cmd_header_t hdr = {};
    const uint8_t off_le[4] = {
        static_cast<uint8_t>(offset & 0xFFu),
        static_cast<uint8_t>((offset >> 8) & 0xFFu),
        static_cast<uint8_t>((offset >> 16) & 0xFFu),
        static_cast<uint8_t>((offset >> 24) & 0xFFu),
    };
    size_t n = 0;
    if (hspi_transact(HSPI_CMD_READ_NET_RESP_CHUNK, 0,
                      off_le, sizeof(off_le),
                      &hdr, pkt_rx.ptr, pkt_rx.cap, &n) != ESP_OK) {
        return false;
    }
    if (n < sizeof(hspi_net_resp_chunk_hdr_t)) return false;
    std::memcpy(&out_ch, pkt_rx.ptr, sizeof(out_ch));
    if (out_ch.offset != offset) return false;
    if (out_ch.chunk_len > HSPI_NET_RESP_CHUNK_MAX_DATA) return false;
    if (n < sizeof(out_ch) + out_ch.chunk_len) return false;
    out_data = pkt_rx.ptr + sizeof(out_ch);
    return true;
}

static bool poll_net_resp_chunked(NetRespBuf& resp_buf,
                                  size_t& out_total,
                                  int timeout_ms,
                                  const char* tag_fn) {
    out_total = 0;
    if (!resp_buf.ok() || resp_buf.cap < HSPI_NET_RESP_MAX_BYTES + 1) return false;

    NetRespBuf pkt_rx(sizeof(hspi_net_resp_chunk_hdr_t) + HSPI_NET_RESP_CHUNK_MAX_DATA + 16u);
    if (!pkt_rx.ok()) {
        ESP_LOGW("NET", "%s分片接收缓冲分配失败", tag_fn);
        return false;
    }

    const uint32_t start = millis();
    while (millis() - start < static_cast<uint32_t>(timeout_ms) + 8000u) {
        hspi_net_resp_chunk_hdr_t ch = {};
        const uint8_t* data = nullptr;
        if (!read_one_resp_chunk(0u, ch, data, pkt_rx)) {
            delay(50);
            continue;
        }
        if (ch.total_len == 0u) {
            delay(50);
            continue;
        }
        if (ch.total_len > HSPI_NET_RESP_MAX_BYTES) {
            ESP_LOGW("NET", "%s响应长度超限 (%u B > %u B)",
                     tag_fn, (unsigned)ch.total_len, (unsigned)HSPI_NET_RESP_MAX_BYTES);
            return false;
        }

        const uint32_t total = ch.total_len;
        if (ch.chunk_len == 0u || ch.chunk_len > total) {
            bool recovered = false;
            for (int retry = 0; retry < 2; ++retry) {
                delay(10);
                if (read_one_resp_chunk(0u, ch, data, pkt_rx) &&
                    ch.total_len == total &&
                    ch.chunk_len > 0u &&
                    ch.chunk_len <= total) {
                    recovered = true;
                    break;
                }
            }
            if (!recovered) {
                ESP_LOGW("NET", "%s首片响应异常 (total=%u chunk=%u)",
                         tag_fn, (unsigned)total, (unsigned)ch.chunk_len);
                return false;
            }
        }

        std::memcpy(resp_buf.ptr, data, ch.chunk_len);
        uint32_t off = ch.chunk_len;
        bool last = (ch.flags & HSPI_NET_RESP_CHUNK_LAST) != 0;

        while (off < total) {
            bool chunk_ok = false;
            for (int attempt = 0; attempt < 3; ++attempt) {
                hspi_net_resp_chunk_hdr_t next_ch = {};
                const uint8_t* next_data = nullptr;
                if (read_one_resp_chunk(off, next_ch, next_data, pkt_rx) &&
                    next_ch.total_len == total &&
                    next_ch.chunk_len > 0u &&
                    off + next_ch.chunk_len <= total) {
                    std::memcpy(resp_buf.ptr + off, next_data, next_ch.chunk_len);
                    off += next_ch.chunk_len;
                    last = (next_ch.flags & HSPI_NET_RESP_CHUNK_LAST) != 0;
                    chunk_ok = true;
                    break;
                }
                if (attempt < 2) delay(10);
            }
            if (!chunk_ok) {
                ESP_LOGW("NET", "%s分片读取失败 (off=%u/%u)",
                         tag_fn, (unsigned)off, (unsigned)total);
                return false;
            }
        }

        if (!last) {
            ESP_LOGW("NET", "%s响应末片缺少 LAST 标志 (total=%u)", tag_fn, (unsigned)total);
            return false;
        }
        resp_buf.ptr[total] = '\0';
        out_total = total;
        return true;
    }

    ESP_LOGW("NET", "%s等待响应超时（%d ms）", tag_fn, timeout_ms);
    return false;
}

/* 向后兼容下发网络代理请求：
 *   · <= 2000 B：单包走 HSPI_CMD_WRITE_NET_REQ（零额外开销，兼容旧包）；
 *   · >  2000 B：按 1900 B 分片走 HSPI_CMD_WRITE_NET_REQ_CHUNK（支持最大 24 KB）。
 * 临时组包缓冲放堆上，避免在 3.5 KB 栈的任务里超栈。 */
static bool send_net_req(const String& reqstr) {
    const size_t total = reqstr.length();
    if (total == 0 || total > HSPI_NET_REQ_MAX_BYTES) {
        ESP_LOGW("NET", "请求长度超限 (%u B > %u B)",
                 (unsigned)total, (unsigned)HSPI_NET_REQ_MAX_BYTES);
        return false;
    }

    hspi_cmd_header_t hdr;
    uint8_t ack[64];
    size_t  an = 0;

    if (total <= 2000u) {
        if (hspi_transact(HSPI_CMD_WRITE_NET_REQ, 0,
                          (const uint8_t*)reqstr.c_str(), total,
                          &hdr, ack, sizeof(ack), &an) != ESP_OK) {
            return false;
        }
        return true;
    }

    const size_t kChunk = HSPI_NET_CHUNK_MAX_DATA;
    NetRespBuf pkt_buf(sizeof(hspi_net_chunk_hdr_t) + kChunk);
    if (!pkt_buf.ok()) {
        ESP_LOGW("NET", "分片发送缓冲分配失败");
        return false;
    }

    size_t off = 0;
    uint16_t seq = 0;
    while (off < total) {
        size_t dlen = total - off;
        if (dlen > kChunk) dlen = kChunk;

        uint16_t flags = 0;
        if (off == 0) flags |= HSPI_NET_CHUNK_FIRST;
        if (off + dlen == total) flags |= HSPI_NET_CHUNK_LAST;

        hspi_net_chunk_hdr_t ch;
        ch.seq       = seq;
        ch.flags     = flags;
        ch.total_len = (uint32_t)total;
        std::memcpy(pkt_buf.ptr, &ch, sizeof(ch));
        std::memcpy(pkt_buf.ptr + sizeof(ch), reqstr.data() + off, dlen);

        an = 0;
        if (hspi_transact(HSPI_CMD_WRITE_NET_REQ_CHUNK, seq,
                          pkt_buf.ptr, sizeof(ch) + dlen,
                          &hdr, ack, sizeof(ack), &an) != ESP_OK) {
            ESP_LOGW("NET", "WRITE_NET_REQ_CHUNK seq=%u 下发失败", (unsigned)seq);
            return false;
        }
        if (an >= 1 && ack[0] != HSPI_ACK_OK) {
            ESP_LOGW("NET", "WRITE_NET_REQ_CHUNK seq=%u PICO 拒绝 ack=%u",
                     (unsigned)seq, (unsigned)ack[0]);
            return false;
        }
        off += dlen;
        seq++;
    }
    return true;
}

static void sanitize_for_log(const char* src, char* dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src || src[0] == '\0') return;

    size_t w = 0;
    const char* p = src;
    while (*p && w + 1 < cap) {
        if (std::strncmp(p, "Bearer ", 7) == 0) {
            static const char kMask[] = "Bearer ***";
            size_t m = sizeof(kMask) - 1;
            if (w + m >= cap) break;
            std::memcpy(dst + w, kMask, m);
            w += m;
            p += 7;
            while (*p && *p != ' ' && *p != '\t' && *p != '"' && *p != '\'' && *p != ',' && *p != '\r' && *p != '\n') {
                ++p;
            }
            continue;
        }
        if (std::strncmp(p, "sk-", 3) == 0 && p[3] && p[3] != '*') {
            static const char kSk[] = "sk-***";
            size_t m = sizeof(kSk) - 1;
            if (w + m >= cap) break;
            std::memcpy(dst + w, kSk, m);
            w += m;
            p += 3;
            while (*p && ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') ||
                          (*p >= 'A' && *p <= 'Z') || *p == '_' || *p == '-')) {
                ++p;
            }
            continue;
        }
        char c = *p++;
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        dst[w++] = c;
    }
    dst[w] = '\0';
}

static String sanitize_utf8_json_str(const String& src) {
    String out;
    const size_t n = src.length();
    if (n == 0) return out;
    out.reserve(n);
    const unsigned char* p = reinterpret_cast<const unsigned char*>(src.c_str());
    while (*p != '\0') {
        const unsigned char c = *p;
        if (c < 0x80u) {
            if ((c >= 0x20u && c != 0x7Fu) || c == '\t' || c == '\n' || c == '\r') {
                out += static_cast<char>(c);
            }
            ++p;
            continue;
        }
        const size_t clen = cpet_utf8_seq_len(p);
        if (clen == 0u) {
            ++p;
            continue;
        }
        for (size_t k = 0u; k < clen; ++k) {
            out += static_cast<char>(p[k]);
        }
        p += clen;
    }
    return out;
}

#ifdef ESP_PLATFORM
static portMUX_TYPE s_net_mux_init = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t s_net_proxy_mux = nullptr;

static SemaphoreHandle_t get_net_proxy_mux() {
    if (!s_net_proxy_mux) {
        SemaphoreHandle_t m = xSemaphoreCreateMutex();
        portENTER_CRITICAL(&s_net_mux_init);
        if (!s_net_proxy_mux) {
            s_net_proxy_mux = m;
            m = nullptr;
        }
        portEXIT_CRITICAL(&s_net_mux_init);
        if (m) vSemaphoreDelete(m);
    }
    return s_net_proxy_mux;
}

struct NetProxyGuard {
    SemaphoreHandle_t m = nullptr;
    NetProxyGuard() : m(get_net_proxy_mux()) {
        if (m) xSemaphoreTake(m, portMAX_DELAY);
    }
    ~NetProxyGuard() {
        if (m) xSemaphoreGive(m);
    }
};
#else
struct NetProxyGuard {
    NetProxyGuard() = default;
    ~NetProxyGuard() = default;
};
#endif
}  // namespace

EXT_RAM_BSS_ATTR NetProxy net_proxy;   /* v0.9.1: see io_engine.cpp for the rationale */

bool NetProxy::deepseek(const String& body, String& out_resp, int timeout_ms) {
    bool allowed = ai_enabled_;
#ifdef ESP_PLATFORM
    const cpet_config_t* cfg = config_store_global();
    if (cfg && !cfg->ai_enabled) allowed = false;
#endif
    if (!allowed) {
        out_resp = "";
        printf("[AI] 全局开关已关闭 (AI OFF)，已拦截云端请求\n");
        return false;
    }
    if (timeout_ms <= 0) timeout_ms = 45000;
    NetProxyGuard guard;

    const String safe_body = sanitize_utf8_json_str(body);
    JsonDocument req(PsramJsonAllocator::instance());
    req["req_id"]      = ++req_id_;
    req["method"]      = "POST";
    req["url"]         = ai_engine.endpoint();
    JsonObject h       = req["headers"].to<JsonObject>();
    h["Content-Type"]  = "application/json";
    String auth        = String("Bearer ") + ai_engine.api_key();
    h["Authorization"] = auth;
    req["body"]        = safe_body;
    req["timeout_ms"]  = timeout_ms;

    String reqstr;
    serializeJson(req, reqstr);

    /* (1) 下发请求 */
    if (!send_net_req(reqstr)) {
        ESP_LOGW("NET", "WRITE_NET_REQ 下发失败（PICO 是否在线？）");
        return false;
    }

    /* (2) 按 offset 分片拉取完整响应（支持 <=64 KB PSRAM 缓冲，见 HSPI_NET_RESP_MAX_BYTES）*/
    NetRespBuf resp_buf(HSPI_NET_RESP_MAX_BYTES + 1u);
    if (!resp_buf.ok()) {
        ESP_LOGW("NET", "响应缓冲分配失败 (%u B)", (unsigned)(HSPI_NET_RESP_MAX_BYTES + 1u));
        return false;
    }
    size_t n = 0;
    if (!poll_net_resp_chunked(resp_buf, n, timeout_ms, "")) {
        return false;
    }

    JsonDocument resp(PsramJsonAllocator::instance());
    DeserializationError jerr = deserializeJson(resp, (const char*)resp_buf.ptr, n);
    if (jerr) {
        ESP_LOGW("NET", "响应 JSON 解析失败（%u 字节, err=%s）", (unsigned)n, jerr.c_str());
        return false;
    }
    int st = resp["status"] | 0;
    out_resp = resp["body"] | "";
    if (st != 200) {
        const char* err_msg = resp["error"] | "";
        char safe_err[128];
        char safe_body[184];
        sanitize_for_log(err_msg, safe_err, sizeof(safe_err));
        sanitize_for_log(out_resp.c_str(), safe_body, sizeof(safe_body));
        ESP_LOGW("NET", "deepseek 失败: status=%d err=%s body=%.180s",
                 st, safe_err[0] ? safe_err : "-", safe_body[0] ? safe_body : "-");
        return false;
    }
    return true;
}

bool NetProxy::http_request(const char* method,
                            const char* url,
                            const char* headers_json,
                            const char* body,
                            String& out_resp,
                            int* out_status,
                            int timeout_ms) {
    if (out_status) *out_status = 0;
    if (!url || url[0] == '\0') return false;
    if (timeout_ms <= 0) timeout_ms = 45000;
    NetProxyGuard guard;

    JsonDocument req(PsramJsonAllocator::instance());
    req["req_id"]     = ++req_id_;
    req["method"]     = (method && method[0]) ? method : "GET";
    req["url"]        = url;
    req["body"]       = body ? body : "";
    req["timeout_ms"] = timeout_ms;

    if (headers_json && headers_json[0] != '\0') {
        JsonDocument hdoc(PsramJsonAllocator::instance());
        if (deserializeJson(hdoc, headers_json) == DeserializationError::Ok &&
            hdoc.is<JsonObjectConst>()) {
            req["headers"] = hdoc.as<JsonObjectConst>();
        }
    }

    String reqstr;
    serializeJson(req, reqstr);

    if (!send_net_req(reqstr)) {
        ESP_LOGW("NET", "http_request 下发失败（PICO 是否在线？）");
        return false;
    }

    NetRespBuf resp_buf(HSPI_NET_RESP_MAX_BYTES + 1u);
    if (!resp_buf.ok()) {
        ESP_LOGW("NET", "http_request 响应缓冲分配失败 (%u B)",
                 (unsigned)(HSPI_NET_RESP_MAX_BYTES + 1u));
        return false;
    }
    size_t n = 0;
    if (!poll_net_resp_chunked(resp_buf, n, timeout_ms, "http_request ")) {
        return false;
    }

    JsonDocument resp(PsramJsonAllocator::instance());
    DeserializationError jerr = deserializeJson(resp, (const char*)resp_buf.ptr, n);
    if (jerr) {
        ESP_LOGW("NET", "http_request 响应 JSON 解析失败（%u 字节, err=%s）",
                 (unsigned)n, jerr.c_str());
        return false;
    }
    int st = resp["status"] | 0;
    if (out_status) *out_status = st;
    out_resp = resp["body"] | "";
    if (st < 200 || st >= 300) {
        const char* err_msg = resp["error"] | "";
        char safe_err[128];
        char safe_body[184];
        sanitize_for_log(err_msg, safe_err, sizeof(safe_err));
        sanitize_for_log(out_resp.c_str(), safe_body, sizeof(safe_body));
        ESP_LOGW("NET", "http_request 失败: status=%d err=%s body=%.180s",
                 st, safe_err[0] ? safe_err : "-", safe_body[0] ? safe_body : "-");
        return false;
    }
    return true;
}
