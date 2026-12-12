/**
 * @file mcp_tool_policy.cpp
 * @brief MCP 工具权限分级静态查表与编译期/运行期鉴权实现
 */

#include "mcp_tool_policy.h"
#include "utf8_safe.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

/* ══════════════════════════════════════════════════════════════════════════
 * 静态工具权限分级总表（全项目唯一权威权限映射表）
 * ══════════════════════════════════════════════════════════════════════════ */
static const mcp_tool_entry_t kMcpToolTable[] = {
    /* ── 1. AI_AUTO：只读感知、画布渲染、安全表情与短脉冲反馈 ── */
    { "sensor_read",       TOOL_TIER_AI_AUTO,      "只读传感器采样（温湿度/气压/IMU/步数/触控/电量）" },
    { "sense_read",        TOOL_TIER_AI_AUTO,      "只读体感传感器采样（sensor_read 别名）" },
    { "time_get",          TOOL_TIER_AI_AUTO,      "查询系统时间与运行计时" },
    { "time_read",         TOOL_TIER_AI_AUTO,      "查询当前时间（time_get 别名）" },
    { "location_read",     TOOL_TIER_AI_AUTO,      "只读当前位置与楼层状态" },
    { "battery_read",      TOOL_TIER_AI_AUTO,      "只读电池电量与充电状态" },
    { "memory_read",       TOOL_TIER_AI_AUTO,      "只读记忆摘要查询" },
    { "weather_get",       TOOL_TIER_AI_AUTO,      "免登录只读天气查询" },
    { "status_get",        TOOL_TIER_AI_AUTO,      "获取脱敏实时体感状态摘要" },
    { "canvas_draw",       TOOL_TIER_AI_AUTO,      "绘制 3 段防重叠安全区画布（cv_text/cv_val/cv_color）" },
    { "face_show",         TOOL_TIER_AI_AUTO,      "设置猫猫情绪灯效与内置表情包" },
    { "text_show",         TOOL_TIER_AI_AUTO,      "安全区文字与短句反馈" },
    { "meme_show",         TOOL_TIER_AI_AUTO,      "按情绪与标签显示表情包" },
    { "led_fx",            TOOL_TIER_AI_AUTO,      "受控指示灯灯效（led_set/led_flash/led_pulse）" },
    { "rgb_led_set",       TOOL_TIER_AI_AUTO,      "设置受控 WS2812 RGB 颜色与亮度上限" },
    { "vibrate_pulse",     TOOL_TIER_AI_AUTO,      "短脉冲触觉震动反馈（<=2000ms）" },
    { "haptic_pattern",    TOOL_TIER_AI_AUTO,      "预设震动节奏（tap/double/heartbeat/alert/celebrate）" },
    { "backlight_set",     TOOL_TIER_AI_AUTO,      "调节屏幕背光亮度（0~100）" },
    { "hid_input",         TOOL_TIER_AI_AUTO,      "受控 BLE HID 相对移动与按键输入" },
    { "media_download",    TOOL_TIER_AI_AUTO,      "受白名单约束的媒体资源下载" },
    { "ai_draw",           TOOL_TIER_AI_AUTO,      "云端 AI 绘图请求与预览贴图" },
    { "music.play",        TOOL_TIER_AI_AUTO,      "受控播放内建音乐" },
    { "music.pause",       TOOL_TIER_AI_AUTO,      "受控暂停内建音乐并释放音频资源" },
    { "music.next",        TOOL_TIER_AI_AUTO,      "受控切换下一首音乐" },
    { "music.prev",        TOOL_TIER_AI_AUTO,      "受控切换上一首音乐" },
    { "voice.listen",      TOOL_TIER_AI_AUTO,      "受控启动按键语音监听" },
    { "gallery.show",      TOOL_TIER_AI_AUTO,      "展示相册已有图片（只读）" },

    /* ── 2. USER_CONFIRM：需携带用户显式确认令牌才可放行 ── */
    { "skill_uninstall",      TOOL_TIER_USER_CONFIRM, "卸载或覆盖已安装的技能程序" },
    { "vibrate_long",         TOOL_TIER_USER_CONFIRM, "高功耗超长震动（>2000ms）" },
    { "outbound_share",       TOOL_TIER_USER_CONFIRM, "对外发送/分享记忆事实或位置密文" },
    { "web_auth_call",        TOOL_TIER_USER_CONFIRM, "携带凭据保险箱密钥访问在线服务" },
    { "ota_switch",           TOOL_TIER_USER_CONFIRM, "切换或回退客体固件槽（ota_1/ota_0）" },
    { "config_privacy_write", TOOL_TIER_USER_CONFIRM, "修改称呼约定或敏感个性化偏好" },
    { "wifi_add_profile",     TOOL_TIER_USER_CONFIRM, "添加并连接用户指定的 Wi-Fi 网络" },
    { "display_brightness",   TOOL_TIER_USER_CONFIRM, "调节 AMOLED 亮度（20..255，硬下限 20 防黑屏）" },
    { "audio_control",        TOOL_TIER_USER_CONFIRM, "控制音乐播放/暂停/切歌/调音量（0..100）" },
    { "imu_mode_set",         TOOL_TIER_USER_CONFIRM, "按需开关 imu_fast（20Hz/1Hz）" },
    { "baro_calibrate",       TOOL_TIER_USER_CONFIRM, "标定当前楼层气压基准" },

    /* ── 3. USER_ONLY：仅限用户本地操作，严禁 AI 自主触发 ── */
    { "skill_delete_all",     TOOL_TIER_USER_ONLY, "清空或批量删除技能仓库" },
    { "net_wifi_config",      TOOL_TIER_USER_ONLY, "修改 Wi-Fi SSID/密码、网络白名单或代理" },
    { "bt_pair_config",       TOOL_TIER_USER_ONLY, "修改蓝牙配对/清除绑定设备" },
    { "pin_lock_config",      TOOL_TIER_USER_ONLY, "设置、修改或关闭锁屏 PIN 与备份密钥" },
    { "privacy_config_write", TOOL_TIER_USER_ONLY, "直接写入隐私配置或清空记忆库" },
    { "usb_msc_toggle",       TOOL_TIER_USER_ONLY, "切换 USB U 盘大容量存储模式" },
    { "device_reboot",        TOOL_TIER_USER_ONLY, "触发设备重启、关机或强制深度休眠" },
    { "factory_reset",        TOOL_TIER_USER_ONLY, "恢复出厂设置或格式化存储" },
    { "raw_hw_access",        TOOL_TIER_USER_ONLY, "裸 GPIO/I2C/SPI/PMIC 寄存器读写" },
    { "music.set_playlist",   TOOL_TIER_USER_ONLY, "篡改音乐播放列表（不对 AI 开放）" },
    { "music.current_track",  TOOL_TIER_USER_ONLY, "读取播放器内部曲目状态（不对 AI 开放）" },
    { "gallery.delete",       TOOL_TIER_USER_ONLY, "删除相册文件（不对 AI 开放）" },
    { "gallery.import",       TOOL_TIER_USER_ONLY, "任意写入相册文件（不对 AI 开放）" },
    { "voice.transcribe",     TOOL_TIER_USER_ONLY, "内部原始录音转写接口（不对 AI 开放）" },
};

