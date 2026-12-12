/**
 * @file loc_share.cpp
 * @brief 校园好友多设备位置共享核心引擎实现（S3 + 宿主机可测）
 */

#include "loc_share.h"
#include "loc_e2ee.h"
#include "campus_map.h"

#ifdef CPET_HOST_TEST
#ifndef ARDUINOJSON_ENABLE_STD_STRING
#define ARDUINOJSON_ENABLE_STD_STRING 1
#endif
#ifndef ARDUINOJSON_ENABLE_ARDUINO_STRING
#define ARDUINOJSON_ENABLE_ARDUINO_STRING 0
#endif
#ifndef ARDUINOJSON_ENABLE_STD_STREAM
#define ARDUINOJSON_ENABLE_STD_STREAM 0
#endif
#ifndef ARDUINOJSON_ENABLE_PROGMEM
#define ARDUINOJSON_ENABLE_PROGMEM 0
#endif
#endif

#include <ArduinoJson.h>
#include <ctype.h>
#include <math.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#ifndef CPET_HOST_TEST
#include "net_proxy.h"
extern "C" {
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "pmic_tg28.h"
}
#include <time.h>
#else
#include <map>
#include <vector>
#endif

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEarthRadiusM = 6371000.0;
constexpr double kMetersPerDegLat = kEarthRadiusM * (kPi / 180.0);
constexpr uint32_t kFixBlobMagic = 0x4C464958u;   /* "LFIX" */
constexpr uint32_t kPeersBlobMagic = 0x4C504552u; /* "LPER" v1 兼容 */
constexpr uint32_t kPeersBlobV2Magic = 0x4C504532u; /* "LPE2" v2 含 X25519 公钥与防重放 seq */
constexpr uint32_t kPeersBlobV3Magic = 0x4C504533u; /* "LPE3" v3 含 PQC 混合 K_ab 与 SAS */
constexpr uint32_t kFuzzyEpochSec = 600u;         /* 10 分钟轮转一次模糊偏移 */
constexpr uint32_t kNvsFixSaveMinSec = 30u;
constexpr float kNvsFixSaveMinMoveM = 20.0f;
constexpr uint32_t kBootSeqStride = 10000u;
constexpr size_t kMaxPlaintextLen = 512u;

void* pq_alloc(size_t size) {
#ifndef CPET_HOST_TEST
    void* p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p) return p;
#endif
    return malloc(size);
}

void pq_free(void* ptr, size_t size) {
    if (!ptr) return;
    loc_e2ee_zeroize(ptr, size);
    free(ptr);
}

template <typename T>
struct HeapBuf {
    T*     ptr = nullptr;
    size_t count = 0;
    bool   zeroize = false;

    HeapBuf() = default;
    explicit HeapBuf(size_t n, bool zero_on_free = false) { (void)alloc(n, zero_on_free); }
    ~HeapBuf() { reset(); }

    HeapBuf(const HeapBuf&) = delete;
    HeapBuf& operator=(const HeapBuf&) = delete;

    bool alloc(size_t n = 1, bool zero_on_free = false) {
        reset();
        if (n == 0) return false;
        size_t bytes = sizeof(T) * n;
        void* raw = pq_alloc(bytes);
        if (!raw) return false;
        memset(raw, 0, bytes);
        ptr = static_cast<T*>(raw);
        count = n;
        zeroize = zero_on_free;
        return true;
    }

    void reset() {
        if (ptr) {
            if (zeroize) {
                loc_e2ee_zeroize(ptr, sizeof(T) * count);
            }
            free(ptr);
            ptr = nullptr;
            count = 0;
            zeroize = false;
        }
    }

    T* get() const { return ptr; }
    T* operator->() const { return ptr; }
    T& operator*() const { return *ptr; }
    T& operator[](size_t i) const { return ptr[i]; }
    explicit operator bool() const { return ptr != nullptr; }
};

#ifndef CPET_HOST_TEST
static const char* TAG = "LOC";
static const char* kNvsNs = "cpet_loc";
#endif

struct StoredFixBlob {
    uint32_t magic;
    uint32_t ts_sec;
    double   lat;
    double   lon;
};

struct StoredPeerItem {
    char device_id[LOC_DEVICE_ID_MAX];
    char pet_name[LOC_PET_NAME_MAX];
};

struct StoredPeersBlob {
    uint32_t       magic;
    uint8_t        count;
    uint8_t        reserved[3];
    StoredPeerItem items[LOC_MAX_PEERS];
};

struct StoredPeerItemV2 {
    char     device_id[LOC_DEVICE_ID_MAX];
    char     pet_name[LOC_PET_NAME_MAX];
    uint8_t  has_pubkey;
    uint8_t  reserved[3];
    uint8_t  pubkey[LOC_E2EE_KEY_BYTES];
    uint32_t rx_seq;
    char     last_msg[LOC_MSG_MAX];
    uint32_t last_msg_seq;
};

struct StoredPeersBlobV2 {
    uint32_t         magic;
    uint8_t          count;
    uint8_t          reserved[3];
    StoredPeerItemV2 items[LOC_MAX_PEERS];
};

struct StoredPeerItemV3 {
    char     device_id[LOC_DEVICE_ID_MAX];
    char     pet_name[LOC_PET_NAME_MAX];
    uint8_t  has_pubkey;
    uint8_t  has_pqc;
    uint8_t  has_session_key;
    uint8_t  reserved;
    uint8_t  pubkey[LOC_E2EE_KEY_BYTES];
    uint8_t  session_key[LOC_E2EE_KEY_BYTES];
    char     sas_code[LOC_SAS_MAX];
    uint32_t rx_seq;
    char     last_msg[LOC_MSG_MAX];
    uint32_t last_msg_seq;
};

struct StoredPeersBlobV3 {
    uint32_t         magic;
    uint8_t          count;
    uint8_t          reserved[3];
    StoredPeerItemV3 items[LOC_MAX_PEERS];
};

struct PeerRuntimeMeta {
    bool     was_nearby;
    uint32_t last_poke_sent_sec;
    bool     has_pubkey;
    uint8_t  pubkey[LOC_E2EE_KEY_BYTES];
    bool     has_pqc;
    bool     has_session_key;
    uint8_t  session_key[LOC_E2EE_KEY_BYTES];
    uint32_t rx_seq;
};

struct LocShareState {
    bool               initialized = false;
    loc_privacy_mode_t privacy = LOC_PRIVACY_FUZZY;

    char device_id[LOC_DEVICE_ID_MAX] = {0};
    char device_token[LOC_TOKEN_MAX] = {0};
    char pet_name[LOC_PET_NAME_MAX] = {0};
    char mood[LOC_MOOD_MAX] = {0};
    char server_url[LOC_URL_MAX] = {0};

    uint8_t  sk_self[LOC_E2EE_KEY_BYTES] = {0};
    uint8_t  pk_self[LOC_E2EE_KEY_BYTES] = {0};
    bool     has_self_keys = false;
    uint8_t  pq_seed[LOC_E2EE_PQ_SEED_BYTES] = {0};
    bool     has_pq_seed = false;
    uint8_t* pq_ek_cache = nullptr;
    uint32_t boot_gen = 1u;
    uint32_t local_tx_seq = 0u;

    char     pair_code[LOC_PAIR_CODE_LEN] = {0};
    uint32_t pair_code_expires_sec = 0;

    loc_fix_t live_fix = {};
    loc_fix_t last_known_fix = {};
    loc_fix_t sim_fix = {};
    bool      sim_fix_active = false;
    loc_gnss_diag_t gnss_diag = {};
    int8_t    self_floor = 0;
    uint32_t  last_nvs_fix_save_sec = 0;
    double    last_nvs_fix_lat = 0.0;
    double    last_nvs_fix_lon = 0.0;

    loc_wifi_fp_t wifi_fps[LOC_MAX_WIFI_FP] = {};
    size_t        wifi_fp_count = 0;

    LocPeer         peers[LOC_MAX_PEERS] = {};
    PeerRuntimeMeta peer_meta[LOC_MAX_PEERS] = {};
    size_t          peer_count = 0;

    loc_nearby_cb_t nearby_cb = nullptr;
    void*           nearby_ud = nullptr;
    loc_poke_cb_t   poke_cb = nullptr;
    void*           poke_ud = nullptr;
    loc_msg_cb_t    msg_cb = nullptr;
    void*           msg_ud = nullptr;

    uint32_t fuzz_nonce = 1u;
    uint32_t decrypt_fail_count = 0u;
    uint32_t replay_reject_count = 0u;
};

LocShareState g_loc;

void reset_loc_state(LocShareState* st) {
    if (!st) return;
    new (st) LocShareState{};
}

#ifndef CPET_HOST_TEST
SemaphoreHandle_t g_loc_mutex = nullptr;
#else
uint32_t              g_host_now_sec = 1700000000u;
bool                  g_host_aldo3_on = false;
loc_host_http_post_fn g_host_http_fn = nullptr;
void*                 g_host_http_ud = nullptr;

struct HostNvsStore {
    bool                         has_privacy = false;
    uint8_t                      privacy = LOC_PRIVACY_FUZZY;
    std::string                  token;
    std::string                  server_url;
    std::string                  pet_name;
    bool                         has_fix = false;
    StoredFixBlob                fix = {};
    bool                         has_peers_v2 = false;
    StoredPeersBlobV2            peers_v2 = {};
    bool                         has_peers_v3 = false;
    StoredPeersBlobV3            peers_v3 = {};
    bool                         has_e2ee_sk = false;
    uint8_t                      e2ee_sk[LOC_E2EE_KEY_BYTES] = {0};
    bool                         has_pq_seed = false;
    uint8_t                      pq_seed[LOC_E2EE_PQ_SEED_BYTES] = {0};
    uint32_t                     boot_gen = 0u;
};
HostNvsStore g_host_nvs;
#endif

void lock_state() {
#ifndef CPET_HOST_TEST
    if (!g_loc_mutex) {
        g_loc_mutex = xSemaphoreCreateMutex();
    }
    if (g_loc_mutex) {
        xSemaphoreTake(g_loc_mutex, portMAX_DELAY);
    }
#endif
}

void unlock_state() {
#ifndef CPET_HOST_TEST
    if (g_loc_mutex) {
        xSemaphoreGive(g_loc_mutex);
    }
#endif
}

size_t utf8_char_len(const unsigned char* s) {
    unsigned char b0 = s[0];
    if (b0 < 0x80u) return 1u;
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        return ((s[1] & 0xC0u) == 0x80u) ? 2u : 0u;
    }
    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        unsigned char b1 = s[1], b2 = s[2];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return 0u;
        if (b0 == 0xE0u && b1 < 0xA0u) return 0u;
        if (b0 == 0xEDu && b1 >= 0xA0u) return 0u;
        return 3u;
    }
    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        unsigned char b1 = s[1], b2 = s[2], b3 = s[3];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return 0u;
        if (b0 == 0xF0u && b1 < 0x90u) return 0u;
        if (b0 == 0xF4u && b1 > 0x8Fu) return 0u;
        return 4u;
    }
    return 0u;
}

void safe_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t w = 0;
    const unsigned char* p = (const unsigned char*)src;
    while (*p != '\0' && w + 1 < cap) {
        size_t clen = utf8_char_len(p);
        if (clen == 0u) {
            /* 跳过非法/被截断的 UTF-8 残字节，确保序列化 JSON 始终为合法 UTF-8 */
            p++;
            continue;
        }
        if (w + clen >= cap) {
            break;
        }
        for (size_t k = 0; k < clen; k++) {
            dst[w++] = (char)p[k];
        }
        p += clen;
    }
    dst[w] = '\0';
}

bool valid_lat_lon(double lat, double lon) {
    if (isnan(lat) || isnan(lon)) return false;
    if (lat < -90.0 || lat > 90.0) return false;
    if (lon < -180.0 || lon > 180.0) return false;
    if (fabs(lat) < 1e-7 && fabs(lon) < 1e-7) return false;
    return true;
}

uint32_t current_time_sec() {
#ifdef CPET_HOST_TEST
    return g_host_now_sec;
#else
    time_t now = time(nullptr);
    if (now > 1700000000) {
        return (uint32_t)now;
    }
    return (uint32_t)(esp_timer_get_time() / 1000000ULL);
#endif
}

void control_aldo3_rail(bool on) {
#ifdef CPET_HOST_TEST
    g_host_aldo3_on = on;
#else
    if (tg28_present()) {
        esp_err_t err = tg28_set_rail(TG28_RAIL_ALDO3, on);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "ALDO3 rail=%d failed: %d", (int)on, (int)err);
        }
    }
#endif
}

void generate_random_token(char* out, size_t cap) {
    if (!out || cap < 33) {
        if (out && cap > 0) out[0] = '\0';
        return;
    }
    uint8_t raw[16] = {0};
#ifdef CPET_HOST_TEST
    static uint32_t s_counter = 0xA5A51234u;
    uint64_t x = ((uint64_t)g_host_now_sec << 32) ^ (++s_counter * 2654435761ULL);
    for (size_t i = 0; i < sizeof(raw); i++) {
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        raw[i] = (uint8_t)((x * 0x2545F4914F6CDD1DULL) >> 56);
    }
#else
    esp_fill_random(raw, sizeof(raw));
#endif
    static const char kHex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(raw); i++) {
        out[i * 2] = kHex[(raw[i] >> 4) & 0x0Fu];
        out[i * 2 + 1] = kHex[raw[i] & 0x0Fu];
    }
    out[32] = '\0';
}

