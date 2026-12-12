#ifndef CPET_LOC_SHARE_H
#define CPET_LOC_SHARE_H

/**
 * @file loc_share.h
 * @brief 校园好友多设备位置共享核心引擎（S3 cpet_app 模块）
 *
 * 设计要点：
 *   1. 纯 C 接口（零 ESP-IDF 头依赖），供 `page_radar.c`（C99 LVGL UI）与
 *      `cpet_app_glue.cpp`（C++ 业务装配）直接对接，并支持宿主机单测（`CPET_HOST_TEST`）。
 *   2. 四级隐私模式（持久化到 NVS）：
 *      - `LOC_PRIVACY_OFF`     : 断 ALDO3 (GNSS) 电源轨并停止上报；
 *      - `LOC_PRIVACY_GHOST`   : 隐身，向服务端发 `"mode":"offline"` 清除在线点位；
 *      - `LOC_PRIVACY_FUZZY`   : 在设备端本地叠加 <=150m 周期确定性随机偏移，服务器拿不到精确点位；
 *      - `LOC_PRIVACY_PRECISE` : 共享精确实时/缓存位置。
 *   3. 室内缓存定位：NVS 持久化最近一次有效 GNSS 坐标 `last_known_fix`，无锁星自动回退并标
 *      `is_cached=true` 与 `cache_age_sec`；请求 JSON 预留 `wifi_fp: []`（BSSID + RSSI）。
 *   4. 校园好友与防骚扰：随机 `device_token` 防冒充、10 分钟有效 6 位配对码、最多 8 位活跃好友
 *      `LocPeer[8]`、30s 冷却防刷屏 `send_poke`、`< 50m` 靠近边缘触发回调。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LOC_MAX_PEERS             8
#define LOC_MAX_WIFI_FP           8
#define LOC_DEVICE_ID_MAX         24
#define LOC_PET_NAME_MAX          32
#define LOC_TOKEN_MAX             48
#define LOC_PAIR_CODE_LEN         7   /* 6 位数字 + '\0' */
#define LOC_DIR_TEXT_MAX          16
#define LOC_MOOD_MAX              24
#define LOC_MSG_MAX               128
#define LOC_SAS_MAX               8
#define LOC_FINGERPRINT_MAX       16
#define LOC_URL_MAX               192

#define LOC_FUZZY_RADIUS_M        150.0
#define LOC_NEARBY_THRESHOLD_M    50.0f
#define LOC_PAIR_CODE_TTL_SEC     600u
#define LOC_POKE_COOLDOWN_SEC     30u
#define LOC_DEFAULT_HTTP_TIMEOUT_MS 4000
#define LOC_DEFAULT_SERVER_URL    "https://relay.example.com"

/** 四级隐私模式 */
typedef enum {
    LOC_PRIVACY_OFF     = 0, /**< 关闭定位：断 ALDO3 轨并停止同步上报 */
    LOC_PRIVACY_GHOST   = 1, /**< 隐身模式：发 offline 清除服务端在线点位，仍可看好友 */
    LOC_PRIVACY_FUZZY   = 2, /**< 模糊共享：本地叠加 <=150m 偏移，服务器拿不到精确点位 */
    LOC_PRIVACY_PRECISE = 3, /**< 精确共享：上报实时 GNSS 或室内缓存坐标 */
} loc_privacy_mode_t;

/** 统一返回状态码 */
typedef enum {
    LOC_OK = 0,
    LOC_ERR_INVALID_ARG,
    LOC_ERR_NOT_INIT,
    LOC_ERR_PRIVACY_OFF,
    LOC_ERR_NO_SERVER_URL,
    LOC_ERR_HTTP_FAIL,
    LOC_ERR_AUTH_FAIL,       /**< 401 device_token 校验失败 */
    LOC_ERR_BAD_RESPONSE,
    LOC_ERR_INVALID_CODE,    /**< 配对码格式或有效性错误 */
    LOC_ERR_NOT_FOUND,
    LOC_ERR_PEERS_FULL,      /**< 已达 8 位好友上限 */
    LOC_ERR_COOLDOWN,        /**< 拍一拍 30s 冷却中 */
    LOC_ERR_NO_KEY,          /**< 尚未完成 E2EE 公钥交换 */
    LOC_ERR_CRYPTO_FAIL,     /**< E2EE 加解密或 GCM Tag 校验失败 */
    LOC_ERR_REPLAY,          /**< 序号 seq 重放或过期被拒绝 */
} loc_status_t;