static const size_t kMcpToolCount = sizeof(kMcpToolTable) / sizeof(kMcpToolTable[0]);

static void set_verdict(mcp_policy_verdict_t* out,
                        bool allowed,
                        mcp_tool_tier_t tier,
                        mcp_policy_code_t code,
                        const char* msg) {
    if (!out) return;
    out->allowed = allowed;
    out->tier    = tier;
    out->code    = code;
    cpet_utf8_safe_copy(out->reason, sizeof(out->reason), msg ? msg : "");
}

static mcp_policy_code_t validate_user_auth(const mcp_user_auth_t* auth,
                                            const char* expected_tool,
                                            uint32_t now_ms,
                                            char* err_out,
                                            size_t err_cap) {
    if (!auth || !auth->user_confirmed || !auth->token || auth->token[0] == '\0') {
        snprintf(err_out, err_cap, "需要用户显式确认令牌（缺少有效的 user_confirmed/token）");
        return MCP_DENY_CONFIRM_REQUIRED;
    }
    if (!auth->tool_name || auth->tool_name[0] == '\0' ||
        strcmp(auth->tool_name, "*") == 0 ||
        strcmp(auth->tool_name, expected_tool) != 0) {
        snprintf(err_out, err_cap,
                 "用户确认令牌作用域不匹配（期望 %.16s，实际 %.16s）",
                 expected_tool,
                 (auth->tool_name && auth->tool_name[0]) ? auth->tool_name : "<empty>");
        utf8_trim_incomplete_tail(err_out);
        return MCP_DENY_CONFIRM_MISMATCH;
    }
    if (auth->expires_ms != 0 &&
        (auth->expires_ms < auth->issued_ms || now_ms > auth->expires_ms)) {
        snprintf(err_out, err_cap,
                 "用户确认令牌已过期（now=%lu, exp=%lu）",
                 (unsigned long)now_ms, (unsigned long)auth->expires_ms);
        utf8_trim_incomplete_tail(err_out);
        return MCP_DENY_CONFIRM_EXPIRED;
    }
    err_out[0] = '\0';
    return MCP_AUTH_OK;
}

