/**
 * @file boot_phase.cpp
 * @brief 实机试用版开机与首次引导状态机实现
 */

#include "boot_phase.h"
#include "hspi_protocol.h"
#include <string.h>

const char* boot_phase_name(boot_phase_id_t phase) {
    switch (phase) {
        case BOOT_PHASE_ANIM:       return "BOOT_ANIM";
        case BOOT_PHASE_FACTORY:    return "FACTORY";
        case BOOT_PHASE_SAFE:       return "SAFE";
        case BOOT_PHASE_IDENTITY:   return "IDENTITY";
        case BOOT_PHASE_PROVISION:  return "PROVISION";
        case BOOT_PHASE_APIKEY:     return "APIKEY";
        case BOOT_PHASE_FIRST_MEET: return "FIRST_MEET";
        case BOOT_PHASE_READY:      return "READY";
        default:                    return "?";
    }
}

boot_phase_view_t boot_phase_evaluate(const boot_phase_input_t* in) {
    boot_phase_view_t v;
    memset(&v, 0, sizeof(v));
    if (!in) {
        v.phase       = BOOT_PHASE_ANIM;
        v.title       = "CYBER-PET";
        v.subtitle    = "Initializing...";
        v.action_hint = "";
        return v;
    }

    v.safe_mode_active = (in->key1_held_ms >= BOOT_HOLD_TRIGGER_MS);

    /* 1. 优先响应开机长按 KEY4 进内建自检菜单（即便在动画期内按住满 1.5s 也立即响应） */
    if (in->key4_held_ms >= BOOT_HOLD_TRIGGER_MS && !in->factory_dismissed) {
        v.phase            = BOOT_PHASE_FACTORY;
        v.anim_progress_pct = 100;
        v.title            = "FACTORY SELF-TEST";
        v.subtitle         = "I2C / PMIC / HSPI / AMOLED / Touch";
        v.action_hint      = "KEY2: PICO USB | KEY4: Exit";
        return v;
    }

    /* 2. 开机长按 KEY1 进安全模式确认屏 */
    if (v.safe_mode_active && !in->safe_acknowledged) {
        v.phase            = BOOT_PHASE_SAFE;
        v.anim_progress_pct = 100;
        v.title            = "SAFE MODE (安全模式)";
        v.subtitle         = "已暂停 AI 开机自启程序";
        v.action_hint      = "按 KEY3 继续进入桌面";
        return v;
    }

    /* 3. 开机动画预留槽（2.5 秒） */
    if (in->elapsed_ms < BOOT_ANIM_DURATION_MS) {
        v.phase = BOOT_PHASE_ANIM;
        uint32_t pct = (in->elapsed_ms * 100u) / BOOT_ANIM_DURATION_MS;
        if (pct > 100u) pct = 100u;
        v.anim_progress_pct = (uint8_t)pct;
        v.title             = "CYBER-PET";
        v.subtitle          = "正在唤醒赛博猫...";
        v.action_hint       = "KEY4: 自检 | KEY1: 安全模式";
        return v;
    }
    v.anim_progress_pct = 100;

    /* 4. 宠物唯一身份构建/恢复（IDENTITY） */
    if (!in->has_identity) {
        v.phase = BOOT_PHASE_IDENTITY;
        v.title = "创建宠物唯一身份";
        if (in->has_sd_backup) {
            v.subtitle    = "检测到 TF 卡备份，可输入 6 位 PIN 恢复";
            v.action_hint = "触屏输入 PIN 恢复 | KEY3 新建身份";
        } else {
            v.subtitle    = "正在用双芯硬件真随机数生成密钥对...";
            v.action_hint = "生成后可设 6 位 PIN 备份至 TF 卡";
        }
        return v;
    }

    /* 5. 配网向导（PROVISION） */
    if (in->wifi_state != HSPI_WIFI_ST_ONLINE && !in->offline_accepted) {
        v.phase = BOOT_PHASE_PROVISION;
        if (in->wifi_state == HSPI_WIFI_ST_PROVISIONED) {
            v.title       = "正在连接 Wi-Fi...";
            v.subtitle    = "若长时间未连上，请检查密码或重选热点";
            v.action_hint = "触屏重选 Wi-Fi | KEY4 暂用离线模式";
        } else {
            v.title       = "连接 Wi-Fi 网络";
            v.subtitle    = "支持：①屏幕选网 ②连 CyberPet-Setup ③TF卡 setup.json";
            v.action_hint = "触屏选择热点 | KEY4 暂用离线模式";
        }
        return v;
    }

    /* 6. API Key 配置与连通性校验（APIKEY） */
    if ((!in->has_api_key || !in->apikey_verified) && !in->offline_accepted) {
        v.phase = BOOT_PHASE_APIKEY;
        if (!in->has_api_key) {
            v.title       = "配置 DeepSeek API Key";
            v.subtitle    = "支持：TF卡 setup.json / 192.168.4.1 / 触屏键盘";
            v.action_hint = "导入或输入 API Key | KEY4 离线跳过";
        } else {
            v.title       = "正在校验 API Key...";
            v.subtitle    = "向 DeepSeek 发送最小连通性握手 (4 tokens)";
            v.action_hint = "请稍候或按 KEY3 重试";
        }
        return v;
    }

    /* 7. 首次见面破冰与引导（FIRST_MEET） */
    if (!in->first_meet_done && !in->offline_accepted) {
        v.phase       = BOOT_PHASE_FIRST_MEET;
        v.title       = "初次见面 · 猫与人";
        v.subtitle    = "人，给我取个名字吧（不取我就叫“猫”）";
        v.action_hint = "按住 KEY2 语音或触屏打字回应";
        return v;
    }

    /* 8. 全部就绪，进入 5 页桌面（READY） */
    v.phase       = BOOT_PHASE_READY;
    v.title       = "READY";
    v.subtitle    = v.safe_mode_active ? "安全模式桌面" : "桌面就绪";
    v.action_hint = "左右滑动切页 | 按住 KEY2 说话";
    return v;
}

bool boot_phase_allows_ai_autostart(const boot_phase_view_t* view) {
    if (!view) return false;
    return (view->phase == BOOT_PHASE_READY) && (!view->safe_mode_active);
}

bool boot_phase_allows_chat(boot_phase_id_t phase) {
    return (phase == BOOT_PHASE_FIRST_MEET) || (phase == BOOT_PHASE_READY);
}