/** 预留校园 WiFi 指纹条目（BSSID + RSSI） */
typedef struct {
    char   bssid[18];        /**< "AA:BB:CC:DD:EE:FF" */
    int8_t rssi;             /**< dBm，例如 -62 */
} loc_wifi_fp_t;

/** 本机定位快照（实时 / 模拟 / 室内 NVS 缓存） */
typedef struct {
    bool     valid;
    double   lat;
    double   lon;
    uint32_t timestamp_sec;  /**< 最近一次有效定位时间（秒） */
    bool     is_cached;      /**< true = 室内无锁星，回退至 last_known_fix */
    uint32_t cache_age_sec;  /**< 缓存年龄（秒） */
    uint8_t  sats;
    float    hdop;
} loc_fix_t;

/** 最近一次 HSPI_CMD_GNSS_READ 原始 GNSS 诊断快照 */
typedef struct {
    uint32_t poll_ok_cnt;
    uint16_t nmea_lines;
    uint16_t age_sec;
    uint8_t  fix;
    uint8_t  sats;
    uint8_t  gga_lines;
    uint8_t  flags;
} loc_gnss_diag_t;

/** 活跃校园好友条目（最多 LOC_MAX_PEERS = 8 位） */
typedef struct LocPeer {
    bool     active;
    bool     online;
    char     device_id[LOC_DEVICE_ID_MAX];
    char     pet_name[LOC_PET_NAME_MAX];
    double   lat;
    double   lon;
    float    distance_m;                  /**< Haversine 距离（米）；本机无有效坐标时为 -1.0f */
    uint16_t bearing_deg;                 /**< 相对方位角 0~359°（0=正北，90=正东） */
    char     bearing_dir[LOC_DIR_TEXT_MAX]; /**< 中文 8 方位："北"/"东北"/.../"西北" */
    bool     is_cached;
    uint32_t cache_age_sec;
    uint32_t last_seen_sec;
    char     mood[LOC_MOOD_MAX];
    bool     poked_me;                    /**< 本次同步是否收到该好友拍一拍 */
    uint32_t poke_ts;
    bool     has_e2ee;                    /**< 是否已完成密钥交换并派生会话密钥 */
    bool     has_pqc;                     /**< 是否已升级为 X25519 + ML-KEM-512 混合后量子会话密钥 */
    char     sas_code[LOC_SAS_MAX];       /**< 4 位面对面防 MITM 安全确认码（如 "4829"） */
    char     last_msg[LOC_MSG_MAX];       /**< 最近收到该好友的 E2EE 解密短消息 */
    uint32_t last_msg_seq;                /**< 最近收到消息序号 */
    bool     msg_received;                /**< 本次同步是否收到新短消息 */
    int8_t   floor;                       /**< 好友楼层：0=未标定/室外，>0=1F..，-1=B1 */
    char     place_label[32];             /**< 校园建筑/区域+楼层文本，如 "教学楼A 3F" */
} LocPeer;

/** 初始化配置（所有字段均可为空/0 使用默认值） */
typedef struct {
    const char*        server_url;         /**< 例如 "https://loc.example.com" 或 "http://1.2.3.4:8765" */
    const char*        pet_name;           /**< 本机宠物昵称 */
    const char*        device_id_override; /**< 非空时覆盖 MAC 派生 ID（测试/定制用） */
    loc_privacy_mode_t default_privacy;    /**< 首次无 NVS 记录时的默认隐私级别（默认 LOC_PRIVACY_FUZZY） */
    bool               has_default_privacy;
} loc_share_config_t;

/** 靠近 < 50m 边缘触发回调（仅在好友从 >=50m/离线 进入 <50m 在线时触发一次） */
typedef void (*loc_nearby_cb_t)(const LocPeer* peer, void* user_data);