const mcp_tool_entry_t* mcp_tool_lookup(const char* tool_name) {
    if (!tool_name || tool_name[0] == '\0') return NULL;
    for (size_t i = 0; i < kMcpToolCount; ++i) {
        if (strcmp(kMcpToolTable[i].name, tool_name) == 0) {
            return &kMcpToolTable[i];
        }
    }
    return NULL;
}

size_t mcp_tool_table_count(void) {
    return kMcpToolCount;
}

const mcp_tool_entry_t* mcp_tool_table_entry(size_t idx) {
    if (idx >= kMcpToolCount) return NULL;
    return &kMcpToolTable[idx];
}

const char* mcp_tool_tier_name(mcp_tool_tier_t tier) {
    switch (tier) {
        case TOOL_TIER_AI_AUTO:      return "AI_AUTO";
        case TOOL_TIER_USER_CONFIRM: return "USER_CONFIRM";
        case TOOL_TIER_USER_ONLY:    return "USER_ONLY";
        default:                     return "UNKNOWN";
    }
}

static bool is_minimal_readonly_tool(const char* name) {
    if (!name) return false;
    static const char* const kReadOnly[] = {
        "sensor_read", "sense_read",
        "time_get", "time_read",
        "location_read", "battery_read", "memory_read",
        "weather_get", "status_get", "gallery.show"
    };
    for (size_t i = 0; i < sizeof(kReadOnly) / sizeof(kReadOnly[0]); ++i) {
        if (strcmp(name, kReadOnly[i]) == 0) return true;
    }
    return false;
}

