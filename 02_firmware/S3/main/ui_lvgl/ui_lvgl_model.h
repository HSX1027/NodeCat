/**
 * @file ui_lvgl_model.h
 * @brief CyberPet OS 2.0 LVGL UI 纯 C 数据模型与回调接口（真机 S3 与宿主机模拟器共用）
 *
 * 零 ESP-IDF 强依赖，仅依赖标准 C99 类型与 lvgl.h。
 * 保持与 v1.x cpet_app_glue.cpp 100% 向后兼容。
 */
#ifndef UI_LVGL_MODEL_H
#define UI_LVGL_MODEL_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

/* 屏幕物理尺寸与安全圆角常数 */
#define CPET_SCREEN_W           410
#define CPET_SCREEN_H           502
#define CPET_CORNER_R           112

#define CPET_MUSIC_MAX_TRACKS   64
#define CPET_AI_MAX_SKILLS      6
#define CPET_PAGE_COUNT         5
#define CPET_CHAT_MAX_MSGS      6
#define CPET_IDE_MAX_TURNS      10
#define CPET_RADAR_MAX_PEERS    8

/** 真机兼容页面索引（保留枚举值与 CPET_PAGE_COUNT=5 不变） */
typedef enum {
    CPET_PAGE_HOME     = 0,
    CPET_PAGE_MUSIC    = 1,
    CPET_PAGE_AI_LAB   = 2,
    CPET_PAGE_SETTINGS = 3,
    CPET_PAGE_STATUS   = 4,
} cpet_page_id_t;

/** CyberPet OS 2.0 完整导航视图枚举（双主屏 + 应用全屏页） */
typedef enum {
    CPET_OS_VIEW_COMPANION    = 0, /* 主屏 1：陪伴对话 */
    CPET_OS_VIEW_DESKTOP      = 1, /* 主屏 2：2列大卡片应用桌面 */
    CPET_OS_VIEW_IDE_SESSIONS = 2, /* VibeCoding IDE 视图 A：会话列表 */
    CPET_OS_VIEW_IDE_DEBUG    = 3, /* VibeCoding IDE 视图 B：单应用调试会话 */
    CPET_OS_VIEW_WALLPAPER    = 4, /* 壁纸库 */
    CPET_OS_VIEW_MUSIC        = 5, /* 蓝牙音乐播放器 */
    CPET_OS_VIEW_SETTINGS     = 6, /* 系统设置 */
    CPET_OS_VIEW_STATUS       = 7, /* 设备状态 */
    CPET_OS_VIEW_PET_SPACE    = 8, /* 宠物空间（原 page_home 独立应用页） */
    CPET_OS_VIEW_RADAR        = 9, /* 寻伴雷达 */
    CPET_VIEW_RADAR           = CPET_OS_VIEW_RADAR,
} cpet_os_view_t;

/** 宠物情绪表情枚举 */
typedef enum {
    CPET_MOOD_HAPPY    = 0,
    CPET_MOOD_LISTENING,
    CPET_MOOD_THINKING,
    CPET_MOOD_SLEEPY,
    CPET_MOOD_CURIOUS,
} cpet_pet_mood_t;

/** 宠物空间互动动作枚举 */
typedef enum {
    CPET_PET_ACT_POKE = 0, /* 轻戳猫本体 */
    CPET_PET_ACT_PET  = 1, /* 撸猫 / 长按抚摸 */
    CPET_PET_ACT_FEED = 2, /* 喂食 */
    CPET_PET_ACT_PLAY = 3, /* 逗猫 */
} cpet_pet_act_t;

/** 四态全屏锁屏与特殊状态浮层 */
typedef enum {
    CPET_OVERLAY_NONE           = 0,
    CPET_OVERLAY_AOD_CLOCK      = 1, /* 纯黑极简 AOD 时钟 */
    CPET_OVERLAY_LOCK_WALLPAPER = 2, /* 动态/JPG 壁纸锁屏 */
    CPET_OVERLAY_PIN_ENTRY      = 3, /* 4-6 位九宫格密码输入 */
    CPET_OVERLAY_USB_MSC        = 4, /* USB U 盘传输全屏提示 */
} cpet_overlay_mode_t;