uint64_t fnv1a_64(const void* data, size_t len, uint64_t seed) {
    const uint8_t* p = (const uint8_t*)data;
    uint64_t h = 14695981039346656037ULL ^ seed;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

uint64_t splitmix64(uint64_t* state) {
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

/* ══════════════ NVS 持久化抽象 ══════════════ */

static bool is_corrupted_prompt_pet_name(const char* s) {
    if (!s || !s[0]) return false;
    static const char* const kPrefixes[3] = {
        "你现在有点走神",
        "你现在想说点什么",
        "你想起用户很久",
    };
    for (size_t i = 0; i < 3; ++i) {
        if (strncmp(s, kPrefixes[i], strlen(kPrefixes[i])) == 0) {
            return true;
        }
    }
    return false;
}

static const char* clean_peer_pet_name(const char* raw, const char* fallback) {
    if (raw && raw[0] && !is_corrupted_prompt_pet_name(raw)) {
        return raw;
    }
    if (is_corrupted_prompt_pet_name(raw)) {
        return "猫";
    }
    return (fallback && fallback[0]) ? fallback : "猫";
}

void load_peers_v3_into_state(LocShareState* st, const StoredPeersBlobV3* blob) {
    size_t cnt = blob->count;
    if (cnt > LOC_MAX_PEERS) cnt = LOC_MAX_PEERS;
    st->peer_count = cnt;
    for (size_t i = 0; i < cnt; i++) {
        const StoredPeerItemV3& src = blob->items[i];
        memset(&st->peers[i], 0, sizeof(st->peers[i]));
        memset(&st->peer_meta[i], 0, sizeof(st->peer_meta[i]));
        st->peers[i].active = true;
        st->peers[i].distance_m = -1.0f;
        safe_copy(st->peers[i].device_id, sizeof(st->peers[i].device_id), src.device_id);
        safe_copy(st->peers[i].pet_name, sizeof(st->peers[i].pet_name),
                  clean_peer_pet_name(src.pet_name, src.device_id));
        safe_copy(st->peers[i].bearing_dir, sizeof(st->peers[i].bearing_dir), "未知");
        safe_copy(st->peers[i].last_msg, sizeof(st->peers[i].last_msg), src.last_msg);
        st->peers[i].last_msg_seq = src.last_msg_seq;
        if (src.has_pubkey) {
            st->peer_meta[i].has_pubkey = true;
            memcpy(st->peer_meta[i].pubkey, src.pubkey, LOC_E2EE_KEY_BYTES);
        }
        if (src.has_pqc && src.has_session_key) {
            st->peer_meta[i].has_pqc = true;
            st->peer_meta[i].has_session_key = true;
            memcpy(st->peer_meta[i].session_key, src.session_key, LOC_E2EE_KEY_BYTES);
            st->peers[i].has_pqc = true;
            st->peers[i].has_e2ee = true;
            safe_copy(st->peers[i].sas_code, sizeof(st->peers[i].sas_code), src.sas_code);
        }
        st->peer_meta[i].rx_seq = src.rx_seq;
    }
}

void nvs_load_state(LocShareState* st) {
#ifdef CPET_HOST_TEST
    if (g_host_nvs.has_privacy && g_host_nvs.privacy <= LOC_PRIVACY_PRECISE) {
        st->privacy = (loc_privacy_mode_t)g_host_nvs.privacy;
    }
    if (!g_host_nvs.token.empty()) {
        safe_copy(st->device_token, sizeof(st->device_token), g_host_nvs.token.c_str());
    }
    if (!g_host_nvs.server_url.empty() && st->server_url[0] == '\0') {
        safe_copy(st->server_url, sizeof(st->server_url), g_host_nvs.server_url.c_str());
    }
    if (!g_host_nvs.pet_name.empty() && st->pet_name[0] == '\0') {
        safe_copy(st->pet_name, sizeof(st->pet_name), g_host_nvs.pet_name.c_str());
    }
    if (g_host_nvs.has_e2ee_sk) {
        memcpy(st->sk_self, g_host_nvs.e2ee_sk, LOC_E2EE_KEY_BYTES);
        if (loc_e2ee_pub_from_priv(st->sk_self, st->pk_self)) {
            st->has_self_keys = true;
        }
    }
    if (g_host_nvs.has_pq_seed) {
        memcpy(st->pq_seed, g_host_nvs.pq_seed, LOC_E2EE_PQ_SEED_BYTES);
        st->has_pq_seed = true;
    }
    st->boot_gen = g_host_nvs.boot_gen;
    if (g_host_nvs.has_fix && g_host_nvs.fix.magic == kFixBlobMagic &&
        valid_lat_lon(g_host_nvs.fix.lat, g_host_nvs.fix.lon)) {
        st->last_known_fix.valid = true;
        st->last_known_fix.lat = g_host_nvs.fix.lat;
        st->last_known_fix.lon = g_host_nvs.fix.lon;
        st->last_known_fix.timestamp_sec = g_host_nvs.fix.ts_sec;
        st->last_known_fix.is_cached = true;
    }
    if (g_host_nvs.has_peers_v3 && g_host_nvs.peers_v3.magic == kPeersBlobV3Magic) {
        load_peers_v3_into_state(st, &g_host_nvs.peers_v3);
    } else if (g_host_nvs.has_peers_v2 && g_host_nvs.peers_v2.magic == kPeersBlobV2Magic) {
        size_t cnt = g_host_nvs.peers_v2.count;
        if (cnt > LOC_MAX_PEERS) cnt = LOC_MAX_PEERS;
        st->peer_count = cnt;
        for (size_t i = 0; i < cnt; i++) {
            const StoredPeerItemV2& src = g_host_nvs.peers_v2.items[i];
            memset(&st->peers[i], 0, sizeof(st->peers[i]));
            memset(&st->peer_meta[i], 0, sizeof(st->peer_meta[i]));
            st->peers[i].active = true;
            st->peers[i].distance_m = -1.0f;
            safe_copy(st->peers[i].device_id, sizeof(st->peers[i].device_id), src.device_id);
            safe_copy(st->peers[i].pet_name, sizeof(st->peers[i].pet_name),
                      clean_peer_pet_name(src.pet_name, src.device_id));
            safe_copy(st->peers[i].bearing_dir, sizeof(st->peers[i].bearing_dir), "未知");
            safe_copy(st->peers[i].last_msg, sizeof(st->peers[i].last_msg), src.last_msg);
            st->peers[i].last_msg_seq = src.last_msg_seq;
            if (src.has_pubkey) {
                st->peer_meta[i].has_pubkey = true;
                memcpy(st->peer_meta[i].pubkey, src.pubkey, LOC_E2EE_KEY_BYTES);
            }
            st->peer_meta[i].rx_seq = src.rx_seq;
        }
    }
#else
    nvs_handle_t nh;
    if (nvs_open(kNvsNs, NVS_READONLY, &nh) != ESP_OK) {
        return;
    }
    uint8_t priv = 0;
    if (nvs_get_u8(nh, "privacy", &priv) == ESP_OK && priv <= LOC_PRIVACY_PRECISE) {
        st->privacy = (loc_privacy_mode_t)priv;
    }
    size_t len = sizeof(st->device_token);
    if (nvs_get_str(nh, "token", st->device_token, &len) != ESP_OK) {
        st->device_token[0] = '\0';
    }
    if (st->server_url[0] == '\0') {
        len = sizeof(st->server_url);
        if (nvs_get_str(nh, "srv_url", st->server_url, &len) != ESP_OK) {
            st->server_url[0] = '\0';
        }
    }
    if (st->pet_name[0] == '\0') {
        char raw_name[LOC_PET_NAME_MAX] = {0};
        len = sizeof(raw_name);
        if (nvs_get_str(nh, "pet_name", raw_name, &len) == ESP_OK) {
            safe_copy(st->pet_name, sizeof(st->pet_name), raw_name);
        } else {
            st->pet_name[0] = '\0';
        }
    }
    len = LOC_E2EE_KEY_BYTES;
    if (nvs_get_blob(nh, "e2ee_sk", st->sk_self, &len) == ESP_OK && len == LOC_E2EE_KEY_BYTES) {
        if (loc_e2ee_pub_from_priv(st->sk_self, st->pk_self)) {
            st->has_self_keys = true;
        }
    }
    len = LOC_E2EE_PQ_SEED_BYTES;
    if (nvs_get_blob(nh, "pq_seed", st->pq_seed, &len) == ESP_OK && len == LOC_E2EE_PQ_SEED_BYTES) {
        st->has_pq_seed = true;
    }
    uint32_t bg = 0;
    if (nvs_get_u32(nh, "boot_gen", &bg) == ESP_OK) {
        st->boot_gen = bg;
    }
    StoredFixBlob fblob = {};
    len = sizeof(fblob);
    if (nvs_get_blob(nh, "fix_blob", &fblob, &len) == ESP_OK &&
        len == sizeof(fblob) && fblob.magic == kFixBlobMagic &&
        valid_lat_lon(fblob.lat, fblob.lon)) {
        st->last_known_fix.valid = true;
        st->last_known_fix.lat = fblob.lat;
        st->last_known_fix.lon = fblob.lon;
        st->last_known_fix.timestamp_sec = fblob.ts_sec;
        st->last_known_fix.is_cached = true;
    }
    bool loaded_peers = false;
    StoredPeersBlobV3* pblob3 = (StoredPeersBlobV3*)pq_alloc(sizeof(StoredPeersBlobV3));
    if (pblob3) {
        memset(pblob3, 0, sizeof(*pblob3));
        len = sizeof(*pblob3);
        if (nvs_get_blob(nh, "peers_v3", pblob3, &len) == ESP_OK &&
            len == sizeof(*pblob3) && pblob3->magic == kPeersBlobV3Magic) {
            load_peers_v3_into_state(st, pblob3);
            loaded_peers = true;
        }
        pq_free(pblob3, sizeof(*pblob3));
    }
    if (!loaded_peers) {
        StoredPeersBlobV2* pblob2 = (StoredPeersBlobV2*)pq_alloc(sizeof(StoredPeersBlobV2));
        if (pblob2) {
            memset(pblob2, 0, sizeof(*pblob2));
            len = sizeof(*pblob2);
            if (nvs_get_blob(nh, "peers_v2", pblob2, &len) == ESP_OK &&
                len == sizeof(*pblob2) && pblob2->magic == kPeersBlobV2Magic) {
                size_t cnt = pblob2->count;
                if (cnt > LOC_MAX_PEERS) cnt = LOC_MAX_PEERS;
                st->peer_count = cnt;
                for (size_t i = 0; i < cnt; i++) {
                    const StoredPeerItemV2& src = pblob2->items[i];
                    memset(&st->peers[i], 0, sizeof(st->peers[i]));
                    memset(&st->peer_meta[i], 0, sizeof(st->peer_meta[i]));
                    st->peers[i].active = true;
                    st->peers[i].distance_m = -1.0f;
                    safe_copy(st->peers[i].device_id, sizeof(st->peers[i].device_id), src.device_id);
                    safe_copy(st->peers[i].pet_name, sizeof(st->peers[i].pet_name), src.pet_name);
                    safe_copy(st->peers[i].bearing_dir, sizeof(st->peers[i].bearing_dir), "未知");
                    safe_copy(st->peers[i].last_msg, sizeof(st->peers[i].last_msg), src.last_msg);
                    st->peers[i].last_msg_seq = src.last_msg_seq;
                    if (src.has_pubkey) {
                        st->peer_meta[i].has_pubkey = true;
                        memcpy(st->peer_meta[i].pubkey, src.pubkey, LOC_E2EE_KEY_BYTES);
                    }
                    st->peer_meta[i].rx_seq = src.rx_seq;
                }
                loaded_peers = true;
            }
            pq_free(pblob2, sizeof(*pblob2));
        }
    }
    if (!loaded_peers) {
        HeapBuf<StoredPeersBlob> pblob(1, false);
        if (pblob) {
            len = sizeof(StoredPeersBlob);
            if (nvs_get_blob(nh, "peers_blob", pblob.get(), &len) == ESP_OK &&
                len == sizeof(StoredPeersBlob) && pblob->magic == kPeersBlobMagic) {
                size_t cnt = pblob->count;
                if (cnt > LOC_MAX_PEERS) cnt = LOC_MAX_PEERS;
                st->peer_count = cnt;
                for (size_t i = 0; i < cnt; i++) {
                    memset(&st->peers[i], 0, sizeof(st->peers[i]));
                    st->peers[i].active = true;
                    st->peers[i].distance_m = -1.0f;
                    safe_copy(st->peers[i].device_id, sizeof(st->peers[i].device_id),
                              pblob->items[i].device_id);
                    safe_copy(st->peers[i].pet_name, sizeof(st->peers[i].pet_name),
                              clean_peer_pet_name(pblob->items[i].pet_name, pblob->items[i].device_id));
                    safe_copy(st->peers[i].bearing_dir, sizeof(st->peers[i].bearing_dir), "未知");
                }
            }
        }
    }
    nvs_close(nh);
#endif
}

void nvs_save_e2ee_sk(const uint8_t sk[LOC_E2EE_KEY_BYTES]) {
#ifdef CPET_HOST_TEST
    g_host_nvs.has_e2ee_sk = true;
    memcpy(g_host_nvs.e2ee_sk, sk, LOC_E2EE_KEY_BYTES);
#else
    nvs_handle_t nh;
    if (nvs_open(kNvsNs, NVS_READWRITE, &nh) == ESP_OK) {
        nvs_set_blob(nh, "e2ee_sk", sk, LOC_E2EE_KEY_BYTES);
        nvs_commit(nh);
        nvs_close(nh);
    }
#endif
}

void nvs_save_pq_seed(const uint8_t seed[LOC_E2EE_PQ_SEED_BYTES]) {
#ifdef CPET_HOST_TEST
    g_host_nvs.has_pq_seed = true;
    memcpy(g_host_nvs.pq_seed, seed, LOC_E2EE_PQ_SEED_BYTES);
#else
    nvs_handle_t nh;
    if (nvs_open(kNvsNs, NVS_READWRITE, &nh) == ESP_OK) {
        nvs_set_blob(nh, "pq_seed", seed, LOC_E2EE_PQ_SEED_BYTES);
        nvs_commit(nh);
        nvs_close(nh);
    }
#endif
}

void nvs_save_boot_gen(uint32_t boot_gen) {
#ifdef CPET_HOST_TEST
    g_host_nvs.boot_gen = boot_gen;
#else
    nvs_handle_t nh;
    if (nvs_open(kNvsNs, NVS_READWRITE, &nh) == ESP_OK) {
        nvs_set_u32(nh, "boot_gen", boot_gen);
        nvs_commit(nh);
        nvs_close(nh);
    }
#endif
}

void nvs_save_privacy(loc_privacy_mode_t mode) {
#ifdef CPET_HOST_TEST
    g_host_nvs.has_privacy = true;
    g_host_nvs.privacy = (uint8_t)mode;
#else
    nvs_handle_t nh;
    if (nvs_open(kNvsNs, NVS_READWRITE, &nh) == ESP_OK) {
        nvs_set_u8(nh, "privacy", (uint8_t)mode);
        nvs_commit(nh);
        nvs_close(nh);
    }
#endif
}

void nvs_save_token(const char* token) {
#ifdef CPET_HOST_TEST
    g_host_nvs.token = token ? token : "";
#else
    nvs_handle_t nh;
    if (nvs_open(kNvsNs, NVS_READWRITE, &nh) == ESP_OK) {
        nvs_set_str(nh, "token", token ? token : "");
        nvs_commit(nh);
        nvs_close(nh);
    }
#endif
}

void nvs_save_str(const char* key, const char* val) {
#ifdef CPET_HOST_TEST
    if (strcmp(key, "srv_url") == 0) g_host_nvs.server_url = val ? val : "";
    else if (strcmp(key, "pet_name") == 0) g_host_nvs.pet_name = val ? val : "";
#else
    nvs_handle_t nh;
    if (nvs_open(kNvsNs, NVS_READWRITE, &nh) == ESP_OK) {
        nvs_set_str(nh, key, val ? val : "");
        nvs_commit(nh);
        nvs_close(nh);
    }
#endif
}

void nvs_save_fix(const loc_fix_t* fix) {
    if (!fix || !fix->valid) return;
    StoredFixBlob blob = {};
    blob.magic = kFixBlobMagic;
    blob.ts_sec = fix->timestamp_sec;
    blob.lat = fix->lat;
    blob.lon = fix->lon;
#ifdef CPET_HOST_TEST
    g_host_nvs.has_fix = true;
    g_host_nvs.fix = blob;
#else
    nvs_handle_t nh;
    if (nvs_open(kNvsNs, NVS_READWRITE, &nh) == ESP_OK) {
        nvs_set_blob(nh, "fix_blob", &blob, sizeof(blob));
        nvs_commit(nh);
        nvs_close(nh);
    }
#endif
}

void nvs_save_peers(const LocPeer* peers, const PeerRuntimeMeta* meta, size_t count) {
    StoredPeersBlobV3* blob = (StoredPeersBlobV3*)pq_alloc(sizeof(StoredPeersBlobV3));
    if (!blob) return;
    memset(blob, 0, sizeof(*blob));
    blob->magic = kPeersBlobV3Magic;
    size_t n = (count > LOC_MAX_PEERS) ? LOC_MAX_PEERS : count;
    blob->count = (uint8_t)n;
    for (size_t i = 0; i < n; i++) {
        safe_copy(blob->items[i].device_id, sizeof(blob->items[i].device_id), peers[i].device_id);
        safe_copy(blob->items[i].pet_name, sizeof(blob->items[i].pet_name), peers[i].pet_name);
        if (meta && meta[i].has_pubkey) {
            blob->items[i].has_pubkey = 1u;
            memcpy(blob->items[i].pubkey, meta[i].pubkey, LOC_E2EE_KEY_BYTES);
        }
        if (meta && meta[i].has_pqc && meta[i].has_session_key) {
            blob->items[i].has_pqc = 1u;
            blob->items[i].has_session_key = 1u;
            memcpy(blob->items[i].session_key, meta[i].session_key, LOC_E2EE_KEY_BYTES);
            safe_copy(blob->items[i].sas_code, sizeof(blob->items[i].sas_code), peers[i].sas_code);
        }
        if (meta) {
            blob->items[i].rx_seq = meta[i].rx_seq;
        }
        safe_copy(blob->items[i].last_msg, sizeof(blob->items[i].last_msg), peers[i].last_msg);
        blob->items[i].last_msg_seq = peers[i].last_msg_seq;
    }
#ifdef CPET_HOST_TEST
    g_host_nvs.has_peers_v3 = true;
    g_host_nvs.peers_v3 = *blob;
#else
    nvs_handle_t nh;
    if (nvs_open(kNvsNs, NVS_READWRITE, &nh) == ESP_OK) {
        nvs_set_blob(nh, "peers_v3", blob, sizeof(*blob));
        nvs_commit(nh);
        nvs_close(nh);
    }
#endif
    pq_free(blob, sizeof(*blob));
}

/* ══════════════ HTTP POST 传输层 ══════════════ */

bool post_json(const char* path, const char* body_json, std::string& out_resp, int* out_status) {
    if (out_status) *out_status = 0;
    if (g_loc.server_url[0] == '\0') return false;

    HeapBuf<char> url(LOC_URL_MAX + 32, false);
    if (!url) return false;
    size_t ulen = strlen(g_loc.server_url);
    bool has_slash = (ulen > 0 && g_loc.server_url[ulen - 1] == '/');
    const char* p = (has_slash && path[0] == '/') ? (path + 1) : path;
    snprintf(url.get(), LOC_URL_MAX + 32, "%s%s", g_loc.server_url, p);

    JsonDocument hdr_doc;
    hdr_doc["Content-Type"] = "application/json";
    hdr_doc["X-Device-Token"] = g_loc.device_token;
    std::string headers_str;
    serializeJson(hdr_doc, headers_str);

#ifdef CPET_HOST_TEST
    if (!g_host_http_fn) return false;
    std::vector<char> buf(8192, 0);
    int st = 0;
    bool ok = g_host_http_fn(url.get(), headers_str.c_str(), body_json, buf.data(), buf.size(), &st, g_host_http_ud);
    if (out_status) *out_status = st;
    out_resp.assign(buf.data());
    return ok;
#else
    String resp_str;
    int st = 0;
    bool ok = net_proxy.http_request("POST", url.get(), headers_str.c_str(), body_json,
                                     resp_str, &st, LOC_DEFAULT_HTTP_TIMEOUT_MS);
    if (!ok && st != 0) {
        ESP_LOGW(TAG, "POST %s -> HTTP %d", path, st);
    }
    if (out_status) *out_status = st;
    out_resp.assign(resp_str.c_str(), resp_str.size());
    return ok;
#endif
}

bool effective_fix_locked(loc_fix_t* out_fix) {
    if (!out_fix) return false;
    memset(out_fix, 0, sizeof(*out_fix));
    uint32_t now_s = current_time_sec();

    if (g_loc.sim_fix_active && valid_lat_lon(g_loc.sim_fix.lat, g_loc.sim_fix.lon)) {
        *out_fix = g_loc.sim_fix;
        out_fix->valid = true;
        out_fix->is_cached = false;
        out_fix->cache_age_sec = 0;
        return true;
    }
    if (g_loc.live_fix.valid && valid_lat_lon(g_loc.live_fix.lat, g_loc.live_fix.lon)) {
        *out_fix = g_loc.live_fix;
        out_fix->valid = true;
        out_fix->is_cached = false;
        out_fix->cache_age_sec = 0;
        return true;
    }
    if (g_loc.last_known_fix.valid && valid_lat_lon(g_loc.last_known_fix.lat, g_loc.last_known_fix.lon)) {
        *out_fix = g_loc.last_known_fix;
        out_fix->valid = true;
        out_fix->is_cached = true;
        out_fix->cache_age_sec = (now_s >= g_loc.last_known_fix.timestamp_sec)
                                     ? (now_s - g_loc.last_known_fix.timestamp_sec)
                                     : 0u;
        return true;
    }
    return false;
}

int find_peer_index_locked(const char* device_id) {
    if (!device_id || device_id[0] == '\0') return -1;
    for (size_t i = 0; i < g_loc.peer_count && i < LOC_MAX_PEERS; i++) {
        if (g_loc.peers[i].active && strcmp(g_loc.peers[i].device_id, device_id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

uint32_t next_tx_seq_locked() {
    g_loc.local_tx_seq++;
    if (g_loc.local_tx_seq >= kBootSeqStride) {
        g_loc.boot_gen++;
        g_loc.local_tx_seq = 1u;
        nvs_save_boot_gen(g_loc.boot_gen);
    }
    return g_loc.boot_gen * kBootSeqStride + g_loc.local_tx_seq;
}

bool bind_peer_pubkey_bytes_locked(LocPeer* peer, PeerRuntimeMeta* meta,
                                   const uint8_t pk_bytes[LOC_E2EE_KEY_BYTES],
                                   bool* out_newly_pinned) {
    if (!peer || !meta || !pk_bytes || !g_loc.has_self_keys) return false;
    if (out_newly_pinned) *out_newly_pinned = false;

    if (meta->has_pubkey) {
        /* 已锁定该好友公钥：若服务器返回不一致的公钥，拒绝替换（防中间人攻击） */
        if (memcmp(meta->pubkey, pk_bytes, LOC_E2EE_KEY_BYTES) != 0) {
#ifndef CPET_HOST_TEST
            ESP_LOGW(TAG, "⚠️ E2EE pubkey mismatch for %s (MITM rejected)", peer->device_id);
#endif
            return false;
        }
    } else {
        memcpy(meta->pubkey, pk_bytes, LOC_E2EE_KEY_BYTES);
        meta->has_pubkey = true;
        if (out_newly_pinned) *out_newly_pinned = true;
    }

    if (meta->has_pqc && meta->has_session_key && peer->sas_code[0] != '\0') {
        peer->has_pqc = true;
        peer->has_e2ee = true;
        return true;
    }

    if (!meta->has_session_key) {
        if (!loc_e2ee_derive_session_key(g_loc.sk_self, meta->pubkey, meta->session_key)) {
            meta->has_session_key = false;
            peer->has_e2ee = false;
            return false;
        }
        meta->has_session_key = true;
    }
    if (!loc_e2ee_compute_sas(g_loc.pk_self, meta->pubkey, peer->sas_code)) {
        peer->has_e2ee = false;
        return false;
    }
    peer->has_pqc = false;
    peer->has_e2ee = true;
    return true;
}

bool bind_peer_pubkey_b64_locked(LocPeer* peer, PeerRuntimeMeta* meta,
                                 const char* pk_b64, bool* out_newly_pinned) {
    if (!pk_b64 || pk_b64[0] == '\0') return false;
    uint8_t pk_bytes[LOC_E2EE_KEY_BYTES];
    size_t pk_len = 0;
    if (!loc_e2ee_b64_decode(pk_b64, strlen(pk_b64), pk_bytes, sizeof(pk_bytes), &pk_len) ||
        pk_len != LOC_E2EE_KEY_BYTES) {
        return false;
    }
    return bind_peer_pubkey_bytes_locked(peer, meta, pk_bytes, out_newly_pinned);
}

void derive_loaded_peer_keys_locked(LocShareState* st) {
    if (!st->has_self_keys) return;
    for (size_t i = 0; i < st->peer_count && i < LOC_MAX_PEERS; i++) {
        if (st->peer_meta[i].has_pubkey) {
            bool dummy = false;
            (void)bind_peer_pubkey_bytes_locked(&st->peers[i], &st->peer_meta[i],
                                                st->peer_meta[i].pubkey, &dummy);
        }
    }
}

bool encrypt_peer_envelope_locked(size_t peer_idx,
                                  double lat, double lon, double alt,
                                  bool is_cached, const char* mood,
                                  const char* msg, uint32_t seq,
                                  char* out_nonce_b64, size_t nonce_cap,
                                  char* out_ct_b64, size_t ct_cap,
                                  char* out_tag_b64, size_t tag_cap) {
    if (peer_idx >= g_loc.peer_count || !g_loc.peer_meta[peer_idx].has_session_key) {
        return false;
    }
    const LocPeer& peer = g_loc.peers[peer_idx];
    const PeerRuntimeMeta& meta = g_loc.peer_meta[peer_idx];

    JsonDocument pt_doc;
    pt_doc["lat"] = lat;
    pt_doc["lon"] = lon;
    pt_doc["alt"] = alt;
    pt_doc["cached"] = is_cached;
    pt_doc["mood"] = (mood && mood[0]) ? mood : "happy";
    pt_doc["msg"] = msg ? msg : "";
    pt_doc["seq"] = seq;
    if (g_loc.self_floor != 0) {
        pt_doc["fl"] = (int)g_loc.self_floor;
    }

    std::string pt_str;
    serializeJson(pt_doc, pt_str);
    if (pt_str.empty() || pt_str.size() > kMaxPlaintextLen) {
        if (!pt_str.empty()) loc_e2ee_zeroize(&pt_str[0], pt_str.size());
        return false;
    }

    char aad[64];
    size_t aad_len = 0;
    if (!loc_e2ee_format_aad(g_loc.device_id, peer.device_id, aad, sizeof(aad), &aad_len)) {
        loc_e2ee_zeroize(&pt_str[0], pt_str.size());
        return false;
    }

    HeapBuf<uint8_t> ct_buf(kMaxPlaintextLen, true);
    if (!ct_buf) {
        loc_e2ee_zeroize(&pt_str[0], pt_str.size());
        return false;
    }

    uint8_t nonce[LOC_E2EE_NONCE_BYTES];
    uint8_t tag[LOC_E2EE_TAG_BYTES];
    bool ok = loc_e2ee_aead_encrypt(meta.session_key, aad, aad_len,
                                    (const uint8_t*)pt_str.data(), pt_str.size(),
                                    nonce, ct_buf.get(), tag);
    size_t pt_len = pt_str.size();
    loc_e2ee_zeroize(&pt_str[0], pt_str.size());
    if (!ok) {
        return false;
    }

    bool enc_ok =
        loc_e2ee_b64_encode(nonce, sizeof(nonce), out_nonce_b64, nonce_cap) &&
        loc_e2ee_b64_encode(ct_buf.get(), pt_len, out_ct_b64, ct_cap) &&
        loc_e2ee_b64_encode(tag, sizeof(tag), out_tag_b64, tag_cap);
    return enc_ok;
}

/* ══════════════ NMEA 轻量解析辅助 ══════════════ */

bool verify_nmea_checksum(const char* line, size_t len) {
    if (!line || len < 6 || line[0] != '$') return false;
    const char* star = (const char*)memchr(line, '*', len);
    if (!star) return true; /* 无校验和字段时宽容放行 */
    size_t star_pos = (size_t)(star - line);
    if (star_pos + 3 > len) return false;
    uint8_t calc = 0;
    for (size_t i = 1; i < star_pos; i++) {
        calc ^= (uint8_t)line[i];
    }
    auto hex_val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    int hi = hex_val(star[1]);
    int lo = hex_val(star[2]);
    if (hi < 0 || lo < 0) return false;
    return calc == (uint8_t)((hi << 4) | lo);
}

bool parse_nmea_coord(const char* val, const char* hemi, bool is_lon, double* out_deg) {
    if (!val || !val[0] || !hemi || !hemi[0] || !out_deg) return false;
    double raw = strtod(val, nullptr);
    int deg_digits = is_lon ? 3 : 2;
    (void)deg_digits;
    int deg = (int)(raw / 100.0);
    double min = raw - (double)deg * 100.0;
    if (min < 0.0 || min >= 60.0) return false;
    double d = (double)deg + min / 60.0;
    char h = (char)toupper((unsigned char)hemi[0]);
    if (h == 'S' || h == 'W') d = -d;
    else if (h != 'N' && h != 'E') return false;
    *out_deg = d;
    return true;
}

size_t split_csv_fields(char* buf, char* fields[], size_t max_fields) {
    size_t count = 0;
    char* p = buf;
    while (count < max_fields) {
        fields[count++] = p;
        char* comma = strchr(p, ',');
        if (!comma) break;
        *comma = '\0';
        p = comma + 1;
    }
    return count;
}

struct SyncBuildScratch {
    char      pk_b64[LOC_E2EE_PK_B64_MAX];
    loc_fix_t fix;
    char      nonce_b64[LOC_E2EE_NONCE_B64_MAX];
    char      ct_b64[800];
    char      tag_b64[LOC_E2EE_TAG_B64_MAX];
};

struct SyncParseScratch {
    LocPeer         nearby_events[LOC_MAX_PEERS];
    LocPeer         poke_events[LOC_MAX_PEERS];
    LocPeer         msg_events[LOC_MAX_PEERS];
    LocPeer         next_peers[LOC_MAX_PEERS];
    PeerRuntimeMeta next_meta[LOC_MAX_PEERS];
    bool            prev_nearby_arr[LOC_MAX_PEERS];
    uint8_t         ct_buf[kMaxPlaintextLen];
    uint8_t         pt_buf[kMaxPlaintextLen + 1];
    uint8_t         nonce[LOC_E2EE_NONCE_BYTES];
    uint8_t         tag[LOC_E2EE_TAG_BYTES];
    uint8_t         peer_pk[LOC_E2EE_KEY_BYTES];
    uint8_t         ss_x[LOC_E2EE_KEY_BYTES];
    uint8_t         ss_pq[LOC_E2EE_PQ_SS_BYTES];
    uint8_t         kab[LOC_E2EE_KEY_BYTES];
    char            pq_sas[LOC_SAS_MAX];
    char            aad[64];
};

struct AddFriendScratch {
    char    pk_b64[LOC_E2EE_PK_B64_MAX];
    uint8_t sk_copy[LOC_E2EE_KEY_BYTES];
    uint8_t pqc_pk_peer[LOC_E2EE_KEY_BYTES];
    uint8_t pqc_kab[LOC_E2EE_KEY_BYTES];
    char    pqc_sas[LOC_SAS_MAX];
    uint8_t ss_x[LOC_E2EE_KEY_BYTES];
    uint8_t ss_pq[LOC_E2EE_PQ_SS_BYTES];
    uint8_t chk_pk[LOC_E2EE_KEY_BYTES];
};

struct SendMsgScratch {
    char      clean_msg[LOC_MSG_MAX];
    loc_fix_t fix;
    char      nonce_b64[LOC_E2EE_NONCE_B64_MAX];
    char      ct_b64[800];
    char      tag_b64[LOC_E2EE_TAG_B64_MAX];
};

} /* namespace */

/* ══════════════ 纯逻辑地理与模糊偏移实现 ══════════════ */

extern "C" float loc_haversine_distance_m(double lat1, double lon1, double lat2, double lon2) {
    if (fabs(lat1 - lat2) < 1e-12 && fabs(lon1 - lon2) < 1e-12) {
        return 0.0f;
    }
    double r1 = lat1 * (kPi / 180.0);
    double r2 = lat2 * (kPi / 180.0);
    double dlat = (lat2 - lat1) * (kPi / 180.0);
    double dlon = (lon2 - lon1) * (kPi / 180.0);
    double sin_dlat = sin(dlat * 0.5);
    double sin_dlon = sin(dlon * 0.5);
    double a = sin_dlat * sin_dlat + cos(r1) * cos(r2) * sin_dlon * sin_dlon;
    if (a < 0.0) a = 0.0;
    if (a > 1.0) a = 1.0;
    double c = 2.0 * atan2(sqrt(a), sqrt(1.0 - a));
    return (float)(kEarthRadiusM * c);
}

extern "C" uint16_t loc_bearing_deg(double lat1, double lon1, double lat2, double lon2) {
    if (fabs(lat1 - lat2) < 1e-12 && fabs(lon1 - lon2) < 1e-12) {
        return 0u;
    }
    double phi1 = lat1 * (kPi / 180.0);
    double phi2 = lat2 * (kPi / 180.0);
    double dlam = (lon2 - lon1) * (kPi / 180.0);
    double y = sin(dlam) * cos(phi2);
    double x = cos(phi1) * sin(phi2) - sin(phi1) * cos(phi2) * cos(dlam);
    double deg = fmod(atan2(y, x) * (180.0 / kPi) + 360.0, 360.0);
    int b = (int)lround(deg) % 360;
    if (b < 0) b += 360;
    return (uint16_t)b;
}

extern "C" const char* loc_bearing_dir_cn(uint16_t bearing_deg) {
    static const char* kDirs[8] = {
        "北", "东北", "东", "东南", "南", "西南", "西", "西北"
    };
    uint16_t b = (uint16_t)(bearing_deg % 360u);
    uint16_t idx = (uint16_t)(((b + 22u) / 45u) % 8u);
    return kDirs[idx];
}

extern "C" void loc_apply_fuzzy_offset(double lat, double lon, uint64_t seed,
                                       double* out_lat, double* out_lon) {
    if (!out_lat || !out_lon) return;
    uint64_t state = seed ^ 0x4C4F4346555A5A31ULL;
    uint64_t r1 = splitmix64(&state);
    uint64_t r2 = splitmix64(&state);

    double u1 = (double)(r1 >> 11) * (1.0 / 9007199254740992.0); /* [0, 1) */
    double u2 = (double)(r2 >> 11) * (1.0 / 9007199254740992.0);

    /* 半径落在 [25m, 149.5m]，既不暴露中心点又严格保证 <= 150m */
    double radius_m = 25.0 + 124.5 * sqrt(u1);
    double theta = 2.0 * kPi * u2;

    double d_north = radius_m * cos(theta);
    double d_east = radius_m * sin(theta);

    double cos_lat = cos(lat * (kPi / 180.0));
    if (fabs(cos_lat) < 0.01) cos_lat = (cos_lat >= 0.0) ? 0.01 : -0.01;

    double new_lat = lat + d_north / kMetersPerDegLat;
    double new_lon = lon + d_east / (kMetersPerDegLat * cos_lat);
    if (new_lat > 90.0) new_lat = 90.0;
    if (new_lat < -90.0) new_lat = -90.0;
    if (new_lon > 180.0) new_lon -= 360.0;
    if (new_lon < -180.0) new_lon += 360.0;

    *out_lat = new_lat;
    *out_lon = new_lon;
}

/* ══════════════ 生命周期与配置 ══════════════ */

extern "C" loc_status_t loc_share_init(const loc_share_config_t* cfg) {
    lock_state();
    if (g_loc.pq_ek_cache) {
        pq_free(g_loc.pq_ek_cache, LOC_E2EE_PQ_EK_BYTES);
        g_loc.pq_ek_cache = nullptr;
    }
    reset_loc_state(&g_loc);
    g_loc.privacy = (cfg && cfg->has_default_privacy) ? cfg->default_privacy : LOC_PRIVACY_FUZZY;
    safe_copy(g_loc.mood, sizeof(g_loc.mood), "happy");

    if (cfg && cfg->device_id_override && cfg->device_id_override[0] != '\0') {
        safe_copy(g_loc.device_id, sizeof(g_loc.device_id), cfg->device_id_override);
    } else {
#ifdef CPET_HOST_TEST
        safe_copy(g_loc.device_id, sizeof(g_loc.device_id), "CP-HOST00000001");
#else
        uint8_t mac[6] = {0};
        if (esp_efuse_mac_get_default(mac) == ESP_OK) {
            snprintf(g_loc.device_id, sizeof(g_loc.device_id),
                     "CP-%02X%02X%02X%02X%02X%02X",
                     mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        } else {
            safe_copy(g_loc.device_id, sizeof(g_loc.device_id), "CP-000000000000");
        }
#endif
    }

    if (cfg && cfg->server_url && cfg->server_url[0] != '\0') {
        safe_copy(g_loc.server_url, sizeof(g_loc.server_url), cfg->server_url);
    }
    if (cfg && cfg->pet_name && cfg->pet_name[0] != '\0') {
        safe_copy(g_loc.pet_name, sizeof(g_loc.pet_name), cfg->pet_name);
    }

    nvs_load_state(&g_loc);

    if (!g_loc.has_self_keys) {
        if (loc_e2ee_gen_keypair(g_loc.sk_self, g_loc.pk_self)) {
            g_loc.has_self_keys = true;
            nvs_save_e2ee_sk(g_loc.sk_self);
        }
    }
    if (!g_loc.has_pq_seed) {
        if (loc_e2ee_pq_gen_seed(g_loc.pq_seed)) {
            g_loc.has_pq_seed = true;
            nvs_save_pq_seed(g_loc.pq_seed);
        }
    }
    if (g_loc.has_pq_seed) {
        uint8_t* tmp_ek = (uint8_t*)pq_alloc(LOC_E2EE_PQ_EK_BYTES);
        uint8_t* tmp_dk = (uint8_t*)pq_alloc(LOC_E2EE_PQ_DK_BYTES);
        if (tmp_ek && tmp_dk &&
            loc_e2ee_pq_keygen_from_seed(g_loc.pq_seed, tmp_ek, tmp_dk)) {
            g_loc.pq_ek_cache = tmp_ek;
        } else {
            pq_free(tmp_ek, LOC_E2EE_PQ_EK_BYTES);
        }
        pq_free(tmp_dk, LOC_E2EE_PQ_DK_BYTES);
    }
    g_loc.boot_gen++;
    nvs_save_boot_gen(g_loc.boot_gen);
    g_loc.local_tx_seq = 0u;
    derive_loaded_peer_keys_locked(&g_loc);

    if (g_loc.device_token[0] == '\0') {
        generate_random_token(g_loc.device_token, sizeof(g_loc.device_token));
        nvs_save_token(g_loc.device_token);
    }
    if (g_loc.pet_name[0] == '\0') {
        safe_copy(g_loc.pet_name, sizeof(g_loc.pet_name), "猫");
    }
    if (g_loc.server_url[0] == '\0') {
        safe_copy(g_loc.server_url, sizeof(g_loc.server_url), LOC_DEFAULT_SERVER_URL);
    }
    if (cfg && cfg->server_url && cfg->server_url[0] != '\0') {
        nvs_save_str("srv_url", g_loc.server_url);
    }
    if (cfg && cfg->pet_name && cfg->pet_name[0] != '\0') {
        nvs_save_str("pet_name", g_loc.pet_name);
    }

    g_loc.initialized = true;
    loc_privacy_mode_t priv = g_loc.privacy;
    unlock_state();

    control_aldo3_rail(priv != LOC_PRIVACY_OFF);
    return LOC_OK;
}

extern "C" void loc_share_deinit(void) {
    lock_state();
    if (g_loc.pq_ek_cache) {
        pq_free(g_loc.pq_ek_cache, LOC_E2EE_PQ_EK_BYTES);
        g_loc.pq_ek_cache = nullptr;
    }
    loc_e2ee_zeroize(g_loc.sk_self, sizeof(g_loc.sk_self));
    loc_e2ee_zeroize(g_loc.pq_seed, sizeof(g_loc.pq_seed));
    loc_e2ee_zeroize(g_loc.peer_meta, sizeof(g_loc.peer_meta));
    reset_loc_state(&g_loc);
    unlock_state();
}

extern "C" bool loc_share_is_initialized(void) {
    lock_state();
    bool ok = g_loc.initialized;
    unlock_state();
    return ok;
}

extern "C" loc_status_t loc_share_set_server_url(const char* url) {
    if (!url || url[0] == '\0') return LOC_ERR_INVALID_ARG;
    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    safe_copy(g_loc.server_url, sizeof(g_loc.server_url), url);
    nvs_save_str("srv_url", g_loc.server_url);
    unlock_state();
    return LOC_OK;
}

extern "C" bool loc_share_get_server_url(char* out, size_t cap) {
    if (!out || cap == 0) return false;
    lock_state();
    safe_copy(out, cap, g_loc.server_url);
    bool has = (g_loc.server_url[0] != '\0');
    unlock_state();
    return has;
}

extern "C" loc_status_t loc_share_set_pet_name(const char* pet_name) {
    if (!pet_name) return LOC_ERR_INVALID_ARG;
    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    safe_copy(g_loc.pet_name, sizeof(g_loc.pet_name), pet_name[0] ? pet_name : "猫");
    nvs_save_str("pet_name", g_loc.pet_name);
    unlock_state();
    return LOC_OK;
}

extern "C" const char* loc_share_get_pet_name(void) {
    return g_loc.pet_name;
}

extern "C" loc_status_t loc_share_set_mood(const char* mood) {
    if (!mood || mood[0] == '\0') return LOC_ERR_INVALID_ARG;
    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    safe_copy(g_loc.mood, sizeof(g_loc.mood), mood);
    unlock_state();
    return LOC_OK;
}

extern "C" const char* loc_share_get_mood(void) {
    return g_loc.mood;
}

extern "C" const char* loc_share_get_device_id(void) {
    return g_loc.device_id;
}

extern "C" const char* loc_share_get_device_token(void) {
    return g_loc.device_token;
}

extern "C" bool loc_share_get_pubkey_b64(char* out_b64, size_t cap) {
    if (!out_b64 || cap == 0) return false;
    out_b64[0] = '\0';
    lock_state();
    bool ok = g_loc.initialized && g_loc.has_self_keys &&
              loc_e2ee_b64_encode(g_loc.pk_self, LOC_E2EE_KEY_BYTES, out_b64, cap);
    unlock_state();
    return ok;
}

extern "C" bool loc_share_get_pubkey_fingerprint(char* out_hex, size_t cap) {
    if (!out_hex || cap == 0) return false;
    out_hex[0] = '\0';
    lock_state();
    bool ok = g_loc.initialized && g_loc.has_self_keys;
    if (ok) {
        loc_e2ee_pk_fingerprint(g_loc.pk_self, out_hex, cap);
    }
    unlock_state();
    return ok && out_hex[0] != '\0';
}

extern "C" bool loc_share_get_pq_ek_b64(char* out_b64, size_t cap) {
    if (!out_b64 || cap == 0) return false;
    out_b64[0] = '\0';
    lock_state();
    bool ok = g_loc.initialized && g_loc.pq_ek_cache != nullptr &&
              loc_e2ee_b64_encode(g_loc.pq_ek_cache, LOC_E2EE_PQ_EK_BYTES, out_b64, cap);
    unlock_state();
    return ok;
}

/* ══════════════ 四级隐私模式 ══════════════ */

extern "C" loc_status_t loc_share_set_privacy_mode(loc_privacy_mode_t mode) {
    if (mode < LOC_PRIVACY_OFF || mode > LOC_PRIVACY_PRECISE) {
        return LOC_ERR_INVALID_ARG;
    }
    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    g_loc.privacy = mode;
    nvs_save_privacy(mode);
    unlock_state();

    control_aldo3_rail(mode != LOC_PRIVACY_OFF);
    return LOC_OK;
}

extern "C" loc_privacy_mode_t loc_share_get_privacy_mode(void) {
    lock_state();
    loc_privacy_mode_t m = g_loc.privacy;
    unlock_state();
    return m;
}

/* ══════════════ 定位输入与室内缓存回退 ══════════════ */

extern "C" loc_status_t loc_share_update_gnss_fix(bool fix_valid, double lat, double lon,
                                                  uint8_t sats, float hdop) {
    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    uint32_t now_s = current_time_sec();
    if (fix_valid && valid_lat_lon(lat, lon)) {
        g_loc.live_fix.valid = true;
        g_loc.live_fix.lat = lat;
        g_loc.live_fix.lon = lon;
        g_loc.live_fix.timestamp_sec = now_s;
        g_loc.live_fix.is_cached = false;
        g_loc.live_fix.cache_age_sec = 0;
        g_loc.live_fix.sats = sats;
        g_loc.live_fix.hdop = hdop;

        bool first_save = !g_loc.last_known_fix.valid;
        g_loc.last_known_fix = g_loc.live_fix;

        float moved_m = first_save
                            ? 999.0f
                            : loc_haversine_distance_m(g_loc.last_nvs_fix_lat, g_loc.last_nvs_fix_lon, lat, lon);
        if (first_save ||
            (now_s >= g_loc.last_nvs_fix_save_sec && (now_s - g_loc.last_nvs_fix_save_sec) >= kNvsFixSaveMinSec) ||
            moved_m >= kNvsFixSaveMinMoveM) {
            nvs_save_fix(&g_loc.last_known_fix);
            g_loc.last_nvs_fix_save_sec = now_s;
            g_loc.last_nvs_fix_lat = lat;
            g_loc.last_nvs_fix_lon = lon;
        }
    } else {
        g_loc.live_fix.valid = false;
        g_loc.live_fix.sats = sats;
        g_loc.live_fix.hdop = hdop;
    }
    unlock_state();
    return LOC_OK;
}

extern "C" void loc_share_update_gnss_diag(uint8_t fix, uint8_t sats, uint16_t nmea_lines,
                                           uint8_t gga_lines, uint8_t flags, uint16_t age_sec) {
    lock_state();
    g_loc.gnss_diag.poll_ok_cnt++;
    g_loc.gnss_diag.fix        = fix;
    g_loc.gnss_diag.sats       = sats;
    g_loc.gnss_diag.nmea_lines = nmea_lines;
    g_loc.gnss_diag.gga_lines  = gga_lines;
    g_loc.gnss_diag.flags      = flags;
    g_loc.gnss_diag.age_sec    = age_sec;
    unlock_state();
}

extern "C" bool loc_share_get_gnss_diag(loc_gnss_diag_t* out_diag) {
    lock_state();
    const loc_gnss_diag_t snap = g_loc.gnss_diag;
    unlock_state();
    if (out_diag) {
        *out_diag = snap;
    }
    return snap.poll_ok_cnt > 0u;
}

extern "C" bool loc_share_feed_nmea(const char* nmea_text, size_t len) {
    if (!nmea_text || len == 0) return false;
    bool parsed_any = false;
    size_t pos = 0;
    while (pos < len) {
        while (pos < len && (nmea_text[pos] == '\r' || nmea_text[pos] == '\n' || nmea_text[pos] == ' ')) {
            pos++;
        }
        if (pos >= len) break;
        size_t end = pos;
        while (end < len && nmea_text[end] != '\r' && nmea_text[end] != '\n') {
            end++;
        }
        size_t line_len = end - pos;
        if (line_len >= 12 && line_len < 160 && nmea_text[pos] == '$') {
            char line[160];
            memcpy(line, nmea_text + pos, line_len);
            line[line_len] = '\0';
            if (verify_nmea_checksum(line, line_len)) {
                char* star = strchr(line, '*');
                if (star) *star = '\0';
                char* fields[20] = {nullptr};
                size_t nf = split_csv_fields(line, fields, 20);
                if (nf >= 7 && (strcmp(fields[0], "$GNRMC") == 0 || strcmp(fields[0], "$GPRMC") == 0)) {
                    bool active = (fields[2][0] == 'A');
                    double lat = 0.0, lon = 0.0;
                    if (active &&
                        parse_nmea_coord(fields[3], fields[4], false, &lat) &&
                        parse_nmea_coord(fields[5], fields[6], true, &lon)) {
                        loc_share_update_gnss_fix(true, lat, lon, 0, 0.0f);
                    } else {
                        loc_share_update_gnss_fix(false, 0.0, 0.0, 0, 0.0f);
                    }
                    parsed_any = true;
                } else if (nf >= 9 && (strcmp(fields[0], "$GNGGA") == 0 || strcmp(fields[0], "$GPGGA") == 0)) {
                    int quality = atoi(fields[6]);
                    uint8_t sats = (uint8_t)atoi(fields[7]);
                    float hdop = strtof(fields[8], nullptr);
                    double lat = 0.0, lon = 0.0;
                    if (quality > 0 &&
                        parse_nmea_coord(fields[2], fields[3], false, &lat) &&
                        parse_nmea_coord(fields[4], fields[5], true, &lon)) {
                        loc_share_update_gnss_fix(true, lat, lon, sats, hdop);
                    } else {
                        loc_share_update_gnss_fix(false, 0.0, 0.0, sats, hdop);
                    }
                    parsed_any = true;
                }
            }
        }
        pos = end + 1;
    }
    return parsed_any;
}

extern "C" loc_status_t loc_share_set_simulated_fix(double lat, double lon) {
    if (!valid_lat_lon(lat, lon)) return LOC_ERR_INVALID_ARG;
    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    g_loc.sim_fix_active = true;
    g_loc.sim_fix.valid = true;
    g_loc.sim_fix.lat = lat;
    g_loc.sim_fix.lon = lon;
    g_loc.sim_fix.timestamp_sec = current_time_sec();
    g_loc.sim_fix.is_cached = false;
    g_loc.sim_fix.cache_age_sec = 0;
    unlock_state();
    return LOC_OK;
}

extern "C" void loc_share_clear_simulated_fix(void) {
    lock_state();
    g_loc.sim_fix_active = false;
    memset(&g_loc.sim_fix, 0, sizeof(g_loc.sim_fix));
    unlock_state();
}

extern "C" bool loc_share_is_simulated_fix(void) {
    lock_state();
    bool active = g_loc.sim_fix_active;
    unlock_state();
    return active;
}

extern "C" bool loc_share_get_effective_fix(loc_fix_t* out_fix) {
    if (!out_fix) return false;
    lock_state();
    bool ok = effective_fix_locked(out_fix);
    unlock_state();
    return ok;
}

extern "C" void loc_share_set_floor(int8_t floor) {
    lock_state();
    if (floor >= -5 && floor <= 30) {
        g_loc.self_floor = floor;
    } else {
        g_loc.self_floor = 0;
    }
    unlock_state();
}

extern "C" int8_t loc_share_get_floor(void) {
    lock_state();
    int8_t f = g_loc.self_floor;
    unlock_state();
    return f;
}

extern "C" void loc_share_get_self_place(char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    lock_state();
    loc_fix_t fix = {};
    bool ok = effective_fix_locked(&fix);
    bool sim = g_loc.sim_fix_active;
    loc_privacy_mode_t priv = g_loc.privacy;
    int8_t fl = g_loc.self_floor;
    unlock_state();

    campus_match_t m;
    const bool fix_usable = ok && (priv != LOC_PRIVACY_OFF || sim);
    campus_map_match(fix_usable, fix.lat, fix.lon, &m);
    campus_map_format_place(&m, fl, out, cap);
}

extern "C" loc_status_t loc_share_set_wifi_fp(const loc_wifi_fp_t* fps, size_t count) {
    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    if (!fps || count == 0) {
        g_loc.wifi_fp_count = 0;
        memset(g_loc.wifi_fps, 0, sizeof(g_loc.wifi_fps));
        unlock_state();
        return LOC_OK;
    }
    size_t n = (count > LOC_MAX_WIFI_FP) ? LOC_MAX_WIFI_FP : count;
    for (size_t i = 0; i < n; i++) {
        safe_copy(g_loc.wifi_fps[i].bssid, sizeof(g_loc.wifi_fps[i].bssid), fps[i].bssid);
        g_loc.wifi_fps[i].rssi = fps[i].rssi;
    }
    g_loc.wifi_fp_count = n;
    unlock_state();
    return LOC_OK;
}

/* ══════════════ JSON 编解码与同步 ══════════════ */

extern "C" bool loc_share_build_sync_json(char* out_json, size_t cap) {
    if (!out_json || cap < 64) return false;
    out_json[0] = '\0';

    HeapBuf<SyncBuildScratch> sc(1, true);
    if (!sc) return false;

    lock_state();
    if (!g_loc.initialized || g_loc.privacy == LOC_PRIVACY_OFF) {
        unlock_state();
        return false;
    }

    if (g_loc.has_self_keys) {
        (void)loc_e2ee_b64_encode(g_loc.pk_self, LOC_E2EE_KEY_BYTES, sc->pk_b64, sizeof(sc->pk_b64));
    }

    JsonDocument doc;
    doc["device_id"] = g_loc.device_id;
    doc["device_token"] = g_loc.device_token;
    doc["pet_name"] = g_loc.pet_name;
    if (sc->pk_b64[0] != '\0') {
        doc["pubkey"] = sc->pk_b64;
    }

    if (g_loc.privacy == LOC_PRIVACY_GHOST) {
        doc["mode"] = "offline";
    } else {
        bool has_fix = effective_fix_locked(&sc->fix);
        if (!has_fix) {
            doc["mode"] = "no_fix";
            doc["envelopes"].to<JsonObject>();
        } else {
            double send_lat = sc->fix.lat;
            double send_lon = sc->fix.lon;
            if (g_loc.privacy == LOC_PRIVACY_FUZZY) {
                uint32_t epoch = current_time_sec() / kFuzzyEpochSec;
                uint64_t seed = fnv1a_64(g_loc.device_id, strlen(g_loc.device_id),
                                         ((uint64_t)epoch << 32) ^ g_loc.fuzz_nonce);
                loc_apply_fuzzy_offset(sc->fix.lat, sc->fix.lon, seed, &send_lat, &send_lon);
            }
            doc["mode"] = "e2ee";
            JsonObject envs = doc["envelopes"].to<JsonObject>();
            for (size_t i = 0; i < g_loc.peer_count && i < LOC_MAX_PEERS; i++) {
                if (!g_loc.peers[i].active || !g_loc.peer_meta[i].has_session_key) {
                    continue;
                }
                memset(sc->nonce_b64, 0, sizeof(sc->nonce_b64));
                memset(sc->ct_b64, 0, sizeof(sc->ct_b64));
                memset(sc->tag_b64, 0, sizeof(sc->tag_b64));
                uint32_t seq = next_tx_seq_locked();
                if (encrypt_peer_envelope_locked(i, send_lat, send_lon, 0.0,
                                                 sc->fix.is_cached, g_loc.mood, "", seq,
                                                 sc->nonce_b64, sizeof(sc->nonce_b64),
                                                 sc->ct_b64, sizeof(sc->ct_b64),
                                                 sc->tag_b64, sizeof(sc->tag_b64))) {
                    JsonObject env = envs[g_loc.peers[i].device_id].to<JsonObject>();
                    env["nonce"] = sc->nonce_b64;
                    env["ct"] = sc->ct_b64;
                    env["tag"] = sc->tag_b64;
                }
            }
        }
    }

    std::string serialized;
    serializeJson(doc, serialized);
    unlock_state();

    if (serialized.size() + 1 > cap) {
        return false;
    }
    memcpy(out_json, serialized.data(), serialized.size() + 1);
    return true;
}

extern "C" loc_status_t loc_share_parse_sync_response(const char* resp_json, size_t len) {
    if (!resp_json || len == 0) return LOC_ERR_BAD_RESPONSE;

    JsonDocument doc;
    if (deserializeJson(doc, resp_json, len) != DeserializationError::Ok) {
        return LOC_ERR_BAD_RESPONSE;
    }
    if (!doc["ok"].as<bool>()) {
        const char* err = doc["error"] | "";
        if (strcmp(err, "invalid_token") == 0) return LOC_ERR_AUTH_FAIL;
        return LOC_ERR_BAD_RESPONSE;
    }
    if (!doc["peers"].is<JsonArrayConst>()) {
        return LOC_ERR_BAD_RESPONSE;
    }

    JsonArrayConst arr = doc["peers"].as<JsonArrayConst>();

    HeapBuf<SyncParseScratch> sc(1, true);
    if (!sc) return LOC_ERR_BAD_RESPONSE;

    size_t  nearby_cnt = 0;
    size_t  poke_cnt = 0;
    size_t  msg_cnt = 0;
    loc_nearby_cb_t nearby_cb = nullptr;
    void*           nearby_ud = nullptr;
    loc_poke_cb_t   poke_cb = nullptr;
    void*           poke_ud = nullptr;
    loc_msg_cb_t    msg_cb = nullptr;
    void*           msg_ud = nullptr;

    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }

    loc_fix_t my_fix = {};
    bool have_my_fix = effective_fix_locked(&my_fix);
    size_t next_count = 0;

    for (JsonVariantConst v : arr) {
        if (next_count >= LOC_MAX_PEERS) break;
        if (!v.is<JsonObjectConst>()) continue;
        JsonObjectConst obj = v.as<JsonObjectConst>();
        const char* pid = obj["device_id"] | "";
        if (pid[0] == '\0') continue;

        LocPeer& p = sc->next_peers[next_count];
        PeerRuntimeMeta& m = sc->next_meta[next_count];
        memset(&p, 0, sizeof(p));
        memset(&m, 0, sizeof(m));

        int old_idx = find_peer_index_locked(pid);
        sc->prev_nearby_arr[next_count] = (old_idx >= 0) ? g_loc.peer_meta[old_idx].was_nearby : false;

        if (old_idx >= 0) {
            m = g_loc.peer_meta[old_idx];
            m.was_nearby = false;
            p.lat = g_loc.peers[old_idx].lat;
            p.lon = g_loc.peers[old_idx].lon;
            p.is_cached = g_loc.peers[old_idx].is_cached;
            p.cache_age_sec = g_loc.peers[old_idx].cache_age_sec;
            p.has_e2ee = g_loc.peers[old_idx].has_e2ee;
            p.has_pqc = g_loc.peers[old_idx].has_pqc;
            safe_copy(p.sas_code, sizeof(p.sas_code), g_loc.peers[old_idx].sas_code);
            safe_copy(p.mood, sizeof(p.mood), g_loc.peers[old_idx].mood);
            safe_copy(p.last_msg, sizeof(p.last_msg), g_loc.peers[old_idx].last_msg);
            p.last_msg_seq = g_loc.peers[old_idx].last_msg_seq;
            p.floor = g_loc.peers[old_idx].floor;
            safe_copy(p.place_label, sizeof(p.place_label), g_loc.peers[old_idx].place_label);
        } else {
            safe_copy(p.mood, sizeof(p.mood), "happy");
        }

        p.active = true;
        safe_copy(p.device_id, sizeof(p.device_id), pid);
        safe_copy(p.pet_name, sizeof(p.pet_name),
                  clean_peer_pet_name(obj["pet_name"] | "", pid));
        p.online = obj["online"] | false;
        p.last_seen_sec = obj["last_seen_sec"] | 0u;
        p.poked_me = obj["poked_me"] | false;
        p.poke_ts = obj["poke_ts"] | 0u;
        p.msg_received = false;

        if (!p.online) {
            p.lat = 0.0;
            p.lon = 0.0;
            p.is_cached = false;
            p.cache_age_sec = 0u;
            p.floor = 0;
            p.place_label[0] = '\0';
        }

        const char* pk_b64 = obj["pubkey"] | "";
        if (pk_b64[0] != '\0') {
            bool dummy_pin = false;
            if (!bind_peer_pubkey_b64_locked(&p, &m, pk_b64, &dummy_pin) && m.has_pubkey) {
                (void)bind_peer_pubkey_bytes_locked(&p, &m, m.pubkey, &dummy_pin);
            }
        } else if (m.has_pubkey) {
            bool dummy_pin = false;
            (void)bind_peer_pubkey_bytes_locked(&p, &m, m.pubkey, &dummy_pin);
        }

        next_count++;
    }

    /* 处理待完成的混合后量子握手（A 机收到 B 机的 pq_ct -> mlkem512_decaps + X25519 导出 K_ab） */
    if (doc["pq_handshakes"].is<JsonArrayConst>() && g_loc.has_self_keys && g_loc.has_pq_seed) {
        JsonArrayConst hs_arr = doc["pq_handshakes"].as<JsonArrayConst>();
        if (hs_arr.size() > 0) {
            uint8_t* tmp_ek = (uint8_t*)pq_alloc(LOC_E2EE_PQ_EK_BYTES);
            uint8_t* tmp_dk = (uint8_t*)pq_alloc(LOC_E2EE_PQ_DK_BYTES);
            uint8_t* pq_ct  = (uint8_t*)pq_alloc(LOC_E2EE_PQ_CT_BYTES);
            if (tmp_ek && tmp_dk && pq_ct &&
                loc_e2ee_pq_keygen_from_seed(g_loc.pq_seed, tmp_ek, tmp_dk)) {
                for (JsonVariantConst hv : hs_arr) {
                    if (!hv.is<JsonObjectConst>()) continue;
                    JsonObjectConst hs = hv.as<JsonObjectConst>();
                    const char* pid    = hs["peer_id"] | "";
                    const char* pname  = hs["pet_name"] | pid;
                    const char* pk_b64 = hs["pubkey"] | "";
                    const char* ct_b64 = hs["pq_ct"] | "";
                    if (!pid[0] || !pk_b64[0] || !ct_b64[0]) continue;

                    int idx = -1;
                    for (size_t i = 0; i < next_count; i++) {
                        if (strcmp(sc->next_peers[i].device_id, pid) == 0) {
                            idx = (int)i;
                            break;
                        }
                    }
                    if (idx < 0 && next_count < LOC_MAX_PEERS) {
                        idx = (int)next_count++;
                        int old_idx = find_peer_index_locked(pid);
                        if (old_idx >= 0) {
                            sc->next_peers[idx] = g_loc.peers[old_idx];
                            sc->next_meta[idx] = g_loc.peer_meta[old_idx];
                            sc->next_meta[idx].was_nearby = false;
                        } else {
                            memset(&sc->next_peers[idx], 0, sizeof(sc->next_peers[idx]));
                            memset(&sc->next_meta[idx], 0, sizeof(sc->next_meta[idx]));
                            sc->next_peers[idx].distance_m = -1.0f;
                            safe_copy(sc->next_peers[idx].bearing_dir, sizeof(sc->next_peers[idx].bearing_dir), "未知");
                            safe_copy(sc->next_peers[idx].mood, sizeof(sc->next_peers[idx].mood), "happy");
                        }
                        sc->next_peers[idx].active = true;
                        safe_copy(sc->next_peers[idx].device_id, sizeof(sc->next_peers[idx].device_id), pid);
                        safe_copy(sc->next_peers[idx].pet_name, sizeof(sc->next_peers[idx].pet_name),
                                  clean_peer_pet_name(pname, pid));
                    }
                    if (idx < 0) continue;

                    size_t pk_len = 0, ct_len = 0;
                    if (!loc_e2ee_b64_decode(pk_b64, strlen(pk_b64), sc->peer_pk, sizeof(sc->peer_pk), &pk_len) ||
                        pk_len != LOC_E2EE_KEY_BYTES ||
                        !loc_e2ee_b64_decode(ct_b64, strlen(ct_b64), pq_ct, LOC_E2EE_PQ_CT_BYTES, &ct_len) ||
                        ct_len != LOC_E2EE_PQ_CT_BYTES) {
                        continue;
                    }

                    /* TOFU 防篡改保护：已固定公钥时，仅允许同公钥升级到 PQC；禁止覆盖公钥或重放覆盖 */
                    if (sc->next_meta[idx].has_pubkey) {
                        if (memcmp(sc->next_meta[idx].pubkey, sc->peer_pk, LOC_E2EE_KEY_BYTES) != 0 ||
                            sc->next_meta[idx].has_pqc) {
#ifndef CPET_HOST_TEST
                            ESP_LOGW(TAG, "⚠️ PQC handshake pubkey/state mismatch for %s (MITM rejected)",
                                     sc->next_peers[idx].device_id);
#endif
                            continue;
                        }
                    }

                    memset(sc->ss_x, 0, sizeof(sc->ss_x));
                    memset(sc->ss_pq, 0, sizeof(sc->ss_pq));
                    memset(sc->kab, 0, sizeof(sc->kab));
                    memset(sc->pq_sas, 0, sizeof(sc->pq_sas));
                    if (loc_e2ee_x25519(g_loc.sk_self, sc->peer_pk, sc->ss_x) &&
                        loc_e2ee_pq_decaps(pq_ct, tmp_dk, sc->ss_pq) &&
                        loc_e2ee_derive_pq_hybrid_key(sc->ss_x, sc->ss_pq, sc->kab) &&
                        loc_e2ee_compute_pq_sas(sc->ss_x, sc->ss_pq, sc->pq_sas)) {
                        memcpy(sc->next_meta[idx].pubkey, sc->peer_pk, LOC_E2EE_KEY_BYTES);
                        sc->next_meta[idx].has_pubkey = true;
                        memcpy(sc->next_meta[idx].session_key, sc->kab, LOC_E2EE_KEY_BYTES);
                        sc->next_meta[idx].has_session_key = true;
                        sc->next_meta[idx].has_pqc = true;
                        sc->next_peers[idx].has_e2ee = true;
                        sc->next_peers[idx].has_pqc = true;
                        safe_copy(sc->next_peers[idx].sas_code, sizeof(sc->next_peers[idx].sas_code), sc->pq_sas);
                    }
                    loc_e2ee_zeroize(sc->ss_x, sizeof(sc->ss_x));
                    loc_e2ee_zeroize(sc->ss_pq, sizeof(sc->ss_pq));
                    loc_e2ee_zeroize(sc->kab, sizeof(sc->kab));
                }
            }
            pq_free(tmp_ek, LOC_E2EE_PQ_EK_BYTES);
            pq_free(tmp_dk, LOC_E2EE_PQ_DK_BYTES);
            pq_free(pq_ct, LOC_E2EE_PQ_CT_BYTES);
        }
    }

    /* 逐条解密服务器转发的 E2EE inbox 密文信封 */
    if (doc["inbox"].is<JsonArrayConst>()) {
        JsonArrayConst inbox = doc["inbox"].as<JsonArrayConst>();
        for (JsonVariantConst iv : inbox) {
            if (!iv.is<JsonObjectConst>()) continue;
            JsonObjectConst env = iv.as<JsonObjectConst>();
            const char* from_id = env["from"] | "";
            const char* nonce_b64 = env["nonce"] | "";
            const char* ct_b64 = env["ct"] | "";
            const char* tag_b64 = env["tag"] | "";
            if (!from_id[0] || !nonce_b64[0] || !ct_b64[0] || !tag_b64[0]) {
                g_loc.decrypt_fail_count++;
                continue;
            }

            int idx = -1;
            for (size_t i = 0; i < next_count; i++) {
                if (strcmp(sc->next_peers[i].device_id, from_id) == 0) {
                    idx = (int)i;
                    break;
                }
            }
            if (idx < 0 || !sc->next_meta[idx].has_session_key) {
                g_loc.decrypt_fail_count++;
                continue;
            }

            size_t nonce_len = 0, tag_len = 0, ct_len = 0;
            if (!loc_e2ee_b64_decode(nonce_b64, strlen(nonce_b64), sc->nonce, sizeof(sc->nonce), &nonce_len) ||
                nonce_len != LOC_E2EE_NONCE_BYTES ||
                !loc_e2ee_b64_decode(tag_b64, strlen(tag_b64), sc->tag, sizeof(sc->tag), &tag_len) ||
                tag_len != LOC_E2EE_TAG_BYTES ||
                !loc_e2ee_b64_decode(ct_b64, strlen(ct_b64), sc->ct_buf, sizeof(sc->ct_buf), &ct_len) ||
                ct_len == 0) {
                g_loc.decrypt_fail_count++;
                continue;
            }

            size_t aad_len = 0;
            if (!loc_e2ee_format_aad(from_id, g_loc.device_id, sc->aad, sizeof(sc->aad), &aad_len)) {
                g_loc.decrypt_fail_count++;
                continue;
            }

            if (!loc_e2ee_aead_decrypt(sc->next_meta[idx].session_key, sc->nonce,
                                       sc->aad, aad_len, sc->ct_buf, ct_len, sc->tag, sc->pt_buf)) {
                loc_e2ee_zeroize(sc->ct_buf, sizeof(sc->ct_buf));
                g_loc.decrypt_fail_count++;
#ifndef CPET_HOST_TEST
                ESP_LOGW(TAG, "⚠️ E2EE GCM Tag 校验失败，已拒收来自 %s 的密文", from_id);
#endif
                continue;
            }
            loc_e2ee_zeroize(sc->ct_buf, sizeof(sc->ct_buf));
            sc->pt_buf[ct_len] = '\0';

            JsonDocument pt_doc;
            DeserializationError jerr = deserializeJson(pt_doc, (const char*)sc->pt_buf, ct_len);
            loc_e2ee_zeroize(sc->pt_buf, sizeof(sc->pt_buf));
            if (jerr != DeserializationError::Ok || !pt_doc.is<JsonObjectConst>()) {
                g_loc.decrypt_fail_count++;
                continue;
            }

            uint32_t seq = pt_doc["seq"] | 0u;
            if (seq == 0u || seq <= sc->next_meta[idx].rx_seq) {
                g_loc.replay_reject_count++;
#ifndef CPET_HOST_TEST
                ESP_LOGW(TAG, "⚠️ E2EE seq=%u <= rx_seq=%u 重放包已拒收 (%s)",
                         (unsigned)seq, (unsigned)sc->next_meta[idx].rx_seq, from_id);
#endif
                continue;
            }
            sc->next_meta[idx].rx_seq = seq;

            LocPeer& p = sc->next_peers[idx];
            double elat = pt_doc["lat"] | 0.0;
            double elon = pt_doc["lon"] | 0.0;
            if (valid_lat_lon(elat, elon)) {
                p.lat = elat;
                p.lon = elon;
                p.online = true;
                p.is_cached = pt_doc["cached"] | false;
            }
            if (pt_doc["fl"].is<int>()) {
                int fl = pt_doc["fl"].as<int>();
                p.floor = (fl >= -5 && fl <= 30) ? (int8_t)fl : (int8_t)0;
            } else {
                p.floor = 0;
            }
            const char* emood = pt_doc["mood"] | "";
            if (emood[0] != '\0') {
                safe_copy(p.mood, sizeof(p.mood), emood);
            }
            const char* emsg = pt_doc["msg"] | "";
            if (emsg[0] != '\0') {
                safe_copy(p.last_msg, sizeof(p.last_msg), emsg);
                p.last_msg_seq = seq;
                p.msg_received = true;
                if (msg_cnt < LOC_MAX_PEERS) {
                    sc->msg_events[msg_cnt++] = p;
                }
            }
        }
    }

    for (size_t i = 0; i < next_count; i++) {
        LocPeer& p = sc->next_peers[i];
        PeerRuntimeMeta& m = sc->next_meta[i];
        if (p.online && valid_lat_lon(p.lat, p.lon)) {
            campus_match_t pm;
            campus_map_match(true, p.lat, p.lon, &pm);
            campus_map_format_place(&pm, p.floor, p.place_label, sizeof(p.place_label));
        } else {
            p.floor = 0;
            p.place_label[0] = '\0';
        }
        if (p.online && have_my_fix && valid_lat_lon(p.lat, p.lon)) {
            p.distance_m = loc_haversine_distance_m(my_fix.lat, my_fix.lon, p.lat, p.lon);
            p.bearing_deg = loc_bearing_deg(my_fix.lat, my_fix.lon, p.lat, p.lon);
            safe_copy(p.bearing_dir, sizeof(p.bearing_dir), loc_bearing_dir_cn(p.bearing_deg));
        } else {
            p.distance_m = -1.0f;
            p.bearing_deg = 0u;
            safe_copy(p.bearing_dir, sizeof(p.bearing_dir), "未知");
        }

        bool now_nearby = (p.online && p.distance_m >= 0.0f && p.distance_m < LOC_NEARBY_THRESHOLD_M);
        m.was_nearby = now_nearby;

        if (now_nearby && !sc->prev_nearby_arr[i] && nearby_cnt < LOC_MAX_PEERS) {
            sc->nearby_events[nearby_cnt++] = p;
        }
        if (p.poked_me && poke_cnt < LOC_MAX_PEERS) {
            sc->poke_events[poke_cnt++] = p;
        }
    }

    memcpy(g_loc.peers, sc->next_peers, sizeof(g_loc.peers));
    memcpy(g_loc.peer_meta, sc->next_meta, sizeof(g_loc.peer_meta));
    g_loc.peer_count = next_count;
    nvs_save_peers(g_loc.peers, g_loc.peer_meta, g_loc.peer_count);

    nearby_cb = g_loc.nearby_cb;
    nearby_ud = g_loc.nearby_ud;
    poke_cb = g_loc.poke_cb;
    poke_ud = g_loc.poke_ud;
    msg_cb = g_loc.msg_cb;
    msg_ud = g_loc.msg_ud;
    unlock_state();

    if (nearby_cb) {
        for (size_t i = 0; i < nearby_cnt; i++) {
            nearby_cb(&sc->nearby_events[i], nearby_ud);
        }
    }
    if (poke_cb) {
        for (size_t i = 0; i < poke_cnt; i++) {
            poke_cb(&sc->poke_events[i], poke_ud);
        }
    }
    if (msg_cb) {
        for (size_t i = 0; i < msg_cnt; i++) {
            msg_cb(&sc->msg_events[i], sc->msg_events[i].last_msg, msg_ud);
        }
    }
    return LOC_OK;
}

extern "C" loc_status_t loc_share_sync(void) {
    if (!loc_share_is_initialized()) return LOC_ERR_NOT_INIT;
    if (loc_share_get_privacy_mode() == LOC_PRIVACY_OFF) {
        return LOC_ERR_PRIVACY_OFF;
    }
    if (g_loc.server_url[0] == '\0') return LOC_ERR_NO_SERVER_URL;

    std::string req_buf(4096, '\0');
    if (!loc_share_build_sync_json(&req_buf[0], req_buf.size())) {
        return LOC_ERR_PRIVACY_OFF;
    }

    std::string resp;
    int status = 0;
    bool http_ok = post_json("/v1/loc/sync", req_buf.c_str(), resp, &status);
    if (status == 401) return LOC_ERR_AUTH_FAIL;
    if (!http_ok) return LOC_ERR_HTTP_FAIL;

    return loc_share_parse_sync_response(resp.data(), resp.size());
}

extern "C" loc_status_t loc_share_refresh_pair_code(char* out_code, size_t cap, uint32_t* out_ttl_sec) {
    if (out_code && cap > 0) out_code[0] = '\0';
    if (out_ttl_sec) *out_ttl_sec = 0;

    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    if (g_loc.server_url[0] == '\0') {
        unlock_state();
        return LOC_ERR_NO_SERVER_URL;
    }
    JsonDocument req;
    req["device_id"] = g_loc.device_id;
    req["device_token"] = g_loc.device_token;
    req["pet_name"] = g_loc.pet_name;
    char pk_b64[LOC_E2EE_PK_B64_MAX] = {0};
    if (g_loc.has_self_keys &&
        loc_e2ee_b64_encode(g_loc.pk_self, LOC_E2EE_KEY_BYTES, pk_b64, sizeof(pk_b64))) {
        req["pubkey"] = pk_b64;
    }
    if (g_loc.pq_ek_cache != nullptr) {
        char* ek_b64 = (char*)pq_alloc(LOC_E2EE_PQ_EK_B64_MAX);
        if (ek_b64) {
            if (loc_e2ee_b64_encode(g_loc.pq_ek_cache, LOC_E2EE_PQ_EK_BYTES, ek_b64, LOC_E2EE_PQ_EK_B64_MAX)) {
                req["pq_ek"] = (const char*)ek_b64;
            }
            pq_free(ek_b64, LOC_E2EE_PQ_EK_B64_MAX);
        }
    }
    std::string body;
    serializeJson(req, body);
    unlock_state();

    std::string resp;
    int status = 0;
    bool http_ok = post_json("/v1/loc/pair/create", body.c_str(), resp, &status);
    if (status == 401) return LOC_ERR_AUTH_FAIL;
    if (!http_ok) return LOC_ERR_HTTP_FAIL;

    JsonDocument rdoc;
    if (deserializeJson(rdoc, resp) != DeserializationError::Ok || !rdoc["ok"].as<bool>()) {
        return LOC_ERR_BAD_RESPONSE;
    }
    const char* code = rdoc["pair_code"] | "";
    if (strlen(code) != 6) return LOC_ERR_BAD_RESPONSE;
    uint32_t ttl = rdoc["expires_in"] | LOC_PAIR_CODE_TTL_SEC;

    lock_state();
    safe_copy(g_loc.pair_code, sizeof(g_loc.pair_code), code);
    g_loc.pair_code_expires_sec = current_time_sec() + ttl;
    unlock_state();

    if (out_code && cap > 0) safe_copy(out_code, cap, code);
    if (out_ttl_sec) *out_ttl_sec = ttl;
    return LOC_OK;
}

extern "C" bool loc_share_get_pair_code(char* out_code, size_t cap, uint32_t* out_rem_sec) {
    if (out_code && cap > 0) out_code[0] = '\0';
    if (out_rem_sec) *out_rem_sec = 0;

    lock_state();
    uint32_t now_s = current_time_sec();
    bool valid = (g_loc.pair_code[0] != '\0' && now_s < g_loc.pair_code_expires_sec);
    if (valid) {
        if (out_code && cap > 0) safe_copy(out_code, cap, g_loc.pair_code);
        if (out_rem_sec) *out_rem_sec = g_loc.pair_code_expires_sec - now_s;
    } else {
        g_loc.pair_code[0] = '\0';
        g_loc.pair_code_expires_sec = 0;
    }
    unlock_state();
    return valid;
}

extern "C" loc_status_t loc_share_add_friend_by_code(const char* code6, LocPeer* out_peer) {
    if (out_peer) memset(out_peer, 0, sizeof(*out_peer));
    if (!code6 || strlen(code6) != 6) return LOC_ERR_INVALID_CODE;
    for (int i = 0; i < 6; i++) {
        if (code6[i] < '0' || code6[i] > '9') return LOC_ERR_INVALID_CODE;
    }

    HeapBuf<AddFriendScratch> sc(1, true);
    if (!sc) return LOC_ERR_CRYPTO_FAIL;

    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    if (g_loc.server_url[0] == '\0') {
        unlock_state();
        return LOC_ERR_NO_SERVER_URL;
    }
    if (g_loc.peer_count >= LOC_MAX_PEERS) {
        unlock_state();
        return LOC_ERR_PEERS_FULL;
    }

    JsonDocument info_req;
    info_req["device_id"] = g_loc.device_id;
    info_req["device_token"] = g_loc.device_token;
    info_req["pair_code"] = code6;
    std::string info_body;
    serializeJson(info_req, info_body);

    if (g_loc.has_self_keys) {
        (void)loc_e2ee_b64_encode(g_loc.pk_self, LOC_E2EE_KEY_BYTES, sc->pk_b64, sizeof(sc->pk_b64));
    }
    bool has_sk_copy = g_loc.has_self_keys;
    if (has_sk_copy) {
        memcpy(sc->sk_copy, g_loc.sk_self, LOC_E2EE_KEY_BYTES);
    }

    JsonDocument bind_req;
    bind_req["device_id"] = g_loc.device_id;
    bind_req["device_token"] = g_loc.device_token;
    bind_req["pet_name"] = g_loc.pet_name;
    bind_req["pair_code"] = code6;
    if (sc->pk_b64[0] != '\0') {
        bind_req["pubkey"] = sc->pk_b64;
    }
    unlock_state();

    /* Step 1: POST /v1/loc/pair/info 获取对端 pubkey 与 ML-KEM-512 pq_ek（不消费配对码） */
    std::string info_resp;
    int info_status = 0;
    bool info_http_ok = post_json("/v1/loc/pair/info", info_body.c_str(), info_resp, &info_status);
    if (info_status == 401) return LOC_ERR_AUTH_FAIL;
    if (info_status == 404 || info_status == 400) return LOC_ERR_INVALID_CODE;
    if (!info_http_ok) return LOC_ERR_HTTP_FAIL;

    JsonDocument info_doc;
    if (deserializeJson(info_doc, info_resp) != DeserializationError::Ok || !info_doc["ok"].as<bool>()) {
        return LOC_ERR_BAD_RESPONSE;
    }
    JsonObjectConst info_peer = info_doc["peer"].as<JsonObjectConst>();
    const char* info_pid = info_peer["device_id"] | "";
    const char* info_pk_b64 = info_peer["pubkey"] | "";
    const char* info_ek_b64 = info_peer["pq_ek"] | "";

    bool pqc_ready = false;

    if (has_sk_copy && info_pk_b64[0] != '\0' && info_ek_b64[0] != '\0') {
        HeapBuf<uint8_t> ek_peer(LOC_E2EE_PQ_EK_BYTES, true);
        HeapBuf<uint8_t> pq_ct(LOC_E2EE_PQ_CT_BYTES, true);
        HeapBuf<char> ct_b64(LOC_E2EE_PQ_CT_B64_MAX, false);
        size_t pk_len = 0, ek_len = 0;

        bool dec_ok = ek_peer && pq_ct && ct_b64 &&
                      loc_e2ee_b64_decode(info_pk_b64, strlen(info_pk_b64), sc->pqc_pk_peer, sizeof(sc->pqc_pk_peer), &pk_len) &&
                      pk_len == LOC_E2EE_KEY_BYTES &&
                      loc_e2ee_b64_decode(info_ek_b64, strlen(info_ek_b64), ek_peer.get(), LOC_E2EE_PQ_EK_BYTES, &ek_len) &&
                      ek_len == LOC_E2EE_PQ_EK_BYTES;
        bool kem_ok = dec_ok &&
                      loc_e2ee_x25519(sc->sk_copy, sc->pqc_pk_peer, sc->ss_x) &&
                      loc_e2ee_pq_encaps(ek_peer.get(), pq_ct.get(), sc->ss_pq) &&
                      loc_e2ee_derive_pq_hybrid_key(sc->ss_x, sc->ss_pq, sc->pqc_kab) &&
                      loc_e2ee_compute_pq_sas(sc->ss_x, sc->ss_pq, sc->pqc_sas) &&
                      loc_e2ee_b64_encode(pq_ct.get(), LOC_E2EE_PQ_CT_BYTES, ct_b64.get(), LOC_E2EE_PQ_CT_B64_MAX);
        if (kem_ok) {
            bind_req["pq_ct"] = (const char*)ct_b64.get();
            pqc_ready = true;
        }
        loc_e2ee_zeroize(sc->ss_x, sizeof(sc->ss_x));
        loc_e2ee_zeroize(sc->ss_pq, sizeof(sc->ss_pq));
        if (!kem_ok) {
            return LOC_ERR_CRYPTO_FAIL;
        }
    }
    loc_e2ee_zeroize(sc->sk_copy, sizeof(sc->sk_copy));

    /* Step 2: POST /v1/loc/pair/bind 提交 pk_B 与 pq_ct 完成配对 */
    std::string body;
    serializeJson(bind_req, body);

    std::string resp;
    int status = 0;
    bool http_ok = post_json("/v1/loc/pair/bind", body.c_str(), resp, &status);
    if (status == 401) return LOC_ERR_AUTH_FAIL;
    if (status == 404 || status == 400) return LOC_ERR_INVALID_CODE;
    if (status == 409) return LOC_ERR_PEERS_FULL;
    if (!http_ok) return LOC_ERR_HTTP_FAIL;

    JsonDocument rdoc;
    if (deserializeJson(rdoc, resp) != DeserializationError::Ok || !rdoc["ok"].as<bool>()) {
        return LOC_ERR_BAD_RESPONSE;
    }
    JsonObjectConst peer_obj = rdoc["peer"].as<JsonObjectConst>();
    const char* pid = peer_obj["device_id"] | "";
    if (pid[0] == '\0') {
        return LOC_ERR_BAD_RESPONSE;
    }
    const char* pname = peer_obj["pet_name"] | pid;
    const char* peer_pk_b64 = peer_obj["pubkey"] | "";

    if (pqc_ready) {
        if (info_pid[0] && strcmp(info_pid, pid) != 0) {
            return LOC_ERR_CRYPTO_FAIL;
        }
        if (peer_pk_b64[0] != '\0') {
            size_t chk_len = 0;
            if (!loc_e2ee_b64_decode(peer_pk_b64, strlen(peer_pk_b64), sc->chk_pk, sizeof(sc->chk_pk), &chk_len) ||
                chk_len != LOC_E2EE_KEY_BYTES ||
                memcmp(sc->chk_pk, sc->pqc_pk_peer, LOC_E2EE_KEY_BYTES) != 0) {
                return LOC_ERR_CRYPTO_FAIL;
            }
        }
    }

    lock_state();
    int idx = find_peer_index_locked(pid);
    if (idx >= 0 && g_loc.peer_meta[idx].has_pubkey) {
        if (pqc_ready) {
            if (memcmp(g_loc.peer_meta[idx].pubkey, sc->pqc_pk_peer, LOC_E2EE_KEY_BYTES) != 0) {
#ifndef CPET_HOST_TEST
                ESP_LOGW(TAG, "⚠️ Add-friend PQC pubkey mismatch for %s (MITM rejected)", pid);
#endif
                unlock_state();
                return LOC_ERR_CRYPTO_FAIL;
            }
        } else if (peer_pk_b64[0] != '\0') {
            size_t chk_len = 0;
            if (!loc_e2ee_b64_decode(peer_pk_b64, strlen(peer_pk_b64), sc->chk_pk, sizeof(sc->chk_pk), &chk_len) ||
                chk_len != LOC_E2EE_KEY_BYTES ||
                memcmp(g_loc.peer_meta[idx].pubkey, sc->chk_pk, LOC_E2EE_KEY_BYTES) != 0) {
#ifndef CPET_HOST_TEST
                ESP_LOGW(TAG, "⚠️ Add-friend pubkey mismatch for %s (MITM rejected)", pid);
#endif
                unlock_state();
                return LOC_ERR_CRYPTO_FAIL;
            }
        }
    }
    if (idx < 0) {
        if (g_loc.peer_count >= LOC_MAX_PEERS) {
            unlock_state();
            return LOC_ERR_PEERS_FULL;
        }
        idx = (int)g_loc.peer_count++;
        memset(&g_loc.peers[idx], 0, sizeof(g_loc.peers[idx]));
        memset(&g_loc.peer_meta[idx], 0, sizeof(g_loc.peer_meta[idx]));
        g_loc.peers[idx].distance_m = -1.0f;
        safe_copy(g_loc.peers[idx].bearing_dir, sizeof(g_loc.peers[idx].bearing_dir), "未知");
        safe_copy(g_loc.peers[idx].mood, sizeof(g_loc.peers[idx].mood), "happy");
    }
    g_loc.peers[idx].active = true;
    safe_copy(g_loc.peers[idx].device_id, sizeof(g_loc.peers[idx].device_id), pid);
    safe_copy(g_loc.peers[idx].pet_name, sizeof(g_loc.peers[idx].pet_name),
              clean_peer_pet_name(pname, pid));
    if (pqc_ready) {
        memcpy(g_loc.peer_meta[idx].pubkey, sc->pqc_pk_peer, LOC_E2EE_KEY_BYTES);
        g_loc.peer_meta[idx].has_pubkey = true;
        memcpy(g_loc.peer_meta[idx].session_key, sc->pqc_kab, LOC_E2EE_KEY_BYTES);
        g_loc.peer_meta[idx].has_session_key = true;
        g_loc.peer_meta[idx].has_pqc = true;
        g_loc.peers[idx].has_e2ee = true;
        g_loc.peers[idx].has_pqc = true;
        safe_copy(g_loc.peers[idx].sas_code, sizeof(g_loc.peers[idx].sas_code), sc->pqc_sas);
    } else if (peer_pk_b64[0] != '\0') {
        /* 向后兼容：服务端未返回 pq_ek 时走经典 X25519 TOFU 绑定（保留已有钉扎公钥校验） */
        bool newly_pinned = false;
        if (!bind_peer_pubkey_b64_locked(&g_loc.peers[idx], &g_loc.peer_meta[idx],
                                         peer_pk_b64, &newly_pinned)) {
            unlock_state();
            return LOC_ERR_CRYPTO_FAIL;
        }
    }
    nvs_save_peers(g_loc.peers, g_loc.peer_meta, g_loc.peer_count);
    if (out_peer) *out_peer = g_loc.peers[idx];
    unlock_state();
    return LOC_OK;
}

extern "C" loc_status_t loc_share_remove_friend(const char* peer_id) {
    if (!peer_id || peer_id[0] == '\0') return LOC_ERR_INVALID_ARG;

    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    if (g_loc.server_url[0] == '\0') {
        unlock_state();
        return LOC_ERR_NO_SERVER_URL;
    }
    JsonDocument req;
    req["device_id"] = g_loc.device_id;
    req["device_token"] = g_loc.device_token;
    req["peer_id"] = peer_id;
    std::string body;
    serializeJson(req, body);
    unlock_state();

    std::string resp;
    int status = 0;
    bool http_ok = post_json("/v1/loc/friend/remove", body.c_str(), resp, &status);
    if (status == 401) return LOC_ERR_AUTH_FAIL;
    if (!http_ok) return LOC_ERR_HTTP_FAIL;

    lock_state();
    int idx = find_peer_index_locked(peer_id);
    if (idx >= 0) {
        for (size_t i = (size_t)idx; i + 1 < g_loc.peer_count; i++) {
            g_loc.peers[i] = g_loc.peers[i + 1];
            g_loc.peer_meta[i] = g_loc.peer_meta[i + 1];
        }
        g_loc.peer_count--;
        memset(&g_loc.peers[g_loc.peer_count], 0, sizeof(LocPeer));
        loc_e2ee_zeroize(&g_loc.peer_meta[g_loc.peer_count], sizeof(PeerRuntimeMeta));
        nvs_save_peers(g_loc.peers, g_loc.peer_meta, g_loc.peer_count);
    }
    unlock_state();
    return LOC_OK;
}

extern "C" loc_status_t loc_share_send_poke(const char* peer_id, uint32_t* out_retry_after_sec) {
    if (out_retry_after_sec) *out_retry_after_sec = 0;
    if (!peer_id || peer_id[0] == '\0') return LOC_ERR_INVALID_ARG;

    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    if (g_loc.server_url[0] == '\0') {
        unlock_state();
        return LOC_ERR_NO_SERVER_URL;
    }
    int idx = find_peer_index_locked(peer_id);
    if (idx < 0) {
        unlock_state();
        return LOC_ERR_NOT_FOUND;
    }
    uint32_t now_s = current_time_sec();
    uint32_t last_s = g_loc.peer_meta[idx].last_poke_sent_sec;
    if (last_s > 0 && now_s >= last_s && (now_s - last_s) < LOC_POKE_COOLDOWN_SEC) {
        if (out_retry_after_sec) {
            *out_retry_after_sec = LOC_POKE_COOLDOWN_SEC - (now_s - last_s);
        }
        unlock_state();
        return LOC_ERR_COOLDOWN;
    }

    JsonDocument req;
    req["device_id"] = g_loc.device_id;
    req["device_token"] = g_loc.device_token;
    req["peer_id"] = peer_id;
    std::string body;
    serializeJson(req, body);
    unlock_state();

    std::string resp;
    int status = 0;
    bool http_ok = post_json("/v1/loc/poke", body.c_str(), resp, &status);
    if (status == 401) return LOC_ERR_AUTH_FAIL;
    if (status == 429) {
        JsonDocument rdoc;
        if (deserializeJson(rdoc, resp) == DeserializationError::Ok && out_retry_after_sec) {
            *out_retry_after_sec = rdoc["retry_after"] | LOC_POKE_COOLDOWN_SEC;
        }
        return LOC_ERR_COOLDOWN;
    }
    if (status == 403 || status == 404) return LOC_ERR_NOT_FOUND;
    if (!http_ok) return LOC_ERR_HTTP_FAIL;

    lock_state();
    int idx2 = find_peer_index_locked(peer_id);
    if (idx2 >= 0) {
        g_loc.peer_meta[idx2].last_poke_sent_sec = current_time_sec();
    }
    unlock_state();
    return LOC_OK;
}

extern "C" size_t loc_share_get_peers(LocPeer* out_peers, size_t max_count) {
    if (!out_peers || max_count == 0) return 0;
    lock_state();
    size_t n = (g_loc.peer_count < max_count) ? g_loc.peer_count : max_count;
    for (size_t i = 0; i < n; i++) {
        out_peers[i] = g_loc.peers[i];
    }
    unlock_state();
    return n;
}

extern "C" size_t loc_share_get_peer_count(void) {
    lock_state();
    size_t n = g_loc.peer_count;
    unlock_state();
    return n;
}

extern "C" void loc_share_set_nearby_callback(loc_nearby_cb_t cb, void* user_data) {
    lock_state();
    g_loc.nearby_cb = cb;
    g_loc.nearby_ud = user_data;
    unlock_state();
}

extern "C" void loc_share_set_poke_callback(loc_poke_cb_t cb, void* user_data) {
    lock_state();
    g_loc.poke_cb = cb;
    g_loc.poke_ud = user_data;
    unlock_state();
}

extern "C" void loc_share_set_msg_callback(loc_msg_cb_t cb, void* user_data) {
    lock_state();
    g_loc.msg_cb = cb;
    g_loc.msg_ud = user_data;
    unlock_state();
}

extern "C" loc_status_t loc_share_get_peer_sas(const char* peer_id, char* out_sas, size_t cap) {
    if (!peer_id || !peer_id[0] || !out_sas || cap == 0) return LOC_ERR_INVALID_ARG;
    out_sas[0] = '\0';
    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    int idx = find_peer_index_locked(peer_id);
    if (idx < 0) {
        unlock_state();
        return LOC_ERR_NOT_FOUND;
    }
    if (!g_loc.peers[idx].has_e2ee || g_loc.peers[idx].sas_code[0] == '\0') {
        unlock_state();
        return LOC_ERR_NO_KEY;
    }
    safe_copy(out_sas, cap, g_loc.peers[idx].sas_code);
    unlock_state();
    return LOC_OK;
}

extern "C" loc_status_t loc_share_send_msg(const char* peer_id, const char* text) {
    if (!peer_id || peer_id[0] == '\0' || !text || text[0] == '\0') {
        return LOC_ERR_INVALID_ARG;
    }

    HeapBuf<SendMsgScratch> sc(1, true);
    if (!sc) return LOC_ERR_CRYPTO_FAIL;
    safe_copy(sc->clean_msg, sizeof(sc->clean_msg), text);

    lock_state();
    if (!g_loc.initialized) {
        unlock_state();
        return LOC_ERR_NOT_INIT;
    }
    if (g_loc.server_url[0] == '\0') {
        unlock_state();
        return LOC_ERR_NO_SERVER_URL;
    }
    int idx = find_peer_index_locked(peer_id);
    if (idx < 0) {
        unlock_state();
        return LOC_ERR_NOT_FOUND;
    }
    if (!g_loc.peer_meta[idx].has_session_key) {
        unlock_state();
        return LOC_ERR_NO_KEY;
    }

    double send_lat = 0.0, send_lon = 0.0;
    bool send_cached = false;
    if (g_loc.privacy == LOC_PRIVACY_PRECISE || g_loc.privacy == LOC_PRIVACY_FUZZY) {
        if (effective_fix_locked(&sc->fix)) {
            send_lat = sc->fix.lat;
            send_lon = sc->fix.lon;
            send_cached = sc->fix.is_cached;
            if (g_loc.privacy == LOC_PRIVACY_FUZZY) {
                uint32_t epoch = current_time_sec() / kFuzzyEpochSec;
                uint64_t seed = fnv1a_64(g_loc.device_id, strlen(g_loc.device_id),
                                         ((uint64_t)epoch << 32) ^ g_loc.fuzz_nonce);
                loc_apply_fuzzy_offset(sc->fix.lat, sc->fix.lon, seed, &send_lat, &send_lon);
            }
        }
    }

    uint32_t seq = next_tx_seq_locked();
    if (!encrypt_peer_envelope_locked((size_t)idx, send_lat, send_lon, 0.0,
                                      send_cached, g_loc.mood, sc->clean_msg, seq,
                                      sc->nonce_b64, sizeof(sc->nonce_b64),
                                      sc->ct_b64, sizeof(sc->ct_b64),
                                      sc->tag_b64, sizeof(sc->tag_b64))) {
        unlock_state();
        return LOC_ERR_CRYPTO_FAIL;
    }

    JsonDocument req;
    req["device_id"] = g_loc.device_id;
    req["device_token"] = g_loc.device_token;
    req["to"] = peer_id;
    JsonObject env = req["envelope"].to<JsonObject>();
    env["nonce"] = sc->nonce_b64;
    env["ct"] = sc->ct_b64;
    env["tag"] = sc->tag_b64;
    std::string body;
    serializeJson(req, body);
    unlock_state();
    sc.reset();

    std::string resp;
    int status = 0;
    bool http_ok = post_json("/v1/loc/msg", body.c_str(), resp, &status);
    if (status == 401) return LOC_ERR_AUTH_FAIL;
    if (status == 403 || status == 404) return LOC_ERR_NOT_FOUND;
    if (!http_ok) return LOC_ERR_HTTP_FAIL;

    JsonDocument rdoc;
    if (deserializeJson(rdoc, resp) != DeserializationError::Ok || !rdoc["ok"].as<bool>()) {
        return LOC_ERR_BAD_RESPONSE;
    }
    return LOC_OK;
}

/* ══════════════ 宿主机单测隔离桩 ══════════════ */
#ifdef CPET_HOST_TEST
extern "C" void loc_share_host_reset_all(void) {
    if (g_loc.pq_ek_cache) {
        pq_free(g_loc.pq_ek_cache, LOC_E2EE_PQ_EK_BYTES);
        g_loc.pq_ek_cache = nullptr;
    }
    loc_e2ee_zeroize(&g_loc, sizeof(g_loc));
    reset_loc_state(&g_loc);
    g_host_now_sec = 1700000000u;
    g_host_aldo3_on = false;
    g_host_http_fn = nullptr;
    g_host_http_ud = nullptr;
    g_host_nvs = HostNvsStore{};
}

extern "C" void loc_share_host_set_time_sec(uint32_t now_sec) {
    g_host_now_sec = now_sec;
}

extern "C" uint32_t loc_share_host_get_time_sec(void) {
    return g_host_now_sec;
}

extern "C" bool loc_share_host_aldo3_enabled(void) {
    return g_host_aldo3_on;
}

extern "C" void loc_share_host_set_http_hook(loc_host_http_post_fn fn, void* user_data) {
    g_host_http_fn = fn;
    g_host_http_ud = user_data;
}

extern "C" uint32_t loc_share_host_get_decrypt_fail_count(void) {
    return g_loc.decrypt_fail_count;
}

extern "C" uint32_t loc_share_host_get_replay_reject_count(void) {
    return g_loc.replay_reject_count;
}

extern "C" bool loc_share_host_get_sk(uint8_t out_sk[32]) {
    if (!out_sk || !g_loc.initialized || !g_loc.has_self_keys) return false;
    memcpy(out_sk, g_loc.sk_self, 32);
    return true;
}

extern "C" bool loc_share_host_get_peer_key(const char* peer_id, uint8_t out_key[32]) {
    if (!peer_id || !out_key || !g_loc.initialized) return false;
    int idx = find_peer_index_locked(peer_id);
    if (idx < 0 || !g_loc.peer_meta[idx].has_session_key) return false;
    memcpy(out_key, g_loc.peer_meta[idx].session_key, 32);
    return true;
}
#endif