bool mcp_tool_authorize_mode(const char* tool_name,
                             mcp_caller_t caller,
                             uint8_t ai_perm_mode,
                             const mcp_user_auth_t* auth,
                             uint32_t now_ms,
                             int32_t arg_param,
                             mcp_policy_verdict_t* out) {
    if (!tool_name || tool_name[0] == '\0') {
        set_verdict(out, false, TOOL_TIER_USER_ONLY, MCP_DENY_BAD_ARG,
                    "权限拒绝：工具名不能为空");
        return false;
    }

    const mcp_tool_entry_t* entry = mcp_tool_lookup(tool_name);
    if (!entry) {
        char msg[160];
        snprintf(msg, sizeof(msg),
                 "权限拒绝：未知工具 '%.32s' 未在静态白名单登记（默认拒绝）", tool_name);
        set_verdict(out, false, TOOL_TIER_USER_ONLY, MCP_DENY_UNKNOWN_TOOL, msg);
        return false;
    }

    if (caller == MCP_CALLER_AI && ai_perm_mode > MCP_AI_PERM_CREATIVE) {
        set_verdict(out, false, entry->tier, MCP_DENY_BAD_ARG,
                    "权限拒绝：无效的 AI 权限模式");
        return false;
    }

    char err_buf[96] = {0};

    /* 极简模式 (MINIMAL=0)：AI 仅允许只读感知/时间/位置/电量/记忆查询，拒绝一切控制/修改/自编程 */
    if (caller == MCP_CALLER_AI && ai_perm_mode == MCP_AI_PERM_MINIMAL) {
        if (entry->tier == TOOL_TIER_AI_AUTO && is_minimal_readonly_tool(entry->name)) {
            set_verdict(out, true, TOOL_TIER_AI_AUTO, MCP_AUTH_OK, "MINIMAL 只读感知放行");
            return true;
        }
        char msg[160];
        snprintf(msg, sizeof(msg),
                 "MINIMAL 极简模式拦截：工具 '%.24s' 非只读感知工具", entry->name);
        set_verdict(out, false, entry->tier,
                    (entry->tier == TOOL_TIER_USER_ONLY) ? MCP_DENY_USER_ONLY : MCP_DENY_CONFIRM_REQUIRED,
                    msg);
        return false;
    }

    /* 特殊高危参数策略：vibrate_pulse 超过 2000ms 升级按高功耗震动管控 */
    if (strcmp(entry->name, "vibrate_pulse") == 0 && arg_param > MCP_VIBRATE_AI_AUTO_MAX_MS) {
        if (caller == MCP_CALLER_AI) {
            if (ai_perm_mode == MCP_AI_PERM_CREATIVE) {
                set_verdict(out, true, TOOL_TIER_USER_CONFIRM, MCP_AUTH_OK,
                            "CREATIVE 模式放行高功耗长震动");
                return true;
            }
            mcp_policy_code_t ac = validate_user_auth(auth, "vibrate_pulse", now_ms, err_buf, sizeof(err_buf));
            if (ac != MCP_AUTH_OK) {
                char msg[160];
                snprintf(msg, sizeof(msg),
                         "高功耗长震动拦截：%ldms 超过 %dms AI 自动上限，%.64s",
                         (long)arg_param, (int)MCP_VIBRATE_AI_AUTO_MAX_MS, err_buf);
                set_verdict(out, false, TOOL_TIER_USER_CONFIRM,
                            (ac == MCP_DENY_CONFIRM_REQUIRED) ? MCP_DENY_ARG_POLICY : ac, msg);
                return false;
            }
        }
    }

    if (entry->tier == TOOL_TIER_AI_AUTO) {
        set_verdict(out, true, TOOL_TIER_AI_AUTO, MCP_AUTH_OK, "AI_AUTO 放行");
        return true;
    }

    if (entry->tier == TOOL_TIER_USER_ONLY) {
        if (caller != MCP_CALLER_USER_LOCAL) {
            char msg[160];
            snprintf(msg, sizeof(msg),
                     "USER_ONLY 拦截：工具 '%.24s' 仅限用户本地触发，禁止 AI 调用",
                     entry->name);
            set_verdict(out, false, TOOL_TIER_USER_ONLY, MCP_DENY_USER_ONLY, msg);
            return false;
        }
        mcp_policy_code_t ac = validate_user_auth(auth, entry->name, now_ms, err_buf, sizeof(err_buf));
        if (ac != MCP_AUTH_OK) {
            char msg[160];
            snprintf(msg, sizeof(msg), "USER_ONLY 本地确认校验失败('%.24s')：%.72s", entry->name, err_buf);
            set_verdict(out, false, TOOL_TIER_USER_ONLY, ac, msg);
            return false;
        }
        set_verdict(out, true, TOOL_TIER_USER_ONLY, MCP_AUTH_OK, "USER_ONLY 本地显式确认放行");
        return true;
    }

    /* TOOL_TIER_USER_CONFIRM：创造模式 (CREATIVE=2) 对 AI 开放；标准模式需显式确认令牌 */
    if (caller == MCP_CALLER_AI && ai_perm_mode == MCP_AI_PERM_CREATIVE) {
        set_verdict(out, true, TOOL_TIER_USER_CONFIRM, MCP_AUTH_OK,
                    "CREATIVE 模式放行 USER_CONFIRM 工具");
        return true;
    }
    mcp_policy_code_t ac = validate_user_auth(auth, entry->name, now_ms, err_buf, sizeof(err_buf));
    if (ac != MCP_AUTH_OK) {
        char msg[160];
        snprintf(msg, sizeof(msg), "USER_CONFIRM 拦截('%.24s')：%.80s", entry->name, err_buf);
        set_verdict(out, false, TOOL_TIER_USER_CONFIRM, ac, msg);
        return false;
    }

    set_verdict(out, true, TOOL_TIER_USER_CONFIRM, MCP_AUTH_OK, "USER_CONFIRM 用户显式确认令牌放行");
    return true;
}