/** 全局拍一拍弹窗样式（与 config_store.h cpet_poke_screen_style_t 对齐） */
typedef enum {
    CPET_POKE_UI_NONE = 0,
    CPET_POKE_UI_STAR = 1, /* 星芒闪耀 */
    CPET_POKE_UI_PAW  = 2, /* 猫爪拍屏 */
    CPET_POKE_UI_TEXT = 3, /* 极简文案弹窗 */
} cpet_poke_ui_style_t;
#define CPET_POKE_UI_HEART CPET_POKE_UI_STAR /* 兼容历史枚举别名 */

/** 音乐曲目条目 */
typedef struct {
    char     title[48];
    char     artist[36];
    uint16_t duration_sec;
    bool     favorite;
} cpet_music_track_t;

/** AI 自编程技能条目 */
typedef struct {
    char name[32];
    char summary[64];
    bool running;
} cpet_ai_skill_t;

/** 对话气泡条目 */
typedef struct {
    bool is_user;
    char text[140];
} cpet_chat_msg_t;

/** VibeCoding IDE 会话元数据 */
typedef struct {
    char    app_name[32];
    uint8_t version;
    bool    running;
    char    summary[64];
    char    updated_at[20];
} cpet_ide_session_t;

/** 寻伴雷达好友条目 */
typedef struct {
    bool     active;
    bool     online;
    char     device_id[24];
    char     pet_name[32];
    float    dist_m;          /* <0 表示无有效距离 */
    uint16_t bearing_deg;     /* 0..359° (0=正北, 90=正东) */
    char     bearing_dir[16]; /* 中文方位（如 "东北"） */
    bool     is_cached;
    uint32_t cache_age_sec;
    char     mood[24];
    bool     poked_me;
    char     sas_code[8];
    char     last_msg[64];
    char     place_label[32];
} cpet_radar_peer_t;

/** 寻伴雷达状态快照 */
typedef struct {
    uint8_t           privacy_mode; /* 0=关闭, 1=隐身, 2=模糊, 3=精确 */
    uint8_t           fix_source;   /* 0=已关闭, 1=卫星, 2=室内缓存, 3=模拟坐标, 4=搜星中 */
    uint8_t           sats;
    bool              fix_valid;
    bool              is_cached;
    bool              is_simulated;
    bool              baro_calibrated;
    uint8_t           gps_sats;
    bool              gps_fix_live;
    float             baro_hpa;
    int8_t            my_floor;
    uint32_t          cache_age_sec;
    char              my_place[32];
    char              pair_code[8];
    uint32_t          pair_ttl_sec;
    uint8_t           peer_count;
    cpet_radar_peer_t peers[CPET_RADAR_MAX_PEERS];
    char              event_hint[64];
    char              last_event_msg[96];
    bool              syncing;
} cpet_radar_state_t;

#define CPET_BT_MAX_DEVS   6
#define CPET_WIFI_MAX_APS  6

/** 扫描到的 Wi-Fi 热点（由 PICO HSPI_CMD_WIFI_SCAN 上报） */
typedef struct {
    char   ssid[33];
    int8_t rssi;
    bool   open;
} cpet_wifi_ap_t;

/** 扫描到的蓝牙音频设备（由 PICO CoD/EIR 过滤并上报） */
typedef struct {
    char   bda[18];          /* "AA:BB:CC:DD:EE:FF" */
    char   name[32];         /* 设备名 */
    int8_t rssi;             /* dBm */
} cpet_bt_dev_t;

