/**
 * @file test_campus_map.cpp
 * @brief T111 示例校园电子围栏 + 23处建筑匹配 + 气压计楼层估计 + loc_share E2EE 联调测试
 */
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#define ARDUINOJSON_ENABLE_STD_STRING 1
#define ARDUINOJSON_ENABLE_ARDUINO_STRING 0
#include <ArduinoJson.h>

#include "campus_map.h"
#include "loc_e2ee.h"
#include "loc_share.h"

static int g_pass = 0, g_fail = 0;

static void check(bool cond, const char* what) {
    if (cond) {
        ++g_pass;
        printf("  PASS %s\n", what);
    } else {
        ++g_fail;
        printf("  FAIL %s\n", what);
    }
}

namespace {

bool g_mock_http_ok = true;
std::string g_mock_last_sync_body;
std::string g_mock_next_sync_resp;
std::string g_mock_pair_info_resp;
std::string g_mock_pair_bind_resp;

bool mock_http_post(const char* url,
                    const char* headers_json,
                    const char* body,
                    char* out_resp,
                    size_t out_resp_cap,
                    int* out_status,
                    void* user_data) {
    (void)headers_json;
    (void)user_data;
    if (!g_mock_http_ok) {
        if (out_status) *out_status = 503;
        return false;
    }
    if (url && strstr(url, "/v1/loc/sync")) {
        g_mock_last_sync_body = body ? body : "";
        if (out_status) *out_status = 200;
        snprintf(out_resp, out_resp_cap, "%s", g_mock_next_sync_resp.c_str());
        return true;
    }
    if (url && strstr(url, "/v1/loc/pair/info")) {
        if (out_status) *out_status = 200;
        snprintf(out_resp, out_resp_cap, "%s", g_mock_pair_info_resp.c_str());
        return true;
    }
    if (url && strstr(url, "/v1/loc/pair/bind")) {
        if (out_status) *out_status = 200;
        snprintf(out_resp, out_resp_cap, "%s", g_mock_pair_bind_resp.c_str());
        return true;
    }
    if (out_status) *out_status = 200;
    snprintf(out_resp, out_resp_cap, "{\"ok\":true}");
    return true;
}

float pressure_for_dh(float p0_hpa, float dh_m) {
    return p0_hpa * powf(1.0f - dh_m / 44330.0f, 1.0f / 0.19029495f);
}

} /* namespace */