bool mcp_tool_authorize_with_args(const char* tool_name,
                                  mcp_caller_t caller,
                                  const mcp_user_auth_t* auth,
                                  uint32_t now_ms,
                                  int32_t arg_param,
                                  mcp_policy_verdict_t* out) {
    return mcp_tool_authorize_mode(tool_name, caller, MCP_AI_PERM_STANDARD,
                                   auth, now_ms, arg_param, out);
}

bool mcp_tool_check_mode(const char* tool_name,
                         mcp_caller_t caller,
                         uint8_t ai_perm_mode) {
    mcp_policy_verdict_t v;
    return mcp_tool_authorize_mode(tool_name, caller, ai_perm_mode, NULL, 0, 0, &v);
}

bool mcp_tool_authorize(const char* tool_name,
                        mcp_caller_t caller,
                        const mcp_user_auth_t* auth,
                        uint32_t now_ms,
                        mcp_policy_verdict_t* out) {
    return mcp_tool_authorize_mode(tool_name, caller, MCP_AI_PERM_STANDARD,
                                   auth, now_ms, 0, out);
}

/* ── DSL / Rule 静态映射辅助 ─────────────────────────────────────────────── */
static const char* map_dsl_op_to_mcp_tool(const char* op, uint8_t ai_perm_mode) {
    if (!op || op[0] == '\0') return NULL;
    if (strcmp(op, "usb_msc") == 0)        return "usb_msc_toggle";
    if (strcmp(op, "reboot") == 0 ||
        strcmp(op, "poweroff") == 0 ||
        strcmp(op, "deep_sleep") == 0)     return "device_reboot";
    if (strcmp(op, "wifi_set") == 0 ||
        strcmp(op, "net_config") == 0)     return "net_wifi_config";
    if (strcmp(op, "bt_pair") == 0 ||
        strcmp(op, "ble_bond_clear") == 0) return "bt_pair_config";
    if (strcmp(op, "pin_set") == 0 ||
        strcmp(op, "pin_clear") == 0)      return "pin_lock_config";
    if (strcmp(op, "memory_clear") == 0 ||
        strcmp(op, "privacy_write") == 0)  return "privacy_config_write";
    if (strcmp(op, "skill_delete") == 0)   return "skill_uninstall";
    if (strcmp(op, "ota_rollback") == 0)   return "ota_switch";
    if (strcmp(op, "outbound_send") == 0)  return "outbound_share";
    if (strcmp(op, "vibrate") == 0 || strcmp(op, "beep") == 0) {
        return "vibrate_pulse";
    }
    if (ai_perm_mode == MCP_AI_PERM_MINIMAL) {
        if (strcmp(op, "led_set") == 0 || strcmp(op, "led_flash") == 0 ||
            strcmp(op, "led_pulse") == 0) {
            return "led_fx";
        }
        if (strcmp(op, "backlight") == 0)  return "backlight_set";
        if (strcmp(op, "cv_text") == 0 || strcmp(op, "cv_val") == 0 ||
            strcmp(op, "cv_color") == 0)  return "canvas_draw";
    }
    /* 若直接写了权限表里的工具名（如 usb_msc_toggle / display_brightness / haptic_pattern 等） */
    const mcp_tool_entry_t* e = mcp_tool_lookup(op);
    if (e && (ai_perm_mode == MCP_AI_PERM_MINIMAL || e->tier != TOOL_TIER_AI_AUTO)) {
        return e->name;
    }
    return NULL;
}