/** 全局 UI 数据快照（由真机业务层或宿主机模拟器填充） */
typedef struct {
    /* 1. 首次开机欢迎页控制 */
    bool show_welcome;

    /* 2. 顶部状态栏与时间 */
    char     time_str[8];        /* 例 "17:30" */
    char     date_str[24];       /* 例 "12月06日 星期日" */
    uint8_t  battery_pct;        /* 0..100 */
    uint16_t battery_mv;         /* 例 3980 */
    bool     charging;
    bool     wifi_connected;
    char     wifi_ssid[32];
    bool     bt_connected;
    char     bt_device[32];
    char     bt_saved_name[32];
    char     bt_saved_mac[18];
    uint8_t  bt_state;           /* 0=未连接 1=扫描中 2=连接中 3=已连接 */
    bool     bt_chime_enabled;   /* 连接提示音《欢乐颂》开关（默认 true） */
    uint8_t  bt_scan_count;      /* <= CPET_BT_MAX_DEVS */
    cpet_bt_dev_t bt_scan_list[CPET_BT_MAX_DEVS];
    char     bt_status_text[48]; /* 状态提示文字 */

    /* 3. 宠物空间 */
    cpet_pet_mood_t mood;
    uint8_t         pet_palette;       /* 0..4，默认 1 = 奶油白 */
    char            pet_name[24];
    char            mood_label[24];
    char            energy_label[24];
    char            pet_bubble[96];

    /* 4. 蓝牙音乐播放器 */
    bool               music_playing;
    uint8_t            music_volume;          /* 0..100 */
    uint8_t            music_buffer_pct;      /* 0..100 */
    uint8_t            music_track_idx;       /* 当前在激活歌单视图中的索引 (0xFF=不在当前视图) */
    uint8_t            music_track_count;     /* 当前激活歌单视图曲目数 <= CPET_MUSIC_MAX_TRACKS */
    uint16_t           music_elapsed_sec;     /* 已播秒数 */
    uint32_t           music_total_sec;       /* 当前曲目估算总时长（秒），0=未知(--:--) */
    uint8_t            music_order;           /* 0=循环, 1=单曲, 2=随机 */
    uint8_t            music_playlist_id;     /* 0=全部歌曲, 1=我喜欢, 2=自定义 */
    char               music_playlist_name[24];
    uint16_t           music_total_all_count; /* 全部曲库总首数 */
    uint16_t           music_fav_count;       /* 我喜欢收藏总数 */
    bool               music_cur_favorite;    /* 当前正在播放曲目是否收藏 */
    bool               music_has_lrc;         /* 当前曲目是否成功加载 .lrc */
    char               music_lrc_lines[5][64];/* 居中 5 行同步歌词 (cur-2 .. cur+2) */
    bool               music_lrc_valid[5];
    cpet_music_track_t tracks[CPET_MUSIC_MAX_TRACKS];

    /* 5. AI 对话与自编程实验室 */
    bool            ai_online;
    char            ai_model[24];
    char            ai_user_msg[96];
    char            ai_reply_msg[140];
    bool            voice_listening;
    char            voice_subtitle[96];
    uint8_t         skill_count;
    cpet_ai_skill_t skills[CPET_AI_MAX_SKILLS];

    /* 6. 设置中心（7+ 项） */
    bool    lock_enabled;
    bool    pin_configured;
    uint8_t pin_length;         /* 4..6 */
    char    screen_off_label[16]; /* 例 "30 秒" */
    char    aod_dur_label[16];    /* 例 "5 分钟" */
    uint8_t wallpaper_idx;        /* 0..3 */
    char    wallpaper_name[24];   /* 例 "星夜.jpg" */
    char    ap_ssid[32];          /* 例 "CyberPet-Setup" */

    /* 7. 设备状态页 */
    char     fw_version[24];
    char     arch_name[32];
    char     device_id[24];
    bool     tf_mounted;
    uint32_t tf_free_mb;
    uint32_t tf_total_mb;
    char     sensor_status[24];   /* 诚实显示 "未装配" */

    /* 8. 四态锁屏与 USB-MSC 浮层 */
    cpet_overlay_mode_t overlay;
    uint8_t             pin_entered_digits; /* 当前已输入位数 0..pin_length */
    uint8_t             pin_setup_step;     /* 0=解锁输入 1=设置新PIN 2=确认新PIN */
    bool                pin_error_hint;
    char                lock_notif[48];     /* 锁屏壁纸下方的简报 */

    /* ── 9. CyberPet OS 2.0 向后兼容扩展字段（零初始化安全） ── */
    bool            memory_synced;
    uint8_t         companion_msg_count;
    cpet_chat_msg_t companion_msgs[CPET_CHAT_MAX_MSGS];
    bool            typing_mode;
    char            typing_pinyin[24];
    char            typing_candidates[4][16];

    /* 应用桌面长按菜单状态 */
    bool    desktop_longpress_open;
    uint8_t desktop_longpress_idx;

    /* VibeCoding IDE 会话与单应用调试 */
    uint8_t            ide_session_count;
    cpet_ide_session_t ide_sessions[CPET_AI_MAX_SKILLS];
    uint8_t            ide_active_idx;
    bool               ide_debug_view;
    uint8_t            ide_debug_count;
    uint32_t           ide_debug_seq;
    cpet_chat_msg_t    ide_debug_msgs[CPET_IDE_MAX_TURNS];
    char               ide_build_status[48];
    char               ide_memory_hint[64];

    /* 双壁纸（桌面壁纸 vs 锁屏壁纸）与选择器高亮 */
    bool    wallpaper_dual_set;
    uint8_t desktop_wallpaper_idx;
    uint8_t lock_wallpaper_idx;
    uint8_t wallpaper_picker_sel;

    /* 寻伴雷达实时状态 */
    cpet_radar_state_t radar;

    /* ── 10. OOBE 开机向导与默认开放网 Campus-Open 状态 ── */
    bool wifi_using_default;     /* true = 当前使用出厂默认开放网 Campus-Open */
    bool wifi_prov_active;       /* true = 已请求开启配网热点 CyberPet-Setup */
    char wifi_active_ssid[32];   /* 当前生效的 WiFi SSID，例 "Campus-Open" */
    char oobe_mac_str[24];       /* 设备 MAC / 编号展示 */

    /* ── 11. 设置页：屏幕直接 Wi-Fi 扫描配网与 AI 3 档权限 ── */
    uint8_t        ai_perm_mode; /* 0=极简, 1=标准, 2=创造 */
    uint8_t        wifi_scan_count;
    cpet_wifi_ap_t wifi_scan_list[CPET_WIFI_MAX_APS];
    bool           wifi_scanning;
    char           wifi_status_text[48];
} cpet_ui_model_t;

