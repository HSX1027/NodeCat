#ifndef CPET_BOOT_PHASE_H
#define CPET_BOOT_PHASE_H

/**
 * @file boot_phase.h
 * @brief 实机试用版开机与首次引导状态机（BOOT_ANIM → IDENTITY → PROVISION → APIKEY → FIRST_MEET → READY）
 *
 * 状态顺序与跳转守卫：
 *   1. `BOOT_PHASE_ANIM`       : 开机后 2.5s 动画预留槽（支持 GIF 资源或程序化赛博猫耳脉冲动画）
 *   2. `BOOT_PHASE_FACTORY`    : 开机按住 KEY4 ≥ 1500ms 进入到货分级内建自检菜单
 *   3. `BOOT_PHASE_SAFE`       : 开机按住 KEY1 ≥ 1500ms 进入安全模式（跳过 AI 自启程序）
 *   4. `BOOT_PHASE_IDENTITY`   : 检查是否已有设备唯一宠物身份（`CP-XXXX-XXXX-XXXX`），
 *                                支持从 TF 卡 `/sdcard/cyberpet_identity.cpbak` 输入 6 位 PIN 恢复或新建
 *   5. `BOOT_PHASE_PROVISION`  : 配网向导（本机屏幕扫描 + 键盘 / SoftAP `192.168.4.1` / TF 卡 `setup.json`）
 *   6. `BOOT_PHASE_APIKEY`     : DeepSeek API Key 注入与最小连通性校验（或用户明确选择离线使用）
 *   7. `BOOT_PHASE_FIRST_MEET` : AI 猫首次主动破冰对话（自我介绍、请“人”取名或自称“猫”、记入核心记忆、引导构建首个技能）
 *   8. `BOOT_PHASE_READY`      : 进入标准 5 页桌面与常驻运行态
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOOT_ANIM_DURATION_MS   2500u
#define BOOT_HOLD_TRIGGER_MS    1500u

typedef enum {
    BOOT_PHASE_ANIM = 0,
    BOOT_PHASE_FACTORY,
    BOOT_PHASE_SAFE,
    BOOT_PHASE_IDENTITY,
    BOOT_PHASE_PROVISION,
    BOOT_PHASE_APIKEY,
    BOOT_PHASE_FIRST_MEET,
    BOOT_PHASE_READY,
    BOOT_PHASE_COUNT
} boot_phase_id_t;

/** 配网渠道枚举 */
typedef enum {
    PROV_CHANNEL_ONDEVICE_SCAN = 0, /* 渠道 A：本机屏幕扫描 Wi-Fi + 触屏键盘输入密码 */
    PROV_CHANNEL_SOFTAP_PORTAL = 1, /* 渠道 B：手机连 CyberPet-Setup 打开 192.168.4.1 */
    PROV_CHANNEL_SDCARD_JSON   = 2  /* 渠道 C：TF 卡 /sdcard/setup.json 一键导入 */
} boot_prov_channel_t;

typedef struct {
    uint32_t elapsed_ms;        /* 开机至今经过的毫秒数 */
    uint32_t key1_held_ms;      /* 开机期间 KEY1 持续按住时长（≥1500ms 进 SAFE 模式） */
    uint32_t key4_held_ms;      /* 开机期间 KEY4 持续按住时长（≥1500ms 进 FACTORY 菜单） */
    bool     factory_dismissed; /* 用户已按 KEY4 退出工厂菜单 */
    bool     safe_acknowledged; /* 用户已确认安全模式提示，继续进入系统但禁用 AI 自启 */
    bool     has_identity;      /* NVS 中是否已有合法的 `CP-XXXX-XXXX-XXXX` 宠物身份 */
    bool     has_sd_backup;     /* TF 卡是否存在 `/sdcard/cyberpet_identity.cpbak` */
    int      wifi_state;        /* HSPI_WIFI_ST_* (0=未配置, 1=已配置连接中, 2=已联网) */
    bool     has_api_key;       /* 是否已有 API Key */
    bool     apikey_verified;   /* API Key 是否已通过最小连通性验证 */
    bool     offline_accepted;  /* 用户是否显式选择了“暂不联网/仅用离线功能” */
    bool     first_meet_done;   /* 是否已完成首次破冰对话与引导 */
} boot_phase_input_t;

typedef struct {
    boot_phase_id_t phase;
    bool            safe_mode_active; /* 若开机触发过 SAFE 模式，保持为 true 以跳过 AI 自启 */
    uint8_t         anim_progress_pct;/* 0..100 开机动画进度 */
    const char*     title;            /* 当前阶段标题 */
    const char*     subtitle;         /* 当前阶段副标题/引导提示 */
    const char*     action_hint;      /* 底部按键/触屏操作提示 */
} boot_phase_view_t;

/** 纯函数：根据当前观测输入决定所处阶段与视图（无全局副作用，宿主可全分支穷举断言） */
boot_phase_view_t boot_phase_evaluate(const boot_phase_input_t* in);

/** 阶段名称字符串 */
const char* boot_phase_name(boot_phase_id_t phase);

/** 当前阶段是否允许启动用户安装的 AI 常驻/自启程序（仅 READY 且非 SAFE 模式返回 true） */
bool boot_phase_allows_ai_autostart(const boot_phase_view_t* view);

/** 当前阶段是否允许发起日常 AI 聊天（FIRST_MEET 与 READY 阶段允许） */
bool boot_phase_allows_chat(boot_phase_id_t phase);

#ifdef __cplusplus
}
#endif

#endif /* CPET_BOOT_PHASE_H */