static bool authorize_tool_for_linter(const char* tool_name,
                                      uint8_t ai_perm_mode,
                                      const mcp_user_auth_t* auth,
                                      uint32_t now_ms,
                                      int32_t arg_param,
                                      char* err_out,
                                      size_t err_cap) {
    mcp_policy_verdict_t v;
    if (!mcp_tool_authorize_mode(tool_name, MCP_CALLER_AI, ai_perm_mode,
                                 auth, now_ms, arg_param, &v)) {
        if (err_out && err_cap > 0) {
            snprintf(err_out, err_cap, "MCP 权限边界拒绝：%s", v.reason);
            utf8_trim_incomplete_tail(err_out);
        }
        return false;
    }
    return true;
}

static bool check_dsl_obj_item(JsonObjectConst obj,
                               const char* verb_key,
                               uint8_t ai_perm_mode,
                               const mcp_user_auth_t* auth,
                               uint32_t now_ms,
                               char* err_out,
                               size_t err_cap) {
    const char* op = obj[verb_key] | "";
    if (op[0] == '\0') return true;

    /* 1. 显式 mcp_call / tool_call 节点 */
    if (strcmp(op, "mcp_call") == 0 || strcmp(op, "tool_call") == 0) {
        const char* tname = obj["tool"] | (obj["name"] | "");
        int32_t ms = obj["ms"] | 0;
        return authorize_tool_for_linter(tname, ai_perm_mode, auth, now_ms, ms, err_out, err_cap);
    }

    /* 2. app_invoke 节点在编译期也必须过 MCP 权限分级 */
    if (strcmp(op, "app_invoke") == 0) {
        const char* app = obj["app"] | "";
        const char* act = obj["action"] | "";
        if (app[0] != '\0' && act[0] != '\0') {
            mcp_policy_verdict_t v;
            if (!mcp_tool_check_app_invoke_mode(app, act, MCP_CALLER_AI, ai_perm_mode,
                                                auth, now_ms, &v)) {
                if (err_out && err_cap > 0) {
                    snprintf(err_out, err_cap, "MCP 权限边界拒绝：%s", v.reason);
                    utf8_trim_incomplete_tail(err_out);
                }
                return false;
            }
        }
        return true;
    }

    /* 3. 映射已知敏感/受限动词 */
    const char* mapped = map_dsl_op_to_mcp_tool(op, ai_perm_mode);
    if (mapped) {
        int32_t ms = obj["ms"] | (obj["dur"] | 0);
        return authorize_tool_for_linter(mapped, ai_perm_mode, auth, now_ms, ms, err_out, err_cap);
    }
    return true;
}