/** 收到好友拍一拍（poke）事件回调 */
typedef void (*loc_poke_cb_t)(const LocPeer* peer, void* user_data);

/** 收到好友端到端加密短消息事件回调 */
typedef void (*loc_msg_cb_t)(const LocPeer* peer, const char* msg, void* user_data);

/* ══════════════ 生命周期与基础配置 ══════════════ */

loc_status_t loc_share_init(const loc_share_config_t* cfg);
void         loc_share_deinit(void);
bool         loc_share_is_initialized(void);

loc_status_t loc_share_set_server_url(const char* url);
bool         loc_share_get_server_url(char* out, size_t cap);

loc_status_t loc_share_set_pet_name(const char* pet_name);
const char*  loc_share_get_pet_name(void);

loc_status_t loc_share_set_mood(const char* mood);
const char*  loc_share_get_mood(void);

const char*  loc_share_get_device_id(void);
const char*  loc_share_get_device_token(void);
bool         loc_share_get_pubkey_b64(char* out_b64, size_t cap);
bool         loc_share_get_pubkey_fingerprint(char* out_hex, size_t cap);
bool         loc_share_get_pq_ek_b64(char* out_b64, size_t cap);

/* ══════════════ 四级隐私模式（NVS 持久化 + ALDO3 控制） ══════════════ */

loc_status_t       loc_share_set_privacy_mode(loc_privacy_mode_t mode);
loc_privacy_mode_t loc_share_get_privacy_mode(void);

/* ══════════════ 定位输入、室内缓存回退、模拟点位与 WiFi 指纹 ══════════════ */

/** 更新真实 GNSS 定位；fix_valid=true 时刷新并持久化 last_known_fix，false 时自动允许缓存回退 */
loc_status_t loc_share_update_gnss_fix(bool fix_valid, double lat, double lon,
                                       uint8_t sats, float hdop);

/** 更新并只读查询最近一次 HSPI_CMD_GNSS_READ 原始 GNSS 诊断快照 */
void         loc_share_update_gnss_diag(uint8_t fix, uint8_t sats, uint16_t nmea_lines,
                                        uint8_t gga_lines, uint8_t flags, uint16_t age_sec);
bool         loc_share_get_gnss_diag(loc_gnss_diag_t* out_diag);

/** 解析 PICO `HSPI_CMD_GNSS_READ` 返回的 NMEA 片段（支持 $GNRMC/$GPRMC/$GNGGA/$GPGGA） */
bool         loc_share_feed_nmea(const char* nmea_text, size_t len);

/** 桌面/室内无卫星联调：注入模拟坐标（优先级高于 GNSS 与缓存） */
loc_status_t loc_share_set_simulated_fix(double lat, double lon);
void         loc_share_clear_simulated_fix(void);
bool         loc_share_is_simulated_fix(void);

/** 获取当前有效定位（模拟 > 实时 GNSS > NVS 缓存 last_known_fix） */
bool         loc_share_get_effective_fix(loc_fix_t* out_fix);

/** 更新本机当前楼层估计并生成本机校园位置文案（如 "教学楼A 3F"） */
void         loc_share_set_floor(int8_t floor);
int8_t       loc_share_get_floor(void);
void         loc_share_get_self_place(char* out, size_t cap);

/** 预留：设置当前扫描到的周边 WiFi 指纹（最多 LOC_MAX_WIFI_FP 条） */
loc_status_t loc_share_set_wifi_fp(const loc_wifi_fp_t* fps, size_t count);

/* ══════════════ 同步、配对、好友管理与拍一拍 ══════════════ */

/** 执行 1 次 `POST /v1/loc/sync`：按隐私模式上报自身状态，更新 LocPeer[8] 并评估 <50m 与 poke */
loc_status_t loc_share_sync(void);

/** 向服务端申请刷新 6 位好友配对码（10 分钟有效） */
loc_status_t loc_share_refresh_pair_code(char* out_code, size_t cap, uint32_t* out_ttl_sec);