/** UI 事件回调表（可为空指针，空指针安全忽略） */
typedef struct {
    void (*on_welcome_enter)(void *user_data);
    void (*on_page_changed)(cpet_page_id_t page, void *user_data);
    void (*on_music_toggle_play)(void *user_data);
    void (*on_music_prev)(void *user_data);
    void (*on_music_next)(void *user_data);
    void (*on_music_select_track)(uint8_t idx, void *user_data);
    void (*on_music_volume_delta)(int8_t delta, void *user_data);
    void (*on_ai_run_skill)(uint8_t skill_idx, void *user_data);
    void (*on_setting_toggle_lock)(bool enabled, void *user_data);
    void (*on_setting_config_pin)(void *user_data);
    void (*on_setting_cycle_screen_off)(void *user_data);
    void (*on_setting_cycle_aod)(void *user_data);
    void (*on_setting_cycle_wallpaper)(void *user_data);
    void (*on_setting_lock_now)(void *user_data);
    void (*on_setting_enter_usb_msc)(void *user_data);
    void (*on_lock_unlock_swipe)(void *user_data);
    void (*on_pin_digit)(char digit, void *user_data);
    void (*on_pin_backspace)(void *user_data);
    void (*on_pin_cancel)(void *user_data);
    void (*on_usb_msc_safe_exit)(void *user_data);
    void *user_data;

    /* ── OS 2.0 新增交互回调（可为 NULL） ── */
    void (*on_companion_voice_hold)(bool pressed, void *user_data);
    void (*on_companion_voice_cancel)(void *user_data);
    void (*on_companion_send_text)(const char *text, void *user_data);
    void (*on_ide_new_app)(void *user_data);
    void (*on_ide_select_app)(uint8_t idx, void *user_data);
    void (*on_ide_test_run)(uint8_t idx, void *user_data);
    void (*on_ide_back)(void *user_data);
    void (*on_ide_send_text)(const char *text, void *user_data);
    void (*on_ide_voice_hold)(bool pressed, void *user_data);
    void (*on_ide_voice_cancel)(void *user_data);
    void (*on_app_longpress_edit)(uint8_t idx, void *user_data);
    void (*on_app_longpress_rollback)(uint8_t idx, void *user_data);
    void (*on_app_longpress_delete)(uint8_t idx, void *user_data);
    void (*on_wallpaper_apply)(uint8_t wp_idx, bool set_lock, bool set_desktop, void *user_data);

    /* ── 寻伴雷达回调（可为 NULL） ── */
    void (*on_radar_cycle_privacy)(void *user_data);
    void (*on_radar_refresh_pair)(void *user_data);
    void (*on_radar_poke)(const char *peer_id, void *user_data);
    void (*on_radar_sync_now)(void *user_data);

    /* ── OOBE 欢迎向导与网络切换回调（可为 NULL） ── */
    void (*on_welcome_use_campus)(void *user_data);
    void (*on_welcome_start_prov)(void *user_data);
    void (*on_welcome_restore_default)(void *user_data);
    void (*on_welcome_config_pin)(bool ensure_campus_atv, void *user_data);
    void (*on_setting_replay_oobe)(void *user_data);

    /* ── 实验微技能运行舞台回调（可为 NULL） ── */
    void (*on_skill_stage_stop)(void *user_data);

    /* ── 蓝牙音频（A2DP 耳机配对与《欢乐颂》提示音）回调（可为 NULL） ── */
    void (*on_setting_bt_scan)(void *user_data);
    void (*on_setting_bt_connect)(const char *bda, void *user_data);
    void (*on_setting_bt_disconnect)(void *user_data);
    void (*on_setting_bt_toggle_chime)(bool enabled, void *user_data);
    void (*on_setting_bt_test_chime)(void *user_data);

    /* ── 宠物空间互动与毛色持久化回调（可为 NULL） ── */
    void (*on_pet_interact)(cpet_pet_act_t act, uint8_t combo, void *user_data);
    void (*on_pet_palette_change)(uint8_t pal, void *user_data);

    /* ── 音乐歌单 / 播放顺序 / 收藏持久化回调（可为 NULL） ── */
    void (*on_music_cycle_order)(void *user_data);
    void (*on_music_select_playlist)(uint8_t playlist_id, void *user_data);
    void (*on_music_toggle_favorite)(uint8_t view_idx, void *user_data); /* 0xFF = 当前曲目 */

    /* ── 设置页 Wi-Fi 配网 & AI 权限档位 & 雷达 1F 标定回调（可为 NULL） ── */
    void (*on_setting_set_ai_perm)(uint8_t mode, void *user_data);
    void (*on_setting_wifi_scan)(void *user_data);
    void (*on_setting_wifi_connect)(const char *ssid, const char *pass, void *user_data);
    void (*on_radar_baro_cal_1f)(void *user_data);
} cpet_ui_callbacks_t;

#ifdef __cplusplus
}
#endif

#endif /* UI_LVGL_MODEL_H */
