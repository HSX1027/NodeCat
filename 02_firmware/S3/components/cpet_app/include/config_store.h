#ifndef CPET_CONFIG_STORE_H
#define CPET_CONFIG_STORE_H

/**
 * @file config_store.h
 * @brief 系统级配置存储（与 AI 沙箱 ProgramStore 物理隔离）
 *
 * 铁律：
 *   1. 本模块仅由系统基座（开机状态机、设置页、首次见面流程、对话信封）受控读写，
 *      **绝不暴露给 SandboxVM / IOEngine** —— AI 自编程产物无法篡改配额、身份或称呼。
 *   2. 宠物种类固定为“猫”：
 *      - 用户在首次见面或对话/设置页取名后存入 `pet_name`；
 *      - 若 `pet_name` 为空，宠物自称单字 **"猫"**（`config_store_effective_pet_name()`）；
 *      - 宠物对用户的默认称呼为单字 **"人"**（`config_store_owner_call()`）；
 *      - v0.18.0：支持用户约定自定义称呼（如昵称、名字），但若请求设为 `"主人"`，
 *        必须经用户二次显式确认（`confirmed = true`），未确认的 JSON 篡改仍强制拉回 `"人"`。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CPET_PET_ID_MAX         20
#define CPET_PET_NAME_MAX       32
#define CPET_OWNER_CALL_MAX     24
#define CPET_WALLPAPER_PATH_MAX 64
#define CPET_POKE_TEXT_MAX      48

typedef enum {
    CPET_POKE_VIB_ONLY    = 0,
    CPET_POKE_LED_ONLY    = 1,
    CPET_POKE_SCREEN_ONLY = 2,
    CPET_POKE_VIB_LED     = 3,
    CPET_POKE_VIB_SCREEN  = 4,
    CPET_POKE_LED_SCREEN  = 5,
    CPET_POKE_ALL         = 6,
} cpet_poke_mode_t;

typedef enum {
    CPET_VIB_SINGLE = 0, /* 单震 200ms */
    CPET_VIB_DOUBLE = 1, /* 双连轻震 120ms-停120ms-180ms */
    CPET_VIB_LONG   = 2, /* 柔长震 450ms */
    CPET_VIB_TRIPLE = 3, /* 三连轻拍 90ms×3 */
} cpet_vib_pattern_t;

typedef enum {
    CPET_VIB_SOFT   = 0, /* 轻柔 2300 mV ("soft") */
    CPET_VIB_MEDIUM = 1, /* 中等 2800 mV ("medium", 默认) */
    CPET_VIB_STRONG = 2, /* 强劲 3300 mV ("strong") */
} cpet_vib_level_t;

typedef enum {
    CPET_POKE_LED_PULSE = 0, /* 呼吸 */
    CPET_POKE_LED_FLASH = 1, /* 3连闪 */
    CPET_POKE_LED_SOLID = 2, /* 短亮 */
} cpet_poke_led_style_t;

typedef enum {
    CPET_POKE_SCR_NONE  = 0,
    CPET_POKE_SCR_STAR  = 1, /* 星芒闪耀 */
    CPET_POKE_SCR_PAW   = 2, /* 猫爪拍屏 */
    CPET_POKE_SCR_TEXT  = 3, /* 极简文案弹窗 */
} cpet_poke_screen_style_t;
#define CPET_POKE_SCR_HEART CPET_POKE_SCR_STAR /* 兼容历史枚举别名 */

typedef struct {
    uint8_t  mode;                            /* cpet_poke_mode_t，默认 6=CPET_POKE_ALL */
    uint8_t  vib_pattern;                     /* cpet_vib_pattern_t，默认 0=CPET_VIB_SINGLE */
    uint8_t  vib_level;                       /* cpet_vib_level_t，默认 1=CPET_VIB_MEDIUM (2800 mV) */
    uint32_t led_rgb;                         /* RGB 24-bit 颜色，默认 0x34D399 薄荷青 */
    uint8_t  led_style;                       /* cpet_poke_led_style_t，默认 0=CPET_POKE_LED_PULSE */
    uint8_t  screen_style;                    /* cpet_poke_screen_style_t，默认 1=CPET_POKE_SCR_STAR */
    char     screen_text[CPET_POKE_TEXT_MAX]; /* 自定义显示文案，空串时默认 "<好友名> 拍了拍你" */
} cpet_poke_fx_t;

