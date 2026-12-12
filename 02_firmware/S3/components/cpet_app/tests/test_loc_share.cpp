/**
 * @file test_loc_share.cpp
 * @brief 宿主机单测：校园好友多设备位置共享核心引擎（loc_share）
 */

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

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
#include <ArduinoJson.h>

#include "loc_share.h"
#include "loc_e2ee.h"

static int s_pass = 0;
static int s_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { \
        s_pass++; \
    } else { \
        s_fail++; \
        printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
    } \
} while (0)

struct MockHttpState {
    int         calls = 0;
    std::string last_url;
    std::string last_headers;
    std::string last_body;
    int         next_status = 200;
    std::string next_resp = "{\"ok\":true,\"peers\":[]}";
    bool        return_ok = true;
};

static bool mock_http_post(const char* url,
                           const char* headers_json,
                           const char* body,
                           char* out_resp,
                           size_t out_resp_cap,
                           int* out_status,
                           void* user_data) {
    auto* st = (MockHttpState*)user_data;
    st->calls++;
    st->last_url = url ? url : "";
    st->last_headers = headers_json ? headers_json : "";
    st->last_body = body ? body : "";
    if (out_status) *out_status = st->next_status;
    if (out_resp && out_resp_cap > 0) {
        snprintf(out_resp, out_resp_cap, "%s", st->next_resp.c_str());
    }
    return st->return_ok;
}

struct CallbackTracker {
    int  nearby_count = 0;
    char last_nearby_id[LOC_DEVICE_ID_MAX] = {0};
    int  poke_count = 0;
    char last_poke_id[LOC_DEVICE_ID_MAX] = {0};
    int  msg_count = 0;
    char last_msg_id[LOC_DEVICE_ID_MAX] = {0};
    char last_msg_sas[LOC_SAS_MAX] = {0};
    char last_msg_text[LOC_MSG_MAX] = {0};
};

static void on_nearby_cb(const LocPeer* peer, void* ud) {
    auto* tr = (CallbackTracker*)ud;
    tr->nearby_count++;
    snprintf(tr->last_nearby_id, sizeof(tr->last_nearby_id), "%s", peer->device_id);
}

static void on_poke_cb(const LocPeer* peer, void* ud) {
    auto* tr = (CallbackTracker*)ud;
    tr->poke_count++;
    snprintf(tr->last_poke_id, sizeof(tr->last_poke_id), "%s", peer->device_id);
}

static void on_msg_cb(const LocPeer* peer, const char* msg, void* ud) {
    auto* tr = (CallbackTracker*)ud;
    tr->msg_count++;
    snprintf(tr->last_msg_id, sizeof(tr->last_msg_id), "%s", peer->device_id);
    snprintf(tr->last_msg_sas, sizeof(tr->last_msg_sas), "%s", peer->sas_code);
    snprintf(tr->last_msg_text, sizeof(tr->last_msg_text), "%s", msg ? msg : "");
}