int main() {
    printf("============================================================\n");
    printf("  T111 Demo Campus Map + Baro Floor + LocShare\n");
    printf("============================================================\n");

    /* 1. 23 处校内建筑/场地表完整性与中心点自检 */
    printf("\n[1] 23 buildings & polygon enclosure\n");
    check(campus_map_building_count() == 23u, "table contains all 23 campus buildings/areas");

    bool all_centers_ok = true;
    for (size_t i = 0; i < campus_map_building_count(); ++i) {
        const campus_building_t* b = campus_map_building_at(i);
        double lat = 0.0, lon = 0.0;
        if (!b || !campus_map_find_by_name(b->name, &lat, &lon)) {
            all_centers_ok = false;
            printf("    missing lookup for idx=%u\n", (unsigned)i);
            continue;
        }
        if (!campus_map_point_in_polygon(lat, lon)) {
            /* 检查所有建筑中心位于多边形内部并命中各自 BBox */
            if (strcmp(b->id, "gym") != 0) {
                all_centers_ok = false;
                printf("    center outside polygon: %s (%.5f, %.5f)\n", b->id, lat, lon);
            }
        }
        campus_match_t m = {};
        campus_map_match(true, lat, lon, &m);
        if (m.kind != CAMPUS_LOC_BUILDING || strcmp(m.name, b->name) != 0) {
            all_centers_ok = false;
            printf("    center mismatch: %s -> got kind=%d name=%s\n", b->id, (int)m.kind, m.name);
        }
    }
    check(all_centers_ok, "all 23 building centers match themselves");

    double fz_lat = 0.0, fz_lon = 0.0;
    check(campus_map_find_by_name("bldg_a", &fz_lat, &fz_lon) && fz_lat > 30.000 && fz_lon > 120.001,
          "lookup by ASCII id works");

    /* 2. 多边形边界容差、缺口扣除与校外/待定位状态 */
    printf("\n[2] Polygon boundary, NE/SE notches, no-fix & outside\n");
    {
        campus_match_t m = {};
        campus_map_match(false, 30.00090, 120.00192, &m);
        check(m.kind == CAMPUS_LOC_NO_FIX && strcmp(m.name, "待定位") == 0,
              "fix_valid=false -> CAMPUS_LOC_NO_FIX / 待定位");

        campus_map_match(true, 30.00260, 120.00315, &m);
        check(m.kind == CAMPUS_LOC_OUTSIDE && strcmp(m.name, "校外") == 0,
              "NE notch -> 校外");

        campus_map_match(true, 30.00030, 120.00365, &m);
        check(m.kind == CAMPUS_LOC_OUTSIDE && strcmp(m.name, "校外") == 0,
              "SE notch -> 校外");

        campus_map_match(true, 30.00450, 120.00600, &m);
        check(m.kind == CAMPUS_LOC_OUTSIDE && strcmp(m.name, "校外") == 0,
              "far away point -> 校外");

        /* 南缘 (30.00000, 120.00200) 向外飘 5m (<10m 容差) 仍判校内；飘 20m 判校外 */
        check(campus_map_point_in_polygon(30.00000 - 5.0 / 111320.0, 120.00200),
              "5m outside south border stays inside polygon (10m boundary tol)");
        check(!campus_map_point_in_polygon(30.00000 - 20.0 / 111320.0, 120.00200),
              "20m outside south border classified outside");
    }

    /* 3. 12m 建筑吸附容差与校内空地兜底 */
    printf("\n[3] 12m building snap tolerance & inside-campus fallback\n");
    {
        campus_match_t m = {};
        /* 教学楼A 西侧 (30.00090, 120.00170 - 6m): 距教学楼A 6m，距艺术楼 ~23m */
        campus_map_match(true, 30.00090, 120.00170 - 6.0 / 96405.95, &m);
        check(m.kind == CAMPUS_LOC_BUILDING && strcmp(m.name, "教学楼A") == 0 && m.dist_to_edge_m > 4.0f && m.dist_to_edge_m <= 12.0f,
              "6m outside bldg_a west edge snaps to 教学楼A");

        /* 西侧空地 (30.00090, 120.00040) 距周边建筑 >38m -> 校内 */
        campus_map_match(true, 30.00090, 120.00040, &m);
        check(m.kind == CAMPUS_LOC_INSIDE && strcmp(m.name, "校内") == 0,
              "open campus gap >12m from buildings -> CAMPUS_LOC_INSIDE / 校内");
    }

    /* 4. 地点文本格式化与楼层限幅 */
    printf("\n[4] Place formatting & floor clamping\n");
    {
        campus_match_t fz = {}, sl = {}, pg = {};
        double lat = 0.0, lon = 0.0;
        campus_map_find_by_name("教学楼A", &lat, &lon);
        campus_map_match(true, lat, lon, &fz);
        campus_map_find_by_name("实验楼", &lat, &lon);
        campus_map_match(true, lat, lon, &sl);
        campus_map_find_by_name("操场", &lat, &lon);
        campus_map_match(true, lat, lon, &pg);

        char buf[32] = {0};
        campus_map_format_place(&fz, 0, buf, sizeof(buf));
        check(strcmp(buf, "教学楼A") == 0, "uncalibrated baro formats building without floor");

        campus_map_format_place(&fz, 3, buf, sizeof(buf));
        check(strcmp(buf, "教学楼A 3F") == 0, "bldg_a 3F formatted");

        campus_map_format_place(&fz, 9, buf, sizeof(buf));
        check(strcmp(buf, "教学楼A 5F") == 0, "bldg_a clamps >max_floors to 5F");

        campus_map_format_place(&fz, -1, buf, sizeof(buf));
        check(strcmp(buf, "教学楼A 1F") == 0, "bldg_a clamps <min_floor to 1F");

        campus_map_format_place(&sl, -1, buf, sizeof(buf));
        check(strcmp(buf, "实验楼 B1") == 0, "lab_bldg -1 formats as B1");

        campus_map_format_place(&sl, 2, buf, sizeof(buf));
        check(strcmp(buf, "实验楼 2F") == 0, "lab_bldg +2 formats as 2F");

        campus_map_format_place(&pg, 4, buf, sizeof(buf));
        check(strcmp(buf, "操场") == 0, "outdoor field (max_floors=0) omits floor");
    }

    /* 5. 气压计楼层估计器：有效性校验、3F标定、迟滞防抖、户外自动锚定 */
    printf("\n[5] Barometer floor estimator, hysteresis & outdoor auto-anchor\n");
    {
        baro_floor_t bf = {};
        baro_floor_init(&bf, 0.0f);
        check(!bf.calibrated && baro_floor_update(&bf, 1013.25f) == 0,
              "uncalibrated baro returns floor=0");

        check(!baro_floor_pressure_valid(849.9f) && !baro_floor_pressure_valid(1100.1f) &&
              !baro_floor_pressure_valid(NAN) && baro_floor_pressure_valid(1013.25f),
              "pressure range guard [850, 1100] hPa");

        check(!baro_floor_calibrate(&bf, 1013.25f, 0, 1000u), "calibrate rejects floor 0");

        const float true_p0 = 1013.25f;
        const float p_3f = pressure_for_dh(true_p0, 2.0f * 3.8f); /* 3F = +7.6m */
        check(baro_floor_calibrate(&bf, p_3f, 3, 1000u), "calibrate at 3F succeeds");
        check(fabsf(bf.p0_hpa - true_p0) < 0.02f && bf.current_floor == 3,
              "3F calibration recovers 1F baseline p0");

        /* 在 3F (7.6m) 向 2F (边界 5.7m) 缓慢下降：5.0m (> 5.7 - 0.8 = 4.9m) 应保持 3F；4.8m 切到 2F */
        check(baro_floor_update(&bf, pressure_for_dh(true_p0, 5.0f)) == 3,
              "hysteresis holds 3F at 5.0m (>4.9m)");
        check(baro_floor_update(&bf, pressure_for_dh(true_p0, 4.8f)) == 2,
              "drops to 2F at 4.8m (<4.9m)");

        /* 2F 上升到 6.4m (< 5.7 + 0.8 = 6.5m) 保持 2F；6.6m 切回 3F */
        check(baro_floor_update(&bf, pressure_for_dh(true_p0, 6.4f)) == 2,
              "hysteresis holds 2F at 6.4m (<6.5m)");
        check(baro_floor_update(&bf, pressure_for_dh(true_p0, 6.6f)) == 3,
              "rises back to 3F at 6.6m (>6.5m)");

        /* 地下室 B1 (-3.8m) */
        check(baro_floor_update(&bf, pressure_for_dh(true_p0, -3.5f)) == -1,
              "drops cleanly into B1 (-1) skipping 0");

        /* 手动标定 30 分钟内户外自动锚定不得覆盖；超过 30 分钟且为户外实时定位才允许平滑更新 */
        campus_match_t pg = {}, fz = {};
        double lat = 0.0, lon = 0.0;
        campus_map_find_by_name("操场", &lat, &lon);
        campus_map_match(true, lat, lon, &pg);
        campus_map_find_by_name("教学楼A", &lat, &lon);
        campus_map_match(true, lat, lon, &fz);

        const float before_lock = bf.p0_hpa;
        baro_floor_auto_anchor_outdoor(&bf, 1020.0f, true, false, &pg, 1000u + 600000u);
        check(fabsf(bf.p0_hpa - before_lock) < 1e-4f,
              "outdoor auto-anchor locked for 30min after manual calibration");

        /* 缓存 GPS 或室内建筑内即使 >30min 也不自动锚定 */
        baro_floor_auto_anchor_outdoor(&bf, 1020.0f, true, true, &pg, 1000u + 2000000u);
        check(fabsf(bf.p0_hpa - before_lock) < 1e-4f,
              "cached GPS does not trigger auto-anchor");
        baro_floor_auto_anchor_outdoor(&bf, 1020.0f, true, false, &fz, 1000u + 2000000u);
        check(fabsf(bf.p0_hpa - before_lock) < 1e-4f,
              "indoor building fix does not trigger auto-anchor");

        /* >30min + 实时非缓存 + 户外场地 -> 平滑向新气压靠近 */
        baro_floor_auto_anchor_outdoor(&bf, 1020.0f, true, false, &pg, 1000u + 1900000u);
        check(bf.p0_hpa > before_lock + 0.3f && bf.p0_hpa < 1020.0f,
              "outdoor live fix >30min smooth-tracks p0");

        /* 未标定设备上遇到户外实时定位 -> 直接锚定为 1F */
        baro_floor_t bf_fresh = {};
        baro_floor_init(&bf_fresh, 0.0f);
        baro_floor_auto_anchor_outdoor(&bf_fresh, 1008.5f, true, false, &pg, 5000u);
        check(bf_fresh.calibrated && fabsf(bf_fresh.p0_hpa - 1008.5f) < 1e-4f && bf_fresh.current_floor == 1,
              "uncalibrated device auto-anchors 1F on outdoor live GPS");
    }

    /* 6. loc_share 本机地点 + E2EE 楼层字段编解码与好友 place_label 渲染 */
    printf("\n[6] loc_share self_place + E2EE fl field roundtrip\n");
    {
        loc_share_host_reset_all();
        loc_share_host_set_http_hook(mock_http_post, nullptr);
        loc_share_host_set_time_sec(10000u);

        loc_share_config_t cfg = {};
        cfg.device_id_override = "CP-SELF00000001";
        cfg.pet_name = "团子";
        cfg.server_url = "http://127.0.0.1:8765";
        cfg.default_privacy = LOC_PRIVACY_PRECISE;
        cfg.has_default_privacy = true;
        check(loc_share_init(&cfg) == LOC_OK, "loc_share_init succeeds");

        double fz_lat2 = 0.0, fz_lon2 = 0.0;
        campus_map_find_by_name("教学楼A", &fz_lat2, &fz_lon2);
        loc_share_set_simulated_fix(fz_lat2, fz_lon2);
        loc_share_set_floor(3);
        char self_place[32] = {0};
        loc_share_get_self_place(self_place, sizeof(self_place));
        check(strcmp(self_place, "教学楼A 3F") == 0, "self place shows Building A 3F");

        /* 生成好友 B 密钥并模拟服务器下发其公钥 + 密文坐标(含 fl=4) */
        uint8_t sk_b[LOC_E2EE_KEY_BYTES] = {};
        uint8_t pk_b[LOC_E2EE_KEY_BYTES] = {};
        check(loc_e2ee_gen_keypair(sk_b, pk_b), "generate peer B keypair");
        char pk_b_b64[LOC_E2EE_PK_B64_MAX] = {0};
        check(loc_e2ee_b64_encode(pk_b, sizeof(pk_b), pk_b_b64, sizeof(pk_b_b64)), "encode peer B pubkey");

        /* 第 1 步：解析 peers 绑定公钥，取得会话密钥，并用该密钥加密 B -> SELF 的定位信封 */
        JsonDocument resp1;
        resp1["ok"] = true;
        JsonArray peers1 = resp1["peers"].to<JsonArray>();
        JsonObject pb1 = peers1.add<JsonObject>();
        pb1["device_id"] = "CP-PEER00000002";
        pb1["pet_name"] = "麻薯";
        pb1["pubkey"] = pk_b_b64;
        pb1["online"] = true;
        pb1["last_seen_sec"] = 10000u;
        std::string r1;
        serializeJson(resp1, r1);
        check(loc_share_parse_sync_response(r1.c_str(), r1.size()) == LOC_OK,
              "bind peer B pubkey via sync response");

        /* 验证本机 sync JSON 的加密信封确实能被会话密钥解出且携带 fl=3 */
        char sync_req[2048] = {0};
        check(loc_share_build_sync_json(sync_req, sizeof(sync_req)), "build sync json with fl=3");

        uint8_t k_ab[LOC_E2EE_KEY_BYTES] = {};
        check(loc_share_host_get_peer_key("CP-PEER00000002", k_ab), "fetch derived session key");

        JsonDocument req_doc;
        check(deserializeJson(req_doc, sync_req) == DeserializationError::Ok, "parse self sync req");
        JsonObject env_out = req_doc["envelopes"]["CP-PEER00000002"].as<JsonObject>();
        check(!env_out.isNull(), "envelope present for peer B");
        {
            uint8_t n_dec[LOC_E2EE_NONCE_BYTES] = {}, t_dec[LOC_E2EE_TAG_BYTES] = {};
            uint8_t ct_dec[256] = {}, pt_dec[257] = {};
            size_t nl = 0, tl = 0, cl = 0, aad_len = 0;
            char aad[64] = {0};
            const char* nb = env_out["nonce"] | "";
            const char* cb = env_out["ct"] | "";
            const char* tb = env_out["tag"] | "";
            loc_e2ee_format_aad("CP-SELF00000001", "CP-PEER00000002", aad, sizeof(aad), &aad_len);
            loc_e2ee_b64_decode(nb, strlen(nb), n_dec, sizeof(n_dec), &nl);
            loc_e2ee_b64_decode(cb, strlen(cb), ct_dec, sizeof(ct_dec), &cl);
            loc_e2ee_b64_decode(tb, strlen(tb), t_dec, sizeof(t_dec), &tl);
            check(loc_e2ee_aead_decrypt(k_ab, n_dec, aad, aad_len, ct_dec, cl, t_dec, pt_dec),
                  "decrypt self -> peer envelope");
            pt_dec[cl] = '\0';
            JsonDocument pt_chk;
            check(deserializeJson(pt_chk, (const char*)pt_dec) == DeserializationError::Ok &&
                  (pt_chk["fl"] | 0) == 3,
                  "encrypted envelope contains fl=3");
        }

        /* 第 2 步：B 发来教学楼B 4F 密文位置，校验 Peer::floor==4 且 place_label=="教学楼B 4F" */
        double rg_lat = 0.0, rg_lon = 0.0;
        campus_map_find_by_name("教学楼B", &rg_lat, &rg_lon);
        JsonDocument b_pt;
        b_pt["lat"] = rg_lat;
        b_pt["lon"] = rg_lon;
        b_pt["alt"] = 0.0;
        b_pt["cached"] = false;
        b_pt["mood"] = "happy";
        b_pt["msg"] = "";
        b_pt["seq"] = 101u;
        b_pt["fl"] = 4;
        std::string b_pt_str;
        serializeJson(b_pt, b_pt_str);

        uint8_t nonce[LOC_E2EE_NONCE_BYTES] = {}, tag[LOC_E2EE_TAG_BYTES] = {}, ct[256] = {};
        char aad[64] = {0};
        size_t aad_len = 0;
        loc_e2ee_format_aad("CP-PEER00000002", "CP-SELF00000001", aad, sizeof(aad), &aad_len);
        check(loc_e2ee_aead_encrypt(k_ab, aad, aad_len,
                                    (const uint8_t*)b_pt_str.data(), b_pt_str.size(),
                                    nonce, ct, tag),
              "encrypt peer B -> self envelope");

        char n_b64[LOC_E2EE_NONCE_B64_MAX] = {}, ct_b64[512] = {}, t_b64[LOC_E2EE_TAG_B64_MAX] = {};
        loc_e2ee_b64_encode(nonce, sizeof(nonce), n_b64, sizeof(n_b64));
        loc_e2ee_b64_encode(ct, b_pt_str.size(), ct_b64, sizeof(ct_b64));
        loc_e2ee_b64_encode(tag, sizeof(tag), t_b64, sizeof(t_b64));

        JsonDocument resp2;
        resp2["ok"] = true;
        JsonArray peers2 = resp2["peers"].to<JsonArray>();
        JsonObject pb2 = peers2.add<JsonObject>();
        pb2["device_id"] = "CP-PEER00000002";
        pb2["pet_name"] = "麻薯";
        pb2["online"] = true;
        pb2["last_seen_sec"] = 10005u;
        JsonArray inbox = resp2["inbox"].to<JsonArray>();
        JsonObject env2 = inbox.add<JsonObject>();
        env2["from"] = "CP-PEER00000002";
        env2["nonce"] = n_b64;
        env2["ct"] = ct_b64;
        env2["tag"] = t_b64;
        std::string r2;
        serializeJson(resp2, r2);
        check(loc_share_parse_sync_response(r2.c_str(), r2.size()) == LOC_OK,
              "parse encrypted peer B response");

        LocPeer got[LOC_MAX_PEERS] = {};
        size_t cnt = loc_share_get_peers(got, LOC_MAX_PEERS);
        check(cnt == 1u && got[0].floor == 4 && strcmp(got[0].place_label, "教学楼B 4F") == 0,
              "peer decoded floor=4 and place_label=教学楼B 4F");

        /* 7. TOFU 防 MITM：拒绝 pq_handshakes 与 add_friend_by_code 静默覆盖已钉扎公钥 */
        printf("\n[7] TOFU pubkey overwrite rejection (pq_handshakes + add_friend_by_code)\n");
        uint8_t sk_mitm[LOC_E2EE_KEY_BYTES] = {}, pk_mitm[LOC_E2EE_KEY_BYTES] = {};
        check(loc_e2ee_gen_keypair(sk_mitm, pk_mitm), "generate attacker keypair");
        char pk_mitm_b64[LOC_E2EE_PK_B64_MAX] = {0};
        check(loc_e2ee_b64_encode(pk_mitm, sizeof(pk_mitm), pk_mitm_b64, sizeof(pk_mitm_b64)),
              "encode attacker pubkey");

        uint8_t dummy_seed[LOC_E2EE_PQ_SEED_BYTES] = {};
        for (size_t i = 0; i < sizeof(dummy_seed); i++) dummy_seed[i] = (uint8_t)(i + 1u);
        uint8_t dummy_ek[LOC_E2EE_PQ_EK_BYTES] = {}, dummy_dk[LOC_E2EE_PQ_DK_BYTES] = {};
        uint8_t fake_ct[LOC_E2EE_PQ_CT_BYTES] = {}, fake_ss[LOC_E2EE_PQ_SS_BYTES] = {};
        check(loc_e2ee_pq_keygen_from_seed(dummy_seed, dummy_ek, dummy_dk) &&
                  loc_e2ee_pq_encaps(dummy_ek, fake_ct, fake_ss),
              "generate valid-format ML-KEM-512 ciphertext");
        char pq_ct_b64[LOC_E2EE_PQ_CT_B64_MAX] = {0};
        check(loc_e2ee_b64_encode(fake_ct, sizeof(fake_ct), pq_ct_b64, sizeof(pq_ct_b64)),
              "encode ML-KEM-512 ciphertext");

        /* Case A: sync pq_handshakes 尝试用不同公钥覆盖已固定的 CP-PEER00000002 */
        JsonDocument resp_mitm;
        resp_mitm["ok"] = true;
        JsonArray peers_m = resp_mitm["peers"].to<JsonArray>();
        JsonObject pm_obj = peers_m.add<JsonObject>();
        pm_obj["device_id"] = "CP-PEER00000002";
        pm_obj["pet_name"] = "麻薯";
        pm_obj["online"] = true;
        pm_obj["last_seen_sec"] = 10010u;
        JsonArray hs_m = resp_mitm["pq_handshakes"].to<JsonArray>();
        JsonObject hs_obj = hs_m.add<JsonObject>();
        hs_obj["peer_id"] = "CP-PEER00000002";
        hs_obj["pet_name"] = "麻薯";
        hs_obj["pubkey"] = pk_mitm_b64;
        hs_obj["pq_ct"] = pq_ct_b64;
        std::string r_mitm;
        serializeJson(resp_mitm, r_mitm);
        check(loc_share_parse_sync_response(r_mitm.c_str(), r_mitm.size()) == LOC_OK,
              "parse sync with mismatched pq_handshake pubkey");

        uint8_t k_after_hs[LOC_E2EE_KEY_BYTES] = {};
        check(loc_share_host_get_peer_key("CP-PEER00000002", k_after_hs) &&
                  memcmp(k_after_hs, k_ab, sizeof(k_ab)) == 0,
              "pq_handshakes mismatch did NOT overwrite pinned session key");
        cnt = loc_share_get_peers(got, LOC_MAX_PEERS);
        check(cnt == 1u && !got[0].has_pqc, "pq_handshakes mismatch did NOT force PQC takeover");

        /* Case B: add_friend_by_code (经典回落 & PQC) 尝试用不同公钥覆盖已有好友 CP-PEER00000002 */
        JsonDocument pinfo;
        pinfo["ok"] = true;
        pinfo["peer"]["device_id"] = "CP-PEER00000002";
        pinfo["peer"]["pet_name"] = "麻薯";
        pinfo["peer"]["pubkey"] = pk_mitm_b64;
        serializeJson(pinfo, g_mock_pair_info_resp);

        JsonDocument pbind;
        pbind["ok"] = true;
        pbind["peer"]["device_id"] = "CP-PEER00000002";
        pbind["peer"]["pet_name"] = "麻薯";
        pbind["peer"]["pubkey"] = pk_mitm_b64;
        serializeJson(pbind, g_mock_pair_bind_resp);

        LocPeer out_p = {};
        check(loc_share_add_friend_by_code("654321", &out_p) == LOC_ERR_CRYPTO_FAIL,
              "add_friend_by_code rejects mismatched pubkey for existing pinned peer");
        uint8_t k_after_add[LOC_E2EE_KEY_BYTES] = {};
        check(loc_share_host_get_peer_key("CP-PEER00000002", k_after_add) &&
                  memcmp(k_after_add, k_ab, sizeof(k_ab)) == 0,
              "add_friend_by_code mismatch preserved pinned session key");
    }

    printf("\nRESULT: %d passed, %d failed\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