typedef struct {
    bool     has_poke_fx;
    bool     has_mode;
    bool     has_vib_pattern;
    bool     has_vib_level;
    bool     has_led_rgb;
    bool     has_led_style;
    bool     has_screen_style;
    bool     has_screen_text;
    uint8_t  mode;
    uint8_t  vib_pattern;
    uint8_t  vib_level;
    uint32_t led_rgb;
    uint8_t  led_style;
    uint8_t  screen_style;
    char     screen_text[CPET_POKE_TEXT_MAX];
} cpet_poke_fx_patch_t;

typedef struct {
    char     pet_id[CPET_PET_ID_MAX];           /* "CP-XXXX-XXXX-XXXX"，只读身份标识 */
    char     pet_name[CPET_PET_NAME_MAX];       /* 用户取的名字；为空时自称“猫” */
    char     owner_call[CPET_OWNER_CALL_MAX];   /* 对用户的称呼，默认为 "人" */
    char     pending_owner_call[CPET_OWNER_CALL_MAX]; /* 待二次确认的特殊称呼（如 "主人"） */
    bool     owner_call_confirmed;              /* 是否已显式确认特殊称呼 */
    bool     first_meet_done;                   /* 是否已完成首次见面引导 */
    bool     apikey_verified;                   /* API Key 是否已通过最小连通性校验 */
    bool     tts_enabled;                       /* 蓝牙 A2DP 语音合成开关（绝无本地扬声器） */
    bool     bt_chime_enabled;                  /* 蓝牙连接成功提示音（《欢乐颂》，默认 true） */
    bool     led_enabled;                       /* WS2812 全局灯效总开关（默认 true） */
    bool     ai_enabled;                        /* 云端 AI 总开关（默认 true，关闭后 0 请求/0 token） */
    bool     show_build_trace;                  /* 自编程 1/4~4/4 进度与修复过程展示（默认 true） */
    uint8_t  brightness;                        /* 屏幕亮度 10..255，默认 200 */
    uint16_t quiet_start_min;                   /* 免打扰起始分钟（0..1439，默认 1380=23:00） */
    uint16_t quiet_end_min;                     /* 免打扰结束分钟（0..1439，默认 480=08:00） */
    uint8_t  daily_proactive_cap;               /* 每日主动搭话上限（1..50，默认 12） */
    uint8_t  daily_daydream_cap;                /* 每日白日梦上限（1..24，默认 6） */
    uint32_t rest_until_ms;                     /* v0.18.0：猫主动或应约安静休息截止时间戳 */

    /* 锁屏与动态壁纸非敏感配置（PIN 密码与哈希绝不进入本结构与 JSON） */
    bool     lock_enabled;                      /* 是否启用自动锁屏，默认 false */
    uint16_t screen_off_sec;                    /* 自动息屏/锁屏秒数：0(关)/15/30/60/120，默认 30 */
    uint16_t aod_timeout_sec;                   /* AOD 仅时钟停留秒数：5/8/15/30，默认 8 */
    uint8_t  wallpaper_id;                      /* 0..3 内置程序化动效，4 = TF 卡自定义壁纸 */
    char     wallpaper_path[CPET_WALLPAPER_PATH_MAX]; /* TF 卡自定义壁纸路径 */
    uint8_t  pet_pal;                           /* 宠物空间猫毛色涂装 0..4，默认 1 = 奶油白 */
    uint8_t  ai_perm_mode;                      /* AI 权限分级：0=极简(MINIMAL), 1=标准(STANDARD), 2=创造(CREATIVE) */

    /* 阶段 2：点对点“拍一拍”个性化反馈配置 */
    cpet_poke_fx_t poke_fx;
} cpet_config_t;