static bool hex_to_bytes(const char* hex, uint8_t* out, size_t len) {
    if (!hex || strlen(hex) != len * 2) return false;
    auto hv = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < len; i++) {
        int hi = hv(hex[i * 2]);
        int lo = hv(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static std::string build_peer_sync_resp_with_env(const char* peer_id, const char* peer_name,
                                                const char* peer_pk_b64, bool online,
                                                bool poked_me, uint32_t poke_ts,
                                                const char* self_id, const uint8_t key[32],
                                                double lat, double lon, bool cached,
                                                const char* mood, const char* msg, uint32_t seq,
                                                bool tamper_ct = false, bool tamper_tag = false) {
    JsonDocument pt_doc;
    pt_doc["lat"] = lat;
    pt_doc["lon"] = lon;
    pt_doc["alt"] = 0.0;
    pt_doc["cached"] = cached;
    pt_doc["mood"] = mood ? mood : "happy";
    pt_doc["msg"] = msg ? msg : "";
    pt_doc["seq"] = seq;
    std::string pt;
    serializeJson(pt_doc, pt);

    char aad[64];
    size_t aad_len = 0;
    loc_e2ee_format_aad(peer_id, self_id, aad, sizeof(aad), &aad_len);

    uint8_t nonce[12], tag[16];
    uint8_t ct[512];
    loc_e2ee_aead_encrypt(key, aad, aad_len, (const uint8_t*)pt.data(), pt.size(), nonce, ct, tag);
    if (tamper_ct && pt.size() > 0) ct[0] ^= 0x01u;
    if (tamper_tag) tag[15] ^= 0x01u;

    char nb64[LOC_E2EE_NONCE_B64_MAX], ctb64[800], tb64[LOC_E2EE_TAG_B64_MAX];
    loc_e2ee_b64_encode(nonce, sizeof(nonce), nb64, sizeof(nb64));
    loc_e2ee_b64_encode(ct, pt.size(), ctb64, sizeof(ctb64));
    loc_e2ee_b64_encode(tag, sizeof(tag), tb64, sizeof(tb64));

    JsonDocument resp;
    resp["ok"] = true;
    JsonArray peers = resp["peers"].to<JsonArray>();
    JsonObject po = peers.add<JsonObject>();
    po["device_id"] = peer_id;
    po["pet_name"] = peer_name;
    po["pubkey"] = peer_pk_b64;
    po["online"] = online;
    po["last_seen_sec"] = 1;
    po["poked_me"] = poked_me;
    po["poke_ts"] = poke_ts;

    JsonArray inbox = resp["inbox"].to<JsonArray>();
    JsonObject env = inbox.add<JsonObject>();
    env["from"] = peer_id;
    env["nonce"] = nb64;
    env["ct"] = ctb64;
    env["tag"] = tb64;

    std::string out;
    serializeJson(resp, out);
    return out;
}

int main(void) {
    printf("========================================\n");
    printf("  CyberPet loc_share 宿主机单元测试\n");
    printf("========================================\n");

    /* 1. Haversine 距离测试 */
    CHECK(loc_haversine_distance_m(31.2304, 121.4737, 31.2304, 121.4737) == 0.0f,
          "同点 Haversine 距离为 0m");
    float d_north_1deg = loc_haversine_distance_m(31.0, 121.0, 32.0, 121.0);
    CHECK(fabsf(d_north_1deg - 111194.9f) < 50.0f,
          "纬度差 1 度距离约 111.19km");
    float d_campus = loc_haversine_distance_m(31.230400, 121.473700, 31.230750, 121.473700);
    CHECK(d_campus > 35.0f && d_campus < 43.0f,
          "纬度差 0.00035 度约 38.9m");

    /* 2. 方位角与中文 8 方位映射 */
    CHECK(strcmp(loc_bearing_dir_cn(0), "北") == 0, "0° -> 北");
    CHECK(strcmp(loc_bearing_dir_cn(22), "北") == 0, "22° -> 北");
    CHECK(strcmp(loc_bearing_dir_cn(23), "东北") == 0, "23° -> 东北");
    CHECK(strcmp(loc_bearing_dir_cn(45), "东北") == 0, "45° -> 东北");
    CHECK(strcmp(loc_bearing_dir_cn(90), "东") == 0, "90° -> 东");
    CHECK(strcmp(loc_bearing_dir_cn(135), "东南") == 0, "135° -> 东南");
    CHECK(strcmp(loc_bearing_dir_cn(180), "南") == 0, "180° -> 南");
    CHECK(strcmp(loc_bearing_dir_cn(225), "西南") == 0, "225° -> 西南");
    CHECK(strcmp(loc_bearing_dir_cn(270), "西") == 0, "270° -> 西");
    CHECK(strcmp(loc_bearing_dir_cn(315), "西北") == 0, "315° -> 西北");
    CHECK(strcmp(loc_bearing_dir_cn(338), "北") == 0, "338° -> 北");

    uint16_t b_ne = loc_bearing_deg(31.2300, 121.4700, 31.2310, 121.4712);
    CHECK(b_ne >= 30 && b_ne <= 60 && strcmp(loc_bearing_dir_cn(b_ne), "东北") == 0,
          "东北向目标经纬度方位角判定正确");
    uint16_t b_w = loc_bearing_deg(31.2300, 121.4700, 31.2300, 121.4680);
    CHECK(b_w >= 265 && b_w <= 275 && strcmp(loc_bearing_dir_cn(b_w), "西") == 0,
          "正西向目标方位角约 270°");

    /* 3. ±150m 模糊偏移边界验证 */
    bool fuzz_ok = true;
    for (uint64_t seed = 1; seed <= 200; seed++) {
        double flat = 0.0, flon = 0.0;
        loc_apply_fuzzy_offset(31.230416, 121.473701, seed * 9973ULL, &flat, &flon);
        float d = loc_haversine_distance_m(31.230416, 121.473701, flat, flon);
        if (d <= 10.0f || d > 150.0f) {
            fuzz_ok = false;
            break;
        }
    }
    CHECK(fuzz_ok, "200 组模糊偏移距离全部落在 (10m, 150m] 边界内");

    double f1_lat = 0.0, f1_lon = 0.0, f2_lat = 0.0, f2_lon = 0.0;
    loc_apply_fuzzy_offset(30.0015, 120.0020, 42ULL, &f1_lat, &f1_lon);
    loc_apply_fuzzy_offset(30.0015, 120.0020, 42ULL, &f2_lat, &f2_lon);
    CHECK(f1_lat == f2_lat && f1_lon == f2_lon, "相同 seed 模糊偏移完全确定性一致");

    /* 4. 默认中继 URL + 初始化、随机 token 与 4 级隐私模式 + ALDO3 控制 + NVS 持久化 */
    loc_share_host_reset_all();
    {
        loc_share_config_t cfg_def = {};
        cfg_def.device_id_override = "CP-DEF000000001";
        CHECK(loc_share_init(&cfg_def) == LOC_OK, "无 server_url 时初始化成功");
        char srv_buf[LOC_URL_MAX] = {0};
        CHECK(loc_share_get_server_url(srv_buf, sizeof(srv_buf)) &&
                  strcmp(srv_buf, "https://relay.example.com") == 0,
              "NVS 未自定义时默认中继地址为 https://relay.example.com");
        CHECK(loc_share_set_server_url("http://custom.relay:9000") == LOC_OK,
              "LOC SERVER 覆盖中继地址成功");
        loc_share_deinit();
        CHECK(loc_share_init(&cfg_def) == LOC_OK, "覆盖地址后重启初始化成功");
        CHECK(loc_share_get_server_url(srv_buf, sizeof(srv_buf)) &&
                  strcmp(srv_buf, "http://custom.relay:9000") == 0,
              "重启后保留自定义 server_url 覆盖默认值");
    }

    loc_share_host_reset_all();
    loc_share_host_set_time_sec(1700000000u);
    MockHttpState http;
    loc_share_host_set_http_hook(mock_http_post, &http);

    loc_share_config_t cfg = {};
    cfg.server_url = "http://127.0.0.1:8765";
    cfg.pet_name = "煤球";
    cfg.device_id_override = "CP-A1B2C3D4E5F6";
    CHECK(loc_share_init(&cfg) == LOC_OK, "loc_share_init 成功");
    CHECK(strlen(loc_share_get_device_token()) == 32, "自动生成 32 位随机 device_token");
    CHECK(loc_share_get_privacy_mode() == LOC_PRIVACY_FUZZY, "默认隐私级别为 LOC_PRIVACY_FUZZY");
    CHECK(loc_share_host_aldo3_enabled(), "非 OFF 模式下 ALDO3 保持开启");

    std::string saved_token = loc_share_get_device_token();

    /* 5. 室内缓存回退 + NMEA 解析 + WiFi 指纹 */
    const char* nmea_ok =
        "$GNRMC,083559.00,A,3113.8250,N,12128.4220,E,0.00,0.00,081226,,,A*7E\r\n";
    /* Note: 测试同时覆盖 update_gnss_fix 与 feed_nmea */
    CHECK(loc_share_update_gnss_fix(true, 31.230416, 121.473701, 9, 1.1f) == LOC_OK,
          "更新有效 GNSS 坐标成功");

    loc_fix_t eff = {};
    CHECK(loc_share_get_effective_fix(&eff) && eff.valid && !eff.is_cached,
          "室外有效定位时 is_cached=false");

    /* 进室内无锁星，时间推进 120s */
    loc_share_host_set_time_sec(1700000120u);
    CHECK(loc_share_update_gnss_fix(false, 0.0, 0.0, 2, 99.0f) == LOC_OK,
          "更新室内无锁星状态");
    CHECK(loc_share_get_effective_fix(&eff) && eff.valid && eff.is_cached,
          "室内无锁星自动回退 last_known_fix 且 is_cached=true");
    CHECK(eff.cache_age_sec == 120u, "缓存时长 cache_age_sec 精确为 120s");
    CHECK(fabs(eff.lat - 31.230416) < 1e-6 && fabs(eff.lon - 121.473701) < 1e-6,
          "回退坐标等于最近一次有效 GNSS 坐标");

    /* 验证标准 $GPRMC NMEA 解析 */
    const char* rmc_valid = "$GPRMC,123519,A,3113.8000,N,12128.4000,E,022.4,084.4,230394,003.1,W*67";
    (void)nmea_ok;
    /* 构造正确校验和的一行 NMEA */
    char rmc_line[128];
    const char* body_nmea = "GNRMC,123519.00,A,3113.8000,N,12128.4000,E,0.0,0.0,081226,,,A";
    uint8_t csum = 0;
    for (size_t i = 0; body_nmea[i]; i++) csum ^= (uint8_t)body_nmea[i];
    snprintf(rmc_line, sizeof(rmc_line), "$%s*%02X\r\n", body_nmea, csum);
    (void)rmc_valid;
    CHECK(loc_share_feed_nmea(rmc_line, strlen(rmc_line)), "解析带合法校验和的 $GNRMC 成功");
    CHECK(loc_share_get_effective_fix(&eff) && !eff.is_cached && fabs(eff.lat - 31.23) < 1e-4,
          "NMEA 坐标已转为十进制度 (31.23, 121.4733)");

    /* 恢复到确定测试坐标 + 室内缓存态，验证模拟点位优先级 */
    loc_share_host_set_time_sec(1700000200u);
    loc_share_update_gnss_fix(true, 31.230416, 121.473701, 10, 0.9f);
    loc_share_host_set_time_sec(1700000260u);
    loc_share_update_gnss_fix(false, 0.0, 0.0, 0, 99.0f);

    loc_wifi_fp_t fps[2] = {
        {"aa:bb:cc:dd:ee:01", -55},
        {"aa:bb:cc:dd:ee:02", -72},
    };
    CHECK(loc_share_set_wifi_fp(fps, 2) == LOC_OK, "设置预留 WiFi 指纹成功");

    /* 6. E2EE 密码学标准向量校验（RFC 7748 X25519 + SHA-256 + NIST AES-256-GCM + SAS） */
    {
        /* RFC 7748 Section 6.1 */
        uint8_t alice_sk[32], alice_pk_exp[32], alice_pk_got[32];
        uint8_t bob_sk[32], bob_pk_exp[32], bob_pk_got[32];
        uint8_t shared_exp[32], shared_ab[32], shared_ba[32];
        hex_to_bytes("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", alice_sk, 32);
        hex_to_bytes("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", alice_pk_exp, 32);
        hex_to_bytes("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", bob_sk, 32);
        hex_to_bytes("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", bob_pk_exp, 32);
        hex_to_bytes("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", shared_exp, 32);

        CHECK(loc_e2ee_pub_from_priv(alice_sk, alice_pk_got) && memcmp(alice_pk_got, alice_pk_exp, 32) == 0,
              "RFC 7748 Alice 公钥派生精确匹配");
        CHECK(loc_e2ee_pub_from_priv(bob_sk, bob_pk_got) && memcmp(bob_pk_got, bob_pk_exp, 32) == 0,
              "RFC 7748 Bob 公钥派生精确匹配");
        CHECK(loc_e2ee_x25519(alice_sk, bob_pk_exp, shared_ab) && memcmp(shared_ab, shared_exp, 32) == 0,
              "RFC 7748 Alice->Bob 共享秘密精确匹配");
        CHECK(loc_e2ee_x25519(bob_sk, alice_pk_exp, shared_ba) && memcmp(shared_ba, shared_exp, 32) == 0,
              "RFC 7748 Bob->Alice 共享秘密精确匹配");

        /* KDF + SAS 对称一致性 */
        uint8_t kab_a[32], kab_b[32];
        CHECK(loc_e2ee_derive_session_key(alice_sk, bob_pk_exp, kab_a) &&
              loc_e2ee_derive_session_key(bob_sk, alice_pk_exp, kab_b) &&
              memcmp(kab_a, kab_b, 32) == 0,
              "双方派生 256-bit 会话密钥 K_ab 完全一致");
        char sas_ab[8] = {0}, sas_ba[8] = {0};
        CHECK(loc_e2ee_compute_sas(alice_pk_exp, bob_pk_exp, sas_ab) &&
              loc_e2ee_compute_sas(bob_pk_exp, alice_pk_exp, sas_ba) &&
              strlen(sas_ab) == 4 && strcmp(sas_ab, sas_ba) == 0,
              "4 位面对面 SAS 核验码双方完全对称一致");

        /* NIST SP 800-38D AES-256-GCM Test Case 14 */
        uint8_t gcm_key[32] = {0}, gcm_iv[12] = {0}, gcm_pt[16] = {0}, gcm_ct[16] = {0}, gcm_tag[16] = {0};
        uint8_t gcm_tag_exp[16];
        hex_to_bytes("530f8afbc74536b9a963b4f1c4cb738b", gcm_tag_exp, 16);
        /* Test Case 13 (key=0, iv=0, pt=empty) */
        CHECK(loc_e2ee_aead_encrypt_with_nonce(gcm_key, gcm_iv, nullptr, 0, nullptr, 0, nullptr, gcm_tag) &&
              memcmp(gcm_tag, gcm_tag_exp, 16) == 0,
              "NIST AES-256-GCM 空明文标准向量 Tag 精确匹配");

        /* Test Case 15: 256-bit key, 96-bit IV, 60B PT, 20B AAD */
        uint8_t tc15_key[32], tc15_iv[12], tc15_pt[60], tc15_aad[20], tc15_ct_exp[60], tc15_tag_exp[16];
        hex_to_bytes("feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308", tc15_key, 32);
        hex_to_bytes("cafebabefacedbaddecaf888", tc15_iv, 12);
        hex_to_bytes("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
                     "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39", tc15_pt, 60);
        hex_to_bytes("feedfacedeadbeeffeedfacedeadbeefabaddad2", tc15_aad, 20);
        hex_to_bytes("522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa"
                     "8cb08e48590dbb3da7b08b1056828838c5f61e6393ba7a0abcc9f662", tc15_ct_exp, 60);
        hex_to_bytes("76fc6ece0f4e1768cddf8853bb2d551b", tc15_tag_exp, 16);
        uint8_t tc15_ct[60], tc15_tag[16], tc15_dec[60];
        CHECK(loc_e2ee_aead_encrypt_with_nonce(tc15_key, tc15_iv, (const char*)tc15_aad, 20,
                                               tc15_pt, 60, tc15_ct, tc15_tag) &&
              memcmp(tc15_ct, tc15_ct_exp, 60) == 0 &&
              memcmp(tc15_tag, tc15_tag_exp, 16) == 0,
              "NIST AES-256-GCM (60B PT + 20B AAD) 密文与 Tag 精确匹配");
        CHECK(loc_e2ee_aead_decrypt(tc15_key, tc15_iv, (const char*)tc15_aad, 20,
                                    tc15_ct, 60, tc15_tag, tc15_dec) &&
              memcmp(tc15_dec, tc15_pt, 60) == 0,
              "NIST AES-256-GCM 解密还原精确匹配");
        tc15_aad[0] ^= 0x01u;
        CHECK(!loc_e2ee_aead_decrypt(tc15_key, tc15_iv, (const char*)tc15_aad, 20,
                                     tc15_ct, 60, tc15_tag, tc15_dec),
              "篡改 1 bit AAD 立即拒绝解密");
        (void)gcm_ct;
        (void)gcm_pt;
    }

    /* 6b. 为后续四级隐私 E2EE 编解码准备一位已配对好友 B */
    uint8_t peer_b_sk[32], peer_b_pk[32];
    loc_e2ee_gen_keypair(peer_b_sk, peer_b_pk);
    char peer_b_pk_b64[LOC_E2EE_PK_B64_MAX] = {0};
    loc_e2ee_b64_encode(peer_b_pk, 32, peer_b_pk_b64, sizeof(peer_b_pk_b64));

    http.next_status = 200;
    {
        JsonDocument pdoc;
        pdoc["ok"] = true;
        pdoc["peer"]["device_id"] = "CP-112233445566";
        pdoc["peer"]["pet_name"] = "年糕";
        pdoc["peer"]["pubkey"] = peer_b_pk_b64;
        serializeJson(pdoc, http.next_resp);
    }
    LocPeer added_pre = {};
    CHECK(loc_share_add_friend_by_code("739104", &added_pre) == LOC_OK && added_pre.has_e2ee,
          "配对绑定同步完成 Curve25519 公钥交换并启用 E2EE");

    char self_pk_b64[LOC_E2EE_PK_B64_MAX] = {0};
    char self_fp[LOC_FINGERPRINT_MAX] = {0};
    CHECK(loc_share_get_pubkey_b64(self_pk_b64, sizeof(self_pk_b64)) &&
          loc_share_get_pubkey_fingerprint(self_fp, sizeof(self_fp)) && strlen(self_fp) == 12,
          "本机公钥 Base64 与 12 位短指纹可查询");
    uint8_t self_pk[32];
    size_t self_pk_len = 0;
    loc_e2ee_b64_decode(self_pk_b64, strlen(self_pk_b64), self_pk, 32, &self_pk_len);
    uint8_t peer_b_kab[32];
    loc_e2ee_derive_session_key(peer_b_sk, self_pk, peer_b_kab);

    char sas_self[LOC_SAS_MAX] = {0}, sas_peer_b[LOC_SAS_MAX] = {0};
    loc_e2ee_compute_sas(peer_b_pk, self_pk, sas_peer_b);
    CHECK(loc_share_get_peer_sas("CP-112233445566", sas_self, sizeof(sas_self)) == LOC_OK &&
          strcmp(sas_self, sas_peer_b) == 0,
          "本机与好友 B 算出的 4 位 SAS 确认码完全一致");

    /* 6c. 四级隐私零明文 E2EE JSON 编解码校验 */
    char req_json[4096];

    /* FUZZY 模式：零明文坐标，仅 envelopes[peer_id] 密文 */
    CHECK(loc_share_build_sync_json(req_json, sizeof(req_json)), "FUZZY 模式生成 E2EE sync JSON");
    {
        CHECK(strstr(req_json, "31.230416") == nullptr &&
              strstr(req_json, "121.473701") == nullptr &&
              strstr(req_json, "happy") == nullptr,
              "FUZZY sync 请求体绝对不含任何明文坐标或心情");
        JsonDocument d;
        CHECK(deserializeJson(d, req_json) == DeserializationError::Ok, "FUZZY E2EE JSON 可解析");
        CHECK(strcmp(d["mode"] | "", "e2ee") == 0, "FUZZY mode == e2ee");
        CHECK(!d["lat"].is<double>() && !d["lon"].is<double>() && !d["msg"].is<const char*>(),
              "sync 顶层绝不含 lat/lon/msg 明文字段");

        JsonObjectConst env = d["envelopes"]["CP-112233445566"].as<JsonObjectConst>();
        uint8_t n[12], tag[16], ct[512], pt[512];
        size_t nl = 0, tl = 0, cl = 0;
        const char* nb = env["nonce"] | "";
        const char* cb = env["ct"] | "";
        const char* tb = env["tag"] | "";
        CHECK(loc_e2ee_b64_decode(nb, strlen(nb), n, sizeof(n), &nl) && nl == 12 &&
              loc_e2ee_b64_decode(tb, strlen(tb), tag, sizeof(tag), &tl) && tl == 16 &&
              loc_e2ee_b64_decode(cb, strlen(cb), ct, sizeof(ct), &cl) && cl > 0,
              "FUZZY 信封 nonce(12B)/ct/tag(16B) 格式合法");

        char aad[64];
        size_t aad_len = 0;
        loc_e2ee_format_aad("CP-A1B2C3D4E5F6", "CP-112233445566", aad, sizeof(aad), &aad_len);
        CHECK(loc_e2ee_aead_decrypt(peer_b_kab, n, aad, aad_len, ct, cl, tag, pt),
              "好友 B 使用 K_ab 解密 FUZZY 信封成功");
        pt[cl] = '\0';
        JsonDocument ptd;
        deserializeJson(ptd, (const char*)pt, cl);
        double dlat = ptd["lat"] | 0.0;
        double dlon = ptd["lon"] | 0.0;
        float offset_m = loc_haversine_distance_m(31.230416, 121.473701, dlat, dlon);
        CHECK(offset_m > 10.0f && offset_m <= 150.0f, "FUZZY 解密后坐标已脱敏且偏移 <=150m");
        CHECK((ptd["cached"] | false) == true && strcmp(ptd["mood"] | "", "happy") == 0,
              "FUZZY 明文载荷携带 cached 标记与心情");
    }

    /* PRECISE 模式：同样走 E2EE 信封，解密得精确坐标 */
    CHECK(loc_share_set_privacy_mode(LOC_PRIVACY_PRECISE) == LOC_OK, "切换 PRECISE 模式");
    CHECK(loc_share_build_sync_json(req_json, sizeof(req_json)), "PRECISE 模式生成 E2EE sync JSON");
    {
        CHECK(strstr(req_json, "31.230416") == nullptr && strstr(req_json, "121.473701") == nullptr,
              "PRECISE sync 请求体同样零明文坐标");
        JsonDocument d;
        deserializeJson(d, req_json);
        JsonObjectConst env = d["envelopes"]["CP-112233445566"].as<JsonObjectConst>();
        uint8_t n[12], tag[16], ct[512], pt[512];
        size_t nl = 0, tl = 0, cl = 0;
        loc_e2ee_b64_decode(env["nonce"] | "", strlen(env["nonce"] | ""), n, sizeof(n), &nl);
        loc_e2ee_b64_decode(env["tag"] | "", strlen(env["tag"] | ""), tag, sizeof(tag), &tl);
        loc_e2ee_b64_decode(env["ct"] | "", strlen(env["ct"] | ""), ct, sizeof(ct), &cl);
        char aad[64];
        size_t aad_len = 0;
        loc_e2ee_format_aad("CP-A1B2C3D4E5F6", "CP-112233445566", aad, sizeof(aad), &aad_len);
        CHECK(loc_e2ee_aead_decrypt(peer_b_kab, n, aad, aad_len, ct, cl, tag, pt),
              "好友 B 解密 PRECISE 信封成功");
        pt[cl] = '\0';
        JsonDocument ptd;
        deserializeJson(ptd, (const char*)pt, cl);
        CHECK(fabs((ptd["lat"] | 0.0) - 31.230416) < 1e-6 &&
              fabs((ptd["lon"] | 0.0) - 121.473701) < 1e-6,
              "PRECISE 解密还原精确经纬度");
    }

    /* GHOST 模式（隐身：发 offline 且无 envelopes/lat/lon） */
    CHECK(loc_share_set_privacy_mode(LOC_PRIVACY_GHOST) == LOC_OK, "切换 GHOST 隐身模式");
    CHECK(loc_share_build_sync_json(req_json, sizeof(req_json)), "GHOST 模式生成 sync JSON");
    {
        JsonDocument d;
        deserializeJson(d, req_json);
        CHECK(strcmp(d["mode"] | "", "offline") == 0, "GHOST mode == offline");
        CHECK(!d["lat"].is<double>() && !d["lon"].is<double>() && !d["envelopes"].is<JsonObjectConst>(),
              "GHOST 请求绝不含 lat/lon/envelopes");
    }

    /* OFF 模式（断 ALDO3 且停上报） */
    CHECK(loc_share_set_privacy_mode(LOC_PRIVACY_OFF) == LOC_OK, "切换 OFF 关闭模式");
    CHECK(!loc_share_host_aldo3_enabled(), "OFF 模式断掉 ALDO3 电源轨");
    CHECK(!loc_share_build_sync_json(req_json, sizeof(req_json)), "OFF 模式禁止构建上报 JSON");
    int calls_before_off = http.calls;
    CHECK(loc_share_sync() == LOC_ERR_PRIVACY_OFF && http.calls == calls_before_off,
          "OFF 模式调用 sync 返回 LOC_ERR_PRIVACY_OFF 且零网络请求");

    /* 重启恢复 NVS 验证（含私钥 sk_self 与好友公钥/SAS 恢复） */
    loc_share_deinit();
    loc_share_config_t cfg_reinit = {};
    cfg_reinit.device_id_override = "CP-A1B2C3D4E5F6";
    CHECK(loc_share_init(&cfg_reinit) == LOC_OK, "重启后重新初始化成功");
    CHECK(loc_share_get_privacy_mode() == LOC_PRIVACY_OFF, "重启后从 NVS 恢复 OFF 隐私模式");
    CHECK(!loc_share_host_aldo3_enabled(), "重启恢复 OFF 后 ALDO3 仍保持关闭");
    CHECK(saved_token == loc_share_get_device_token(), "重启后从 NVS 恢复相同 device_token");
    CHECK(loc_share_get_effective_fix(&eff) && eff.valid && eff.is_cached,
          "重启后从 NVS 恢复 last_known_fix 室内缓存");
    char self_pk_after[LOC_E2EE_PK_B64_MAX] = {0};
    char sas_after[LOC_SAS_MAX] = {0};
    CHECK(loc_share_get_pubkey_b64(self_pk_after, sizeof(self_pk_after)) &&
          strcmp(self_pk_after, self_pk_b64) == 0,
          "重启后从 NVS 恢复相同 Curve25519 公私钥对");
    CHECK(loc_share_get_peer_sas("CP-112233445566", sas_after, sizeof(sas_after)) == LOC_OK &&
          strcmp(sas_after, sas_self) == 0,
          "重启后从 NVS 恢复好友公钥与一致 4 位 SAS");

    /* 7. 模拟坐标 + 好友配对/拍一拍冷却/E2EE短消息/1-bit篡改拒收/重放拒收/移除 + <50m 靠近边缘触发回调 */
    loc_share_set_privacy_mode(LOC_PRIVACY_PRECISE);
    CHECK(loc_share_host_aldo3_enabled(), "切回 PRECISE 后自动恢复 ALDO3");
    CHECK(loc_share_set_simulated_fix(31.230416, 121.473701) == LOC_OK, "设置桌面模拟坐标成功");
    CHECK(loc_share_is_simulated_fix(), "模拟坐标标记激活");

    /* 配对码申请 */
    http.next_status = 200;
    http.next_resp = "{\"ok\":true,\"pair_code\":\"482910\",\"expires_in\":600}";
    char code6[LOC_PAIR_CODE_LEN] = {0};
    uint32_t ttl = 0;
    CHECK(loc_share_refresh_pair_code(code6, sizeof(code6), &ttl) == LOC_OK, "申请 6 位配对码成功");
    CHECK(strcmp(code6, "482910") == 0 && ttl == 600u, "配对码为 482910 且 TTL=600s");
    {
        JsonDocument cd;
        deserializeJson(cd, http.last_body);
        CHECK(strcmp(cd["pubkey"] | "", self_pk_b64) == 0, "pair/create 请求自动携带本机 Base64 公钥");
    }

    /* 拦截非 6 位码 */
    CHECK(loc_share_add_friend_by_code("12ab", nullptr) == LOC_ERR_INVALID_CODE,
          "拦截非 6 位数字配对码");

    /* 拍一拍 + 30s 冷却防刷屏 */
    http.next_resp = "{\"ok\":true,\"cooldown_sec\":30}";
    CHECK(loc_share_send_poke("CP-112233445566", nullptr) == LOC_OK, "首次拍一拍发送成功");
    uint32_t retry_sec = 0;
    loc_share_host_set_time_sec(1700000270u); /* +10s */
    CHECK(loc_share_send_poke("CP-112233445566", &retry_sec) == LOC_ERR_COOLDOWN && retry_sec == 20u,
          "10s 内再次拍一拍被 30s 冷却拦截且 retry_after=20s");
    loc_share_host_set_time_sec(1700000291u); /* +31s */
    CHECK(loc_share_send_poke("CP-112233445566", nullptr) == LOC_OK, "超过 30s 冷却后可再次拍一拍");

    /* E2EE 发送短消息 LOC MSG */
    http.next_status = 200;
    http.next_resp = "{\"ok\":true}";
    CHECK(loc_share_send_msg("CP-112233445566", "我在三楼自习室") == LOC_OK, "发送 E2EE 短消息成功");
    {
        CHECK(http.last_url.find("/v1/loc/msg") != std::string::npos, "短消息走 POST /v1/loc/msg");
        CHECK(http.last_body.find("自习室") == std::string::npos,
              "短消息请求体绝不含任何明文消息文本");
        JsonDocument md;
        deserializeJson(md, http.last_body);
        uint8_t n[12], tag[16], ct[512], pt[512];
        size_t nl = 0, tl = 0, cl = 0;
        loc_e2ee_b64_decode(md["envelope"]["nonce"] | "", strlen(md["envelope"]["nonce"] | ""), n, sizeof(n), &nl);
        loc_e2ee_b64_decode(md["envelope"]["tag"] | "", strlen(md["envelope"]["tag"] | ""), tag, sizeof(tag), &tl);
        loc_e2ee_b64_decode(md["envelope"]["ct"] | "", strlen(md["envelope"]["ct"] | ""), ct, sizeof(ct), &cl);
        char aad[64];
        size_t aad_len = 0;
        loc_e2ee_format_aad("CP-A1B2C3D4E5F6", "CP-112233445566", aad, sizeof(aad), &aad_len);
        CHECK(loc_e2ee_aead_decrypt(peer_b_kab, n, aad, aad_len, ct, cl, tag, pt),
              "好友 B 用 K_ab 解密收到的短消息成功");
        pt[cl] = '\0';
        JsonDocument ptd;
        deserializeJson(ptd, (const char*)pt, cl);
        CHECK(strcmp(ptd["msg"] | "", "我在三楼自习室") == 0 && (ptd["seq"] | 0u) > 0u,
              "解密还原完整中文短消息与单调 seq");
    }

    /* <50m 靠近边缘触发 + poke + E2EE msg 事件回调 */
    CallbackTracker cb_tr;
    loc_share_set_nearby_callback(on_nearby_cb, &cb_tr);
    loc_share_set_poke_callback(on_poke_cb, &cb_tr);
    loc_share_set_msg_callback(on_msg_cb, &cb_tr);

    /* 场景 A: 好友 B 发送 E2EE 加密信封在 ~111m 外 (>=50m)，不触发 nearby */
    http.next_resp = build_peer_sync_resp_with_env(
        "CP-112233445566", "年糕", peer_b_pk_b64, true, false, 0,
        "CP-A1B2C3D4E5F6", peer_b_kab, 31.231416, 121.473701, false, "happy", "", 10);
    CHECK(loc_share_sync() == LOC_OK, "同步并解密 111m 外好友 E2EE 信封成功");
    CHECK(cb_tr.nearby_count == 0, "距离 >=50m 不触发靠近回调");

    LocPeer peers[LOC_MAX_PEERS];
    size_t pn = loc_share_get_peers(peers, LOC_MAX_PEERS);
    CHECK(pn == 1 && peers[0].distance_m > 100.0f && strcmp(peers[0].bearing_dir, "北") == 0,
          "E2EE 解密后计算正北 ~111m 距离与方位正确");

    /* 场景 B: 好友走近到 ~28m (<50m) + poke + E2EE 短消息 */
    http.next_resp = build_peer_sync_resp_with_env(
        "CP-112233445566", "年糕", peer_b_pk_b64, true, true, 1700000291,
        "CP-A1B2C3D4E5F6", peer_b_kab, 31.230666, 121.473701, false, "curious", "到图书馆啦!", 11);
    CHECK(loc_share_sync() == LOC_OK, "同步 28m 内好友 E2EE 信封成功");
    CHECK(cb_tr.nearby_count == 1 && strcmp(cb_tr.last_nearby_id, "CP-112233445566") == 0,
          "首次进入 <50m 触发 1 次靠近回调");
    CHECK(cb_tr.poke_count == 1 && strcmp(cb_tr.last_poke_id, "CP-112233445566") == 0,
          "收到拍一拍触发 poke 回调");
    CHECK(cb_tr.msg_count == 1 && strcmp(cb_tr.last_msg_text, "到图书馆啦!") == 0 &&
          strcmp(cb_tr.last_msg_sas, sas_self) == 0,
          "收到 E2EE 短消息触发 msg 回调并携带 4 位 SAS");

    /* 场景 B2: 1-bit 密文篡改立即拒收 + 1-bit Tag 篡改立即拒收 */
    uint32_t fail_before = loc_share_host_get_decrypt_fail_count();
    http.next_resp = build_peer_sync_resp_with_env(
        "CP-112233445566", "年糕", peer_b_pk_b64, true, false, 0,
        "CP-A1B2C3D4E5F6", peer_b_kab, 31.239999, 121.479999, false, "evil", "篡改消息", 12,
        true, false);
    CHECK(loc_share_sync() == LOC_OK &&
          loc_share_host_get_decrypt_fail_count() == fail_before + 1 &&
          cb_tr.msg_count == 1,
          "1-bit 密文篡改被 GCM Tag 立即拒收，坐标与消息均不被接受");

    http.next_resp = build_peer_sync_resp_with_env(
        "CP-112233445566", "年糕", peer_b_pk_b64, true, false, 0,
        "CP-A1B2C3D4E5F6", peer_b_kab, 31.239999, 121.479999, false, "evil", "篡改Tag", 13,
        false, true);
    CHECK(loc_share_sync() == LOC_OK &&
          loc_share_host_get_decrypt_fail_count() == fail_before + 2 &&
          cb_tr.msg_count == 1,
          "1-bit GCM Tag 篡改立即拒收");

    /* 场景 B3: seq 重放攻击拒收 (seq=11 <= rx_seq=11, seq=9 < rx_seq=11) */
    uint32_t rep_before = loc_share_host_get_replay_reject_count();
    http.next_resp = build_peer_sync_resp_with_env(
        "CP-112233445566", "年糕", peer_b_pk_b64, true, false, 0,
        "CP-A1B2C3D4E5F6", peer_b_kab, 31.230666, 121.473701, false, "curious", "重放消息!", 11);
    CHECK(loc_share_sync() == LOC_OK &&
          loc_share_host_get_replay_reject_count() == rep_before + 1 &&
          cb_tr.msg_count == 1,
          "相同 seq=11 重放密文被单调递增校验拒收，不重复投递");

    /* 场景 B4: 服务器 MITM 替换已绑定好友公钥 -> 被客户端公钥钉扎拒绝 */
    {
        uint8_t evil_sk[32], evil_pk[32], evil_kab[32];
        loc_e2ee_gen_keypair(evil_sk, evil_pk);
        loc_e2ee_derive_session_key(evil_sk, self_pk, evil_kab);
        char evil_pk_b64[LOC_E2EE_PK_B64_MAX] = {0};
        loc_e2ee_b64_encode(evil_pk, 32, evil_pk_b64, sizeof(evil_pk_b64));
        uint32_t fail_mitm = loc_share_host_get_decrypt_fail_count();
        http.next_resp = build_peer_sync_resp_with_env(
            "CP-112233445566", "年糕", evil_pk_b64, true, false, 0,
            "CP-A1B2C3D4E5F6", evil_kab, 31.230666, 121.473701, false, "evil", "MITM攻击!", 12);
        CHECK(loc_share_sync() == LOC_OK &&
              loc_share_host_get_decrypt_fail_count() == fail_mitm + 1 &&
              cb_tr.msg_count == 1,
              "中继替换好友公钥发起 MITM 时被本地钉扎拒绝且密文校验失败");
        char sas_check[LOC_SAS_MAX] = {0};
        CHECK(loc_share_get_peer_sas("CP-112233445566", sas_check, sizeof(sas_check)) == LOC_OK &&
              strcmp(sas_check, sas_self) == 0,
              "MITM 尝试后本地 SAS 与已钉扎公钥保持不变");
    }

    /* 场景 C: 好友仍在 <50m (~15m) -> 边缘触发不应重复触发 */
    http.next_resp = build_peer_sync_resp_with_env(
        "CP-112233445566", "年糕", peer_b_pk_b64, true, false, 0,
        "CP-A1B2C3D4E5F6", peer_b_kab, 31.230550, 121.473701, false, "happy", "", 14);
    CHECK(loc_share_sync() == LOC_OK, "持续停留在 <50m 内同步");
    CHECK(cb_tr.nearby_count == 1, "停留在 <50m 内不重复触发边缘回调");

    /* 场景 D: 好友离开 >=50m 再回到 <50m -> 再次触发 */
    http.next_resp = build_peer_sync_resp_with_env(
        "CP-112233445566", "年糕", peer_b_pk_b64, true, false, 0,
        "CP-A1B2C3D4E5F6", peer_b_kab, 31.231500, 121.473701, false, "happy", "", 15);
    loc_share_sync();
    http.next_resp = build_peer_sync_resp_with_env(
        "CP-112233445566", "年糕", peer_b_pk_b64, true, false, 0,
        "CP-A1B2C3D4E5F6", peer_b_kab, 31.230550, 121.473701, false, "happy", "", 16);
    loc_share_sync();
    CHECK(cb_tr.nearby_count == 2, "离开 >=50m 后重新进入 <50m 再次边缘触发");

    /* 场景 E: 重启后发送 seq 严格单调递增（防止对端误判重放） */
    {
        char before_json[4096];
        loc_share_build_sync_json(before_json, sizeof(before_json));
        JsonDocument bd;
        deserializeJson(bd, before_json);
        JsonObjectConst env_b4 = bd["envelopes"]["CP-112233445566"].as<JsonObjectConst>();
        uint8_t n[12], tag[16], ct[512], pt[512];
        size_t nl = 0, tl = 0, cl = 0;
        loc_e2ee_b64_decode(env_b4["nonce"] | "", strlen(env_b4["nonce"] | ""), n, sizeof(n), &nl);
        loc_e2ee_b64_decode(env_b4["tag"] | "", strlen(env_b4["tag"] | ""), tag, sizeof(tag), &tl);
        loc_e2ee_b64_decode(env_b4["ct"] | "", strlen(env_b4["ct"] | ""), ct, sizeof(ct), &cl);
        char aad[64];
        size_t aad_len = 0;
        loc_e2ee_format_aad("CP-A1B2C3D4E5F6", "CP-112233445566", aad, sizeof(aad), &aad_len);
        loc_e2ee_aead_decrypt(peer_b_kab, n, aad, aad_len, ct, cl, tag, pt);
        pt[cl] = '\0';
        JsonDocument ptd1;
        deserializeJson(ptd1, (const char*)pt, cl);
        uint32_t seq_before = ptd1["seq"] | 0u;

        loc_share_deinit();
        loc_share_init(&cfg_reinit);
        loc_share_set_privacy_mode(LOC_PRIVACY_PRECISE);
        loc_share_set_simulated_fix(31.230416, 121.473701);
        loc_share_set_nearby_callback(on_nearby_cb, &cb_tr);
        loc_share_set_poke_callback(on_poke_cb, &cb_tr);
        loc_share_set_msg_callback(on_msg_cb, &cb_tr);

        char after_json[4096];
        loc_share_build_sync_json(after_json, sizeof(after_json));
        JsonDocument ad;
        deserializeJson(ad, after_json);
        JsonObjectConst env_af = ad["envelopes"]["CP-112233445566"].as<JsonObjectConst>();
        loc_e2ee_b64_decode(env_af["nonce"] | "", strlen(env_af["nonce"] | ""), n, sizeof(n), &nl);
        loc_e2ee_b64_decode(env_af["tag"] | "", strlen(env_af["tag"] | ""), tag, sizeof(tag), &tl);
        loc_e2ee_b64_decode(env_af["ct"] | "", strlen(env_af["ct"] | ""), ct, sizeof(ct), &cl);
        loc_e2ee_aead_decrypt(peer_b_kab, n, aad, aad_len, ct, cl, tag, pt);
        pt[cl] = '\0';
        JsonDocument ptd2;
        deserializeJson(ptd2, (const char*)pt, cl);
        uint32_t seq_after = ptd2["seq"] | 0u;
        CHECK(seq_after > seq_before, "重启后加密信封 seq 严格单调递增");
    }

    /* 移除好友 */
    http.next_resp = "{\"ok\":true}";
    CHECK(loc_share_remove_friend("CP-112233445566") == LOC_OK, "移除好友成功");
    CHECK(loc_share_get_peer_count() == 0, "移除后本地 LocPeer 列表为空");

    /* ══════════════ 场景 F: PQC ML-KEM-512 + X25519 混合密钥交换与 1-RTT 握手 ══════════════ */
    {
        /* F1: loc_e2ee ML-KEM-512 原语与混合 KDF / SAS 对称性 */
        uint8_t seed_a[LOC_E2EE_PQ_SEED_BYTES] = {0};
        CHECK(loc_e2ee_pq_gen_seed(seed_a), "loc_e2ee_pq_gen_seed 生成 64B 种子成功");

        uint8_t ek1[LOC_E2EE_PQ_EK_BYTES], dk1[LOC_E2EE_PQ_DK_BYTES];
        uint8_t ek2[LOC_E2EE_PQ_EK_BYTES], dk2[LOC_E2EE_PQ_DK_BYTES];
        CHECK(loc_e2ee_pq_keygen_from_seed(seed_a, ek1, dk1) &&
              loc_e2ee_pq_keygen_from_seed(seed_a, ek2, dk2) &&
              memcmp(ek1, ek2, sizeof(ek1)) == 0 &&
              memcmp(dk1, dk2, sizeof(dk1)) == 0,
              "同一 64B pq_seed 确定性还原完全一致的 ek[800]/dk[1632]");

        uint8_t ct_p[LOC_E2EE_PQ_CT_BYTES], ss_enc[LOC_E2EE_PQ_SS_BYTES], ss_dec[LOC_E2EE_PQ_SS_BYTES];
        CHECK(loc_e2ee_pq_encaps(ek1, ct_p, ss_enc) &&
              loc_e2ee_pq_decaps(ct_p, dk1, ss_dec) &&
              memcmp(ss_enc, ss_dec, LOC_E2EE_PQ_SS_BYTES) == 0,
              "ML-KEM-512 封装/解封装共享秘密一致");

        uint8_t bad_ek[LOC_E2EE_PQ_EK_BYTES], bad_ss[LOC_E2EE_PQ_SS_BYTES];
        memcpy(bad_ek, ek1, sizeof(bad_ek));
        bad_ek[0] = 0xFF;
        bad_ek[1] = 0x0F;
        CHECK(!loc_e2ee_pq_encaps(bad_ek, ct_p, bad_ss),
              "越界/非法 ML-KEM-512 公钥被 encaps 拒绝");

        uint8_t ss_x[32];
        memset(ss_x, 0x5A, sizeof(ss_x));
        uint8_t k_hyb1[32], k_hyb2[32];
        char sas_hyb1[8] = {0}, sas_hyb2[8] = {0};
        CHECK(loc_e2ee_derive_pq_hybrid_key(ss_x, ss_enc, k_hyb1) &&
              loc_e2ee_derive_pq_hybrid_key(ss_x, ss_dec, k_hyb2) &&
              memcmp(k_hyb1, k_hyb2, 32) == 0,
              "混合 KDF 派生出完全一致的 32B 会话密钥 K_ab");
        CHECK(loc_e2ee_compute_pq_sas(ss_x, ss_enc, sas_hyb1) &&
              loc_e2ee_compute_pq_sas(ss_x, ss_dec, sas_hyb2) &&
              strlen(sas_hyb1) == 4 && strcmp(sas_hyb1, sas_hyb2) == 0,
              "混合 4 位 SAS 双方一致且为 4 位数字");

        /* 多步 HTTP 顺序桩 */
        struct SeqHttp {
            std::vector<std::string> urls;
            std::vector<std::string> bodies;
            std::vector<std::string> resps;
            size_t idx = 0;
        } seq_http;

        auto seq_hook = [](const char* url, const char*, const char* body,
                           char* out_resp, size_t out_cap, int* out_status, void* ud) -> bool {
            auto* sh = (SeqHttp*)ud;
            sh->urls.push_back(url ? url : "");
            sh->bodies.push_back(body ? body : "");
            if (out_status) *out_status = 200;
            std::string r = (sh->idx < sh->resps.size()) ? sh->resps[sh->idx++] : "{\"ok\":true}";
            if (out_resp && out_cap > 0) snprintf(out_resp, out_cap, "%s", r.c_str());
            return true;
        };

        /* F2: 角色 A (pair/create -> sync pq_handshakes) 与 B 完成 1-RTT PQC 握手 */
        loc_share_host_set_http_hook(seq_hook, &seq_http);
        seq_http.resps.push_back("{\"ok\":true,\"pair_code\":\"654321\",\"expires_in\":600}");

        char a_code[16] = {0};
        uint32_t a_ttl = 0;
        CHECK(loc_share_refresh_pair_code(a_code, sizeof(a_code), &a_ttl) == LOC_OK &&
              strcmp(a_code, "654321") == 0,
              "PQC pair/create 成功获取配对码");

        char a_ek_b64[LOC_E2EE_PQ_EK_B64_MAX] = {0};
        CHECK(loc_share_get_pq_ek_b64(a_ek_b64, sizeof(a_ek_b64)) &&
              strlen(a_ek_b64) == 1068,
              "loc_share_get_pq_ek_b64 返回 1068 字符 Base64 公钥");

        JsonDocument create_req;
        deserializeJson(create_req, seq_http.bodies.back());
        const char* req_ek_b64 = create_req["pq_ek"] | "";
        const char* req_pk_b64 = create_req["pubkey"] | "";
        CHECK(strcmp(req_ek_b64, a_ek_b64) == 0 && strlen(req_pk_b64) > 30,
              "pair/create 请求携带完整 800B pq_ek 与 32B pubkey");

        /* 模拟设备 B 拿到 A 的 pubkey + pq_ek 后执行封装与密钥派生 */
        uint8_t a_pk_raw[32], a_ek_raw[LOC_E2EE_PQ_EK_BYTES];
        size_t a_pk_len = 0, a_ek_len = 0;
        loc_e2ee_b64_decode(req_pk_b64, strlen(req_pk_b64), a_pk_raw, sizeof(a_pk_raw), &a_pk_len);
        loc_e2ee_b64_decode(req_ek_b64, strlen(req_ek_b64), a_ek_raw, sizeof(a_ek_raw), &a_ek_len);

        uint8_t b_sk[32], b_pk[32], b_ss_x[32], b_ct[LOC_E2EE_PQ_CT_BYTES], b_ss_pq[32], b_kab[32];
        loc_e2ee_gen_keypair(b_sk, b_pk);
        loc_e2ee_x25519(b_sk, a_pk_raw, b_ss_x);
        CHECK(loc_e2ee_pq_encaps(a_ek_raw, b_ct, b_ss_pq), "B 对 A 的 pq_ek 封装成功");
        loc_e2ee_derive_pq_hybrid_key(b_ss_x, b_ss_pq, b_kab);
        char b_sas[8] = {0};
        loc_e2ee_compute_pq_sas(b_ss_x, b_ss_pq, b_sas);

        char b_pk_b64[LOC_E2EE_PK_B64_MAX] = {0};
        char b_ct_b64[LOC_E2EE_PQ_CT_B64_MAX] = {0};
        loc_e2ee_b64_encode(b_pk, 32, b_pk_b64, sizeof(b_pk_b64));
        loc_e2ee_b64_encode(b_ct, LOC_E2EE_PQ_CT_BYTES, b_ct_b64, sizeof(b_ct_b64));

        /* A 通过 sync 收到 B 的 pq_handshakes 密文，完成解封装 */
        JsonDocument sync_pq_resp;
        sync_pq_resp["ok"] = true;
        sync_pq_resp["server_ts"] = 10000;
        JsonArray peers_arr = sync_pq_resp["peers"].to<JsonArray>();
        JsonObject p_obj = peers_arr.add<JsonObject>();
        p_obj["device_id"] = "CP-B1B2B3B4B5B6";
        p_obj["pet_name"] = "小橘";
        p_obj["pubkey"] = b_pk_b64;
        p_obj["online"] = true;
        p_obj["last_seen_sec"] = 1;
        p_obj["poked_me"] = false;
        p_obj["poke_ts"] = 0;
        sync_pq_resp["inbox"].to<JsonArray>();
        JsonArray hs_arr = sync_pq_resp["pq_handshakes"].to<JsonArray>();
        JsonObject hs_obj = hs_arr.add<JsonObject>();
        hs_obj["peer_id"] = "CP-B1B2B3B4B5B6";
        hs_obj["pet_name"] = "小橘";
        hs_obj["pubkey"] = b_pk_b64;
        hs_obj["pq_ct"] = b_ct_b64;
        std::string sync_pq_str;
        serializeJson(sync_pq_resp, sync_pq_str);

        seq_http.resps.push_back(sync_pq_str);
        CHECK(loc_share_sync() == LOC_OK, "A 同步并处理 pq_handshakes 成功");

        LocPeer peers_after_pq[LOC_MAX_PEERS];
        size_t cnt_pq = loc_share_get_peers(peers_after_pq, LOC_MAX_PEERS);
        uint8_t a_kab_check[32] = {0};
        char a_sas_check[8] = {0};
        loc_share_get_peer_sas("CP-B1B2B3B4B5B6", a_sas_check, sizeof(a_sas_check));
        CHECK(cnt_pq == 1 && peers_after_pq[0].has_pqc &&
              loc_share_host_get_peer_key("CP-B1B2B3B4B5B6", a_kab_check) &&
              memcmp(a_kab_check, b_kab, 32) == 0 &&
              strcmp(a_sas_check, b_sas) == 0,
              "A 与 B 派生出完全一致的 PQC 混合 K_ab 与 4 位 SAS，且 has_pqc=true");

        /* 稳态 0-PQ 检查：后续 sync 请求 JSON 不含 pq_ek/pq_ct/pq_handshakes */
        char steady_sync[4096] = {0};
        CHECK(loc_share_build_sync_json(steady_sync, sizeof(steady_sync)) &&
              strstr(steady_sync, "pq_ek") == nullptr &&
              strstr(steady_sync, "pq_ct") == nullptr &&
              strstr(steady_sync, "pq_handshakes") == nullptr,
              "握手完成后稳态 sync 报文 0 PQ 开销");

        /* 双向 AES-256-GCM 加解密验证 (B->A sync + A->B send_msg) */
        cb_tr = CallbackTracker{};
        std::string b_to_a_resp = build_peer_sync_resp_with_env(
            "CP-B1B2B3B4B5B6", "小橘", b_pk_b64, true, false, 0,
            "CP-A1B2C3D4E5F6", b_kab, 31.230416, 121.473701, false, "happy", "PQC你好", 1);
        seq_http.resps.push_back(b_to_a_resp);
        CHECK(loc_share_sync() == LOC_OK &&
              cb_tr.msg_count == 1 &&
              strcmp(cb_tr.last_msg_text, "PQC你好") == 0 &&
              strcmp(cb_tr.last_msg_sas, b_sas) == 0,
              "使用 PQC 混合 K_ab 完成 B->A 加密位置与短消息解密");

        seq_http.resps.push_back("{\"ok\":true}");
        CHECK(loc_share_send_msg("CP-B1B2B3B4B5B6", "收到PQC") == LOC_OK,
              "A 通过 PQC 混合 K_ab 发送密文短消息成功");
        {
            JsonDocument msg_req;
            deserializeJson(msg_req, seq_http.bodies.back());
            JsonObjectConst env_ab = msg_req["envelope"].as<JsonObjectConst>();
            uint8_t n[12], tag[16], ct[256], pt[256];
            size_t nl = 0, tl = 0, cl = 0, aad_len = 0;
            char aad[64];
            loc_e2ee_b64_decode(env_ab["nonce"] | "", strlen(env_ab["nonce"] | ""), n, sizeof(n), &nl);
            loc_e2ee_b64_decode(env_ab["tag"] | "", strlen(env_ab["tag"] | ""), tag, sizeof(tag), &tl);
            loc_e2ee_b64_decode(env_ab["ct"] | "", strlen(env_ab["ct"] | ""), ct, sizeof(ct), &cl);
            loc_e2ee_format_aad("CP-A1B2C3D4E5F6", "CP-B1B2B3B4B5B6", aad, sizeof(aad), &aad_len);
            CHECK(loc_e2ee_aead_decrypt(b_kab, n, aad, aad_len, ct, cl, tag, pt),
                  "B 使用 PQC 混合 K_ab 解密 A 发来的消息成功");
            pt[cl] = '\0';
            JsonDocument ptd;
            deserializeJson(ptd, (const char*)pt, cl);
            CHECK(strcmp(ptd["msg"] | "", "收到PQC") == 0, "A->B PQC 短消息明文还原一致");
        }

        /* 重启持久化验证：deinit + init 后 pq_seed/ek、has_pqc、K_ab、SAS 全部保留 */
        loc_share_deinit();
        loc_share_init(&cfg_reinit);
        loc_share_host_set_http_hook(seq_hook, &seq_http);
        char a_ek_b64_reinit[LOC_E2EE_PQ_EK_B64_MAX] = {0};
        uint8_t a_kab_reinit[32] = {0};
        char a_sas_reinit[8] = {0};
        LocPeer peers_reinit[LOC_MAX_PEERS];
        size_t cnt_reinit = loc_share_get_peers(peers_reinit, LOC_MAX_PEERS);
        loc_share_get_pq_ek_b64(a_ek_b64_reinit, sizeof(a_ek_b64_reinit));
        loc_share_get_peer_sas("CP-B1B2B3B4B5B6", a_sas_reinit, sizeof(a_sas_reinit));
        CHECK(strcmp(a_ek_b64_reinit, a_ek_b64) == 0 &&
              cnt_reinit == 1 && peers_reinit[0].has_pqc &&
              loc_share_host_get_peer_key("CP-B1B2B3B4B5B6", a_kab_reinit) &&
              memcmp(a_kab_reinit, b_kab, 32) == 0 &&
              strcmp(a_sas_reinit, b_sas) == 0,
              "重启后 NVS pq_seed 与 peers_v3(has_pqc=1, K_ab, SAS) 完整恢复");

        /* F3: 角色 B (add_friend_by_code -> pair/info -> encaps -> pair/bind) */
        uint8_t c_seed[LOC_E2EE_PQ_SEED_BYTES], c_ek[LOC_E2EE_PQ_EK_BYTES], c_dk[LOC_E2EE_PQ_DK_BYTES];
        uint8_t c_sk[32], c_pk[32];
        loc_e2ee_pq_gen_seed(c_seed);
        loc_e2ee_pq_keygen_from_seed(c_seed, c_ek, c_dk);
        loc_e2ee_gen_keypair(c_sk, c_pk);
        char c_pk_b64[LOC_E2EE_PK_B64_MAX] = {0}, c_ek_b64[LOC_E2EE_PQ_EK_B64_MAX] = {0};
        loc_e2ee_b64_encode(c_pk, 32, c_pk_b64, sizeof(c_pk_b64));
        loc_e2ee_b64_encode(c_ek, LOC_E2EE_PQ_EK_BYTES, c_ek_b64, sizeof(c_ek_b64));

        JsonDocument c_peer_doc;
        c_peer_doc["ok"] = true;
        JsonObject cp = c_peer_doc["peer"].to<JsonObject>();
        cp["device_id"] = "CP-C0C1C2C3C4C5";
        cp["pet_name"] = "汤圆";
        cp["pubkey"] = c_pk_b64;
        cp["pq_ek"] = c_ek_b64;
        std::string c_peer_str;
        serializeJson(c_peer_doc, c_peer_str);

        seq_http.urls.clear();
        seq_http.bodies.clear();
        seq_http.resps.push_back(c_peer_str); // pair/info
        seq_http.resps.push_back(c_peer_str); // pair/bind

        LocPeer out_c{};
        CHECK(loc_share_add_friend_by_code("889900", &out_c) == LOC_OK &&
              seq_http.urls.size() == 2 &&
              seq_http.urls[0].find("/v1/loc/pair/info") != std::string::npos &&
              seq_http.urls[1].find("/v1/loc/pair/bind") != std::string::npos &&
              out_c.has_pqc,
              "add_friend_by_code 先调 pair/info 再封装提交 pair/bind 且 has_pqc=true");

        JsonDocument bind_req;
        deserializeJson(bind_req, seq_http.bodies[1]);
        const char* sent_ct_b64 = bind_req["pq_ct"] | "";
        uint8_t sent_ct[LOC_E2EE_PQ_CT_BYTES];
        size_t sent_ct_len = 0;
        CHECK(strlen(sent_ct_b64) == 1024 &&
              loc_e2ee_b64_decode(sent_ct_b64, strlen(sent_ct_b64), sent_ct, sizeof(sent_ct), &sent_ct_len) &&
              sent_ct_len == LOC_E2EE_PQ_CT_BYTES,
              "pair/bind 请求携带 768B (1024 chars b64) pq_ct");

        uint8_t c_ss_pq[32], c_ss_x[32], c_kab[32], a_kab_c[32];
        char c_sas[8] = {0};
        loc_e2ee_pq_decaps(sent_ct, c_dk, c_ss_pq);
        loc_e2ee_x25519(c_sk, a_pk_raw, c_ss_x);
        loc_e2ee_derive_pq_hybrid_key(c_ss_x, c_ss_pq, c_kab);
        loc_e2ee_compute_pq_sas(c_ss_x, c_ss_pq, c_sas);
        CHECK(loc_share_host_get_peer_key("CP-C0C1C2C3C4C5", a_kab_c) &&
              memcmp(a_kab_c, c_kab, 32) == 0 &&
              strcmp(out_c.sas_code, c_sas) == 0,
              "被加好友方 C 解封装后派生出与 A 完全一致的 K_ab 与 SAS");
    }

    /* G. 超长/损坏 UTF-8 pet_name 安全截断与清洗（防服务端 400 invalid_json） */
    {
        loc_share_host_reset_all();
        loc_share_config_t ucfg = {};
        ucfg.server_url = "http://127.0.0.1:8765";
        /* 12 个汉字 = 36 字节 > LOC_PET_NAME_MAX(32)，旧 snprintf 会把第 11 个字截成半个 UTF-8 */
        ucfg.pet_name = "你现在有点走神，脑子里在想";
        CHECK(loc_share_init(&ucfg) == LOC_OK, "超长 UTF-8 pet_name 初始化成功");
        const char* sanitized = loc_share_get_pet_name();
        CHECK(strcmp(sanitized, "你现在有点走神，脑子") == 0,
              "超长中文 pet_name 按 UTF-8 字符边界截断为 30B 完整汉字");

        /* 已损坏的尾字节也必须被清洗 */
        std::string broken = "你现在有点走神，脑子";
        broken.push_back((char)0xE9);
        CHECK(loc_share_set_pet_name(broken.c_str()) == LOC_OK &&
              strcmp(loc_share_get_pet_name(), "你现在有点走神，脑子") == 0,
              "含半截 UTF-8 尾字节的 pet_name 自动清洗修复");

        char sync_json[1024] = {0};
        CHECK(loc_share_build_sync_json(sync_json, sizeof(sync_json)) &&
              strstr(sync_json, "\"pet_name\":\"你现在有点走神，脑子\"") != nullptr,
              "build_sync_json 输出完整合法 UTF-8");
    }

    printf("========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("========================================\n");
    return (s_fail == 0) ? 0 : 1;
}