/** 读取当前缓存的 6 位配对码及剩余有效秒数（若过期则 out_code 置空并返回 false） */
bool         loc_share_get_pair_code(char* out_code, size_t cap, uint32_t* out_rem_sec);

/** 输入对方 6 位配对码建立双向好友关系 */
loc_status_t loc_share_add_friend_by_code(const char* code6, LocPeer* out_peer);

/** 移除/屏蔽指定好友并清理本地槽位 */
loc_status_t loc_share_remove_friend(const char* peer_id);

/** 向指定好友发送“拍一拍”（受 30s 冷却防刷屏保护） */
loc_status_t loc_share_send_poke(const char* peer_id, uint32_t* out_retry_after_sec);

/** 向指定好友发送端到端加密短消息（AES-256-GCM + seq 单调递增） */
loc_status_t loc_share_send_msg(const char* peer_id, const char* text);

/** 查询指定好友的 4 位面对面防 MITM 安全确认码（SAS） */
loc_status_t loc_share_get_peer_sas(const char* peer_id, char* out_sas, size_t cap);

/** 获取当前活跃好友列表快照（线程安全拷贝，返回拷贝数量 <= max_count） */
size_t       loc_share_get_peers(LocPeer* out_peers, size_t max_count);
size_t       loc_share_get_peer_count(void);

/** 注册 <50m 靠近边缘触发回调 / 拍一拍收到回调 / E2EE 短消息回调 */
void         loc_share_set_nearby_callback(loc_nearby_cb_t cb, void* user_data);
void         loc_share_set_poke_callback(loc_poke_cb_t cb, void* user_data);
void         loc_share_set_msg_callback(loc_msg_cb_t cb, void* user_data);

/* ══════════════ 纯逻辑地理与协议编解码工具（供单测与上层复用） ══════════════ */

/** 计算两点间 Haversine 球面距离（米） */
float        loc_haversine_distance_m(double lat1, double lon1, double lat2, double lon2);

/** 计算 (lat1,lon1) 指向 (lat2,lon2) 的初始方位角（0~359°，0=正北，90=正东） */
uint16_t     loc_bearing_deg(double lat1, double lon1, double lat2, double lon2);

/** 将 0~359° 方位角转为中文 8 方位字符串（"北"/"东北"/"东"/"东南"/"南"/"西南"/"西"/"西北"） */
const char*  loc_bearing_dir_cn(uint16_t bearing_deg);

/** 本地确定性模糊偏移（保证偏移距离 <= 150.0m，同一 epoch + seed 下稳定） */
void         loc_apply_fuzzy_offset(double lat, double lon, uint64_t seed,
                                    double* out_lat, double* out_lon);

/** 按当前状态构造 `/v1/loc/sync` 请求 JSON；返回 false 表示处于 LOC_PRIVACY_OFF 不应上报 */
bool         loc_share_build_sync_json(char* out_json, size_t cap);

/** 解析 `/v1/loc/sync` 响应 JSON，刷新 LocPeer[8] 并触发 <50m / poke 回调 */
loc_status_t loc_share_parse_sync_response(const char* resp_json, size_t len);

/* ══════════════ 宿主机单测隔离桩接口（仅 CPET_HOST_TEST 可见） ══════════════ */
#ifdef CPET_HOST_TEST
typedef bool (*loc_host_http_post_fn)(const char* url,
                                      const char* headers_json,
                                      const char* body,
                                      char* out_resp,
                                      size_t out_resp_cap,
                                      int* out_status,
                                      void* user_data);

void loc_share_host_reset_all(void);
void loc_share_host_set_time_sec(uint32_t now_sec);
uint32_t loc_share_host_get_time_sec(void);
bool loc_share_host_aldo3_enabled(void);
void loc_share_host_set_http_hook(loc_host_http_post_fn fn, void* user_data);
uint32_t loc_share_host_get_decrypt_fail_count(void);
uint32_t loc_share_host_get_replay_reject_count(void);
bool loc_share_host_get_sk(uint8_t out_sk[32]);
bool loc_share_host_get_peer_key(const char* peer_id, uint8_t out_key[32]);
#endif

#ifdef __cplusplus
}
#endif

#endif /* CPET_LOC_SHARE_H */