/** TF 卡 `/sdcard/setup.json` 一键导入结构 */
typedef struct {
    bool has_ssid;
    char ssid[64];
    char pass[64];
    bool has_apikey;
    char apikey[128];
    bool has_asr_key;
    char asr_key[128];
    bool has_pet_name;
    char pet_name[CPET_PET_NAME_MAX];
} cpet_setup_import_t;

/** 初始化为出厂默认值（pet_name=""，owner_call="人"，tts_enabled=true 等） */
void config_store_init_defaults(cpet_config_t* cfg);

/** 设置宠物身份 ID（仅当当前 pet_id 为空或 force=true 时允许写入，且校验 CP-XXXX-XXXX-XXXX 格式） */
bool config_store_set_pet_id(cpet_config_t* cfg, const char* pet_id, bool force);

/** 设置宠物名字（自动去除首尾空白、过滤控制字符；传空串则恢复默认自称“猫”） */
bool config_store_set_pet_name(cpet_config_t* cfg, const char* name);

/**
 * @brief 设置宠物对用户的称呼（v0.18.0）
 *
 * 规则：
 *   - 传空串或 NULL 恢复默认 `"人"`；
 *   - 普通昵称（如 `"阿哲"`、`"搭档"`）直接生效并返回 true；
 *   - 若请求设为 `"主人"` 且 `confirmed == false`，则存入 `pending_owner_call` 等待二次确认，
 *     当前 `owner_call` 保持不变并返回 false；仅当 `confirmed == true` 时才生效。
 */
bool config_store_set_owner_call(cpet_config_t* cfg, const char* call, bool confirmed);

/** 获取宠物有效自称：若用户已取名则返回 `cfg->pet_name`，否则返回 `"猫"` */
const char* config_store_effective_pet_name(const cpet_config_t* cfg);

/** 获取宠物对用户的称呼：默认返回 `"人"`，若已设置自定义称呼则返回 `cfg->owner_call` */
const char* config_store_owner_call(const cpet_config_t* cfg);

/** 序列化为紧凑 JSON（供 NVS / 备份持久化） */
bool config_store_to_json(const cpet_config_t* cfg, char* out, size_t cap);

/** 从 JSON 恢复配置（缺失字段保持默认，越界数值自动夹紧，未确认的 "主人" 强制拉回 "人"） */
bool config_store_from_json(cpet_config_t* cfg, const char* json, size_t len);

/** 解析 TF 卡 `/sdcard/setup.json` 一键配网与初始配置 */
bool config_store_parse_setup_json(const char* json, size_t len, cpet_setup_import_t* out);

/** 全局单例访问器（设备端主循环与设置页共用） */
cpet_config_t* config_store_global(void);

/** 初始化 poke_fx 默认值 */
void config_store_poke_fx_init_defaults(cpet_poke_fx_t* fx);

/** 解析局部/完整 poke_fx JSON 对象为补丁结构（颜色支持 "#RRGGBB"/整数，枚举支持字符串/数字） */
bool config_store_poke_fx_parse_patch(const char* json, size_t len, cpet_poke_fx_patch_t* out);

/** 将 poke_fx 补丁局部应用到配置（未提供的字段保留原值，数值钳位、文本 UTF-8 安全截断） */
bool config_store_poke_fx_apply_patch(cpet_poke_fx_t* fx, const cpet_poke_fx_patch_t* patch);

/** poke_fx 枚举名称与档位映射辅助 */
const char* config_store_poke_mode_name(uint8_t mode);
const char* config_store_vib_pattern_name(uint8_t pattern);
const char* config_store_vib_level_name(uint8_t level);
uint16_t    config_store_vib_level_mv(uint8_t level);
uint8_t     config_store_vib_level_from_mv(int64_t mv);
const char* config_store_poke_led_style_name(uint8_t style);
const char* config_store_poke_screen_style_name(uint8_t style);

#ifdef __cplusplus
}
#endif

#endif /* CPET_CONFIG_STORE_H */