bool mcp_tool_check_dsl_json_mode(const char* json_text,
                                  uint8_t ai_perm_mode,
                                  const mcp_user_auth_t* auth,
                                  uint32_t now_ms,
                                  char* err_out,
                                  size_t err_cap) {
    if (err_out && err_cap > 0) err_out[0] = '\0';
    if (!json_text || json_text[0] == '\0') return true;

    JsonDocument doc;
    if (deserializeJson(doc, json_text) || !doc.is<JsonObject>()) {
        return true; /* 语法校验交由 build_payload */
    }

    /* 1. 顶层显式声明了 tool / mcp_tool */
    const char* top_tool = doc["mcp_tool"] | (doc["tool"] | "");
    if (top_tool[0] != '\0') {
        int32_t arg_ms = doc["ms"] | 0;
        if (!authorize_tool_for_linter(top_tool, ai_perm_mode, auth, now_ms,
                                       arg_ms, err_out, err_cap)) {
            return false;
        }
    }

    /* 2. 顶层 tools[] 声明列表 */
    if (doc["tools"].is<JsonArray>()) {
        for (JsonVariant v : doc["tools"].as<JsonArray>()) {
            const char* tname = NULL;
            int32_t arg_ms = 0;
            if (v.is<const char*>()) {
                tname = v.as<const char*>();
            } else if (v.is<JsonObject>()) {
                JsonObjectConst o = v.as<JsonObjectConst>();
                tname = o["tool"] | (o["name"] | "");
                arg_ms = o["ms"] | 0;
            }
            if (tname && !authorize_tool_for_linter(tname, ai_perm_mode, auth, now_ms,
                                                    arg_ms, err_out, err_cap)) {
                return false;
            }
        }
    }

    /* 3. DSL code[] 指令扫描 */
    if (doc["code"].is<JsonArray>()) {
        for (JsonVariant v : doc["code"].as<JsonArray>()) {
            if (!v.is<JsonObject>()) continue;
            if (!check_dsl_obj_item(v.as<JsonObjectConst>(), "op", ai_perm_mode,
                                    auth, now_ms, err_out, err_cap)) {
                return false;
            }
        }
    }

    /* 4. Rule rules[].then[] 动作扫描 */
    if (doc["rules"].is<JsonArray>()) {
        for (JsonVariant r : doc["rules"].as<JsonArray>()) {
            if (!r["then"].is<JsonArray>()) continue;
            for (JsonVariant act : r["then"].as<JsonArray>()) {
                if (!act.is<JsonObject>()) continue;
                if (!check_dsl_obj_item(act.as<JsonObjectConst>(), "do", ai_perm_mode,
                                        auth, now_ms, err_out, err_cap)) {
                    return false;
                }
            }
        }
    }

    return true;
}

bool mcp_tool_check_dsl_json(const char* json_text,
                             const mcp_user_auth_t* auth,
                             uint32_t now_ms,
                             char* err_out,
                             size_t err_cap) {
    return mcp_tool_check_dsl_json_mode(json_text, MCP_AI_PERM_STANDARD,
                                        auth, now_ms, err_out, err_cap);
}

bool mcp_tool_check_app_invoke_mode(const char* app,
                                    const char* action,
                                    mcp_caller_t caller,
                                    uint8_t ai_perm_mode,
                                    const mcp_user_auth_t* auth,
                                    uint32_t now_ms,
                                    mcp_policy_verdict_t* out) {
    if (!app || !app[0] || !action || !action[0]) {
        set_verdict(out, false, TOOL_TIER_USER_ONLY, MCP_DENY_BAD_ARG,
                    "权限拒绝：app 或 action 不能为空");
        return false;
    }
    char full_name[64];
    snprintf(full_name, sizeof(full_name), "%.28s.%.28s", app, action);
    return mcp_tool_authorize_mode(full_name, caller, ai_perm_mode,
                                   auth, now_ms, 0, out);
}

bool mcp_tool_check_app_invoke(const char* app,
                               const char* action,
                               mcp_caller_t caller,
                               const mcp_user_auth_t* auth,
                               uint32_t now_ms,
                               mcp_policy_verdict_t* out) {
    return mcp_tool_check_app_invoke_mode(app, action, caller, MCP_AI_PERM_STANDARD,
                                          auth, now_ms, out);
}
