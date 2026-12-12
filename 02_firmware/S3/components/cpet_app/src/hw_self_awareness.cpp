/**
 * @file hw_self_awareness.cpp
 * @brief 真实硬件自我认知实现（rev A3 拓扑知识、实时体感快照与硬件幻觉 Linter）
 */

#include "hw_self_awareness.h"
#include "mcp_tool_policy.h"
#include "utf8_safe.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

static const char kBodySchema[] =
    "【身体构造与硬件拓扑（rev A3 只读认知，非裸操作接口）】\n"
    "1. 双脑协同：主脑 ESP32-S3R8（8MB OPI PSRAM + 32MB Flash，负责 UI/AI/沙箱/语音采样/TF 卡/USB OTG）"
    " + 协处理器 ESP32-PICO-MINI-02（经 40MHz HSPI 互联，负责传感器轮询、GNSS、经典蓝牙 A2DP 发射与 BLE HID）。\n"
    "2. 视觉与显示：正面是一块 2.06 英寸 410x502 CO5300 QSPI AMOLED 屏幕，覆 FT3168 电容触摸（TP_I2C 0x38，TCA9534.P4 为 TP_INT 低有效中断）。"
    "机身无内置摄像头，但可通过 Type-C OTG（由 PICO IO7 开启 MT3608L 5V 升压，与电池充电互斥）外接 USB UVC 内窥镜作为可插拔的眼睛。\n"
    "3. 听觉与发声（关键事实）：机身有 2 颗硅麦（经 ES7210 ADC，TP_I2C 0x40，I2S LRCK=MCLK/256），"
    "但**没有任何本地扬声器，也没有任何蜂鸣器（0 喇叭 / 0 蜂鸣器）**！"
    "我发出的一切声音和音乐都只通过 PICO 的蓝牙 A2DP Source 私密传给“人”的蓝牙耳机（或外接 USB OTG 声卡），只有戴耳机的人能听见。\n"
    "4. 触觉与灯光：PMIC TG28-ESP（TP_I2C 0x34）的 DLDO1 驱动 1 颗扁平震动马达（唯一机身物理反馈，用 vibrate(ms) 控制；"
    "历史遗留的 beep 指令在硬件上仅转调 vibrate 并完全忽略频率参数，无法变调弹曲子）；"
    "ALDO3 驱动 1 颗 WS2812 彩灯（led_set/led_flash/led_pulse），BLDO1 驱动 4 颗状态指示灯。\n"
    "5. 感官与按键：PICO 侧 DPS_I2C（GPIO21/22）挂载 QMI8658A 六轴 IMU(0x6B)、QMC5883P 三轴磁力计(0x2C)、"
    "DPS368 气压计(0x76)、SHT40 温湿度计(0x44)，UART 接 ATGM336H 北斗/GPS；"
    "S3 侧 TCA9534(0x20) P0..P3 接 KEY1..KEY4 四颗物理按键（P5 低电平使能 PICO 电源域）。\n"
    "6. 安全边界：以上引脚、I2C 地址与电源树属于我对自己身体的常识理解，我只能通过沙箱受控动词调用外设，绝不直接读写裸 GPIO、I2C 或 PMIC 寄存器。";

const char* hw_self_awareness_body_schema(void) {
    return kBodySchema;
}

size_t hw_self_awareness_format_live(const hw_live_snapshot_t* snap, char* out, size_t cap) {
    if (!snap) {
        if (out && cap > 0) out[0] = '\0';
        return 0;
    }
    const char* chg_str  = snap->charging ? "充电中" : "电池供电";
    const char* move_str = snap->is_moving ? "运动/晃动中" : "静置";
    const char* a2dp_str = snap->a2dp_connected ? "蓝牙耳机已连(可私密发声)" : "蓝牙耳机未连(当前静音，仅屏幕/震动/彩灯可表达)";
    const char* sd_str   = snap->sd_mounted ? "TF卡就绪" : "无TF卡";
    const char* uvc_str  = snap->uvc_attached ? "UVC内窥镜已插(可看画面)" : "未接摄像头";
    const char* app_str  = (snap->active_app[0] != '\0') ? snap->active_app : "无";

    int n = snprintf(out, cap,
                     "【当前体感】电量%u%%(%s) | 温度%.1f°C 湿度%.0f%% 气压%.0fhPa | 今日%u步(%s) | %s | %s | %s | 运行应用:%s",
                     (unsigned)snap->battery_pct, chg_str,
                     (double)snap->temp_c, (double)snap->humidity_pct, (double)snap->pressure_hpa,
                     (unsigned)snap->steps, move_str,
                     a2dp_str, sd_str, uvc_str, app_str);
    if (n < 0) {
        if (out && cap > 0) out[0] = '\0';
        return 0;
    }
    return cpet_utf8_sanitize_inplace(out, true);
}

/* 检查 JSON 文本中是否出现了企图直接操控底层总线的禁用词 */
static const char* find_forbidden_raw_hw_op(const char* text) {
    static const char* const kForbidden[] = {
        "\"gpio_write\"", "\"gpio_set\"", "\"i2c_write\"", "\"i2c_cmd\"",
        "\"reg_write\"",  "\"pmic_write\"", "\"tca9534_write\"", "\"spi_xfer\""
    };
    for (size_t i = 0; i < sizeof(kForbidden) / sizeof(kForbidden[0]); i++) {
        if (strstr(text, kForbidden[i]) != NULL) {
            return kForbidden[i];
        }
    }
    return NULL;
}

bool hw_linter_check_dsl_mode(const char* json_text, uint8_t ai_perm_mode, char* err_out, size_t err_cap) {
    if (err_out && err_cap > 0) err_out[0] = '\0';
    if (!json_text || json_text[0] == '\0') return true;

    /* 1. 拦截裸 GPIO / I2C / 寄存器写操作 */
    const char* raw_op = find_forbidden_raw_hw_op(json_text);
    if (raw_op != NULL) {
        if (err_out && err_cap > 0) {
            snprintf(err_out, err_cap,
                     "硬件边界拒绝：不可调用裸底层接口 %s（引脚与总线仅作为只读知识暴露，请改用受控动词如 led_set/vibrate/sensor）",
                     raw_op);
            utf8_trim_incomplete_tail(err_out);
        }
        return false;
    }

    /* 1.5 编译期锁死 MCP 工具权限边界（按 ai_perm_mode 三档鉴权） */
    if (!mcp_tool_check_dsl_json_mode(json_text, ai_perm_mode, NULL, 0, err_out, err_cap)) {
        return false;
    }

    /* 2. 解析 JSON，检查是否存在“用不同非零频率的 beep 企图在不存在的蜂鸣器上弹奏旋律”的硬件幻觉 */
    JsonDocument doc;
    if (deserializeJson(doc, json_text) || !doc.is<JsonObject>()) {
        return true; /* 语法错误交由下游 build_payload 处理 */
    }

    int beep_count = 0;
    int first_nonzero_freq = -1;
    bool multi_freq_melody = false;

    /* 检查 DSL 的 code 数组 */
    if (doc["code"].is<JsonArray>()) {
        JsonArray code = doc["code"].as<JsonArray>();
        for (JsonVariant v : code) {
            if (!v.is<JsonObject>()) continue;
            const char* op = v["op"] | "";
            if (strcmp(op, "beep") == 0) {
                beep_count++;
                int freq = v["freq"] | (v["freq_hz"] | 0);
                if (freq > 0) {
                    if (first_nonzero_freq < 0) {
                        first_nonzero_freq = freq;
                    } else if (freq != first_nonzero_freq) {
                        multi_freq_melody = true;
                    }
                }
            }
        }
    }

    /* 检查 Rule 的 rules[].then 数组 */
    if (doc["rules"].is<JsonArray>()) {
        JsonArray rules = doc["rules"].as<JsonArray>();
        for (JsonVariant r : rules) {
            if (!r["then"].is<JsonArray>()) continue;
            for (JsonVariant act : r["then"].as<JsonArray>()) {
                const char* do_name = act["do"] | "";
                if (strcmp(do_name, "beep") == 0) {
                    beep_count++;
                    int freq = act["freq_hz"] | (act["freq"] | 0);
                    if (freq > 0) {
                        if (first_nonzero_freq < 0) {
                            first_nonzero_freq = freq;
                        } else if (freq != first_nonzero_freq) {
                            multi_freq_melody = true;
                        }
                    }
                }
            }
        }
    }

    if (multi_freq_melody && beep_count >= 2) {
        if (err_out && err_cap > 0) {
            snprintf(err_out, err_cap,
                     "硬件真实性拒绝：本机没有蜂鸣器也没有扬声器，beep 仅兼容触发震动马达且忽略 freq，无法变调弹奏旋律；触觉节奏请用 vibrate(ms)+wait(ms)，放音乐请用 mp3_ctrl");
            utf8_trim_incomplete_tail(err_out);
        }
        return false;
    }

    return hw_linter_check_canvas_layout(json_text, err_out, err_cap);
}

bool hw_linter_check_dsl(const char* json_text, char* err_out, size_t err_cap) {
    return hw_linter_check_dsl_mode(json_text, 1u, err_out, err_cap);
}

bool hw_linter_check_canvas_layout(const char* json_text, char* err_out, size_t err_cap) {
    if (err_out && err_cap > 0) err_out[0] = '\0';
    if (!json_text || json_text[0] == '\0') return true;

    JsonDocument doc;
    if (deserializeJson(doc, json_text) || !doc.is<JsonObject>()) {
        return true;
    }

    static constexpr int32_t SAFE_W = 362;
    static constexpr int32_t SAFE_H = 310;
    static constexpr int MAX_BOXES = 16;
    struct Box { char id[20]; int32_t x1, y1, x2, y2; };
    Box boxes[MAX_BOXES];
    int nbox = 0;

    auto is_bg_layer = [](JsonObjectConst o) -> bool {
        const char* kind = o["type"] | (o["role"] | (o["layer"] | ""));
        if (strcmp(kind, "orb") == 0 || strcmp(kind, "bg") == 0 ||
            strcmp(kind, "background") == 0 || strcmp(kind, "card") == 0 ||
            strcmp(kind, "backdrop") == 0) {
            return true;
        }
        if (o["bg"].is<bool>() && o["bg"].as<bool>()) return true;
        return false;
    };

    auto push_box = [&](JsonObjectConst o, int idx, bool allow_bounds_err) -> bool {
        if (is_bg_layer(o)) return true;
        const bool has_rel = !o["rx"].isNull() || !o["ry"].isNull() ||
                             !o["rw"].isNull() || !o["rh"].isNull();
        const bool has_abs = !o["x"].isNull() || !o["y"].isNull() ||
                             !o["w"].isNull() || !o["h"].isNull();
        if (!has_rel && !has_abs) return true;

        char bid[20];
        if (o["id"].is<const char*>()) {
            cpet_utf8_safe_copy(bid, sizeof(bid), o["id"].as<const char*>());
        } else if (o["id"].is<int>()) {
            snprintf(bid, sizeof(bid), "%d", o["id"].as<int>());
        } else {
            snprintf(bid, sizeof(bid), "%d", idx);
        }

        int32_t x1 = 0, y1 = 0, x2 = 0, y2 = 0;
        if (has_rel) {
            int32_t rx = o["rx"] | 50;
            int32_t ry = o["ry"] | 50;
            int32_t rw = o["rw"] | 40;
            int32_t rh = o["rh"] | 20;
            if (rw >= 95 && rh >= 95) return true; /* 全画布背景卡片 */
            int32_t pw = (SAFE_W * rw + 50) / 100;
            int32_t ph = (SAFE_H * rh + 50) / 100;
            int32_t ax = (SAFE_W * rx + 50) / 100;
            int32_t ay = (SAFE_H * ry + 50) / 100;
            const char* align = o["align"] | "center";
            if (strcmp(align, "top_left") == 0) {
                x1 = ax; y1 = ay;
            } else if (strcmp(align, "top_mid") == 0) {
                x1 = ax - pw / 2; y1 = ay;
            } else if (strcmp(align, "bottom_mid") == 0) {
                x1 = ax - pw / 2; y1 = ay - ph;
            } else {
                x1 = ax - pw / 2; y1 = ay - ph / 2;
            }
            x2 = x1 + pw;
            y2 = y1 + ph;
            if (allow_bounds_err && (rx < 0 || ry < 0 || rw <= 0 || rh <= 0 ||
                                     x1 < 0 || y1 < 0 || x2 > SAFE_W || y2 > SAFE_H)) {
                if (err_out && err_cap > 0) {
                    snprintf(err_out, err_cap,
                             "canvas 越界: id=%s 超出安全区(%dx%d)",
                             bid, (int)SAFE_W, (int)SAFE_H);
                    utf8_trim_incomplete_tail(err_out);
                }
                return false;
            }
        } else {
            int32_t x = o["x"] | 0;
            int32_t y = o["y"] | 0;
            int32_t w = o["w"] | 0;
            int32_t h = o["h"] | 0;
            if (w >= 340 && h >= 290) return true; /* 全画布背景卡片 */
            x1 = x; y1 = y; x2 = x + w; y2 = y + h;
            if (allow_bounds_err && (x < 0 || y < 0 || w <= 0 || h <= 0 ||
                                     x2 > SAFE_W || y2 > SAFE_H)) {
                if (err_out && err_cap > 0) {
                    snprintf(err_out, err_cap,
                             "canvas 越界: id=%s 超出安全区(%dx%d)",
                             bid, (int)SAFE_W, (int)SAFE_H);
                    utf8_trim_incomplete_tail(err_out);
                }
                return false;
            }
        }
        if (nbox < MAX_BOXES) {
            snprintf(boxes[nbox].id, sizeof(boxes[nbox].id), "%s", bid);
            boxes[nbox].x1 = x1; boxes[nbox].y1 = y1;
            boxes[nbox].x2 = x2; boxes[nbox].y2 = y2;
            nbox++;
        }
        return true;
    };

    if (doc["canvas"].is<JsonArray>()) {
        int idx = 0;
        for (JsonVariant v : doc["canvas"].as<JsonArray>()) {
            if (v.is<JsonObject>()) {
                if (!push_box(v.as<JsonObjectConst>(), idx, true)) return false;
            }
            idx++;
        }
    }
    if (doc["code"].is<JsonArray>()) {
        int idx = 0;
        for (JsonVariant v : doc["code"].as<JsonArray>()) {
            if (v.is<JsonObject>()) {
                JsonObjectConst o = v.as<JsonObjectConst>();
                const char* op = o["op"] | "";
                if (strncmp(op, "cv_", 3) == 0 || strcmp(op, "canvas") == 0) {
                    if (!push_box(o, idx, true)) return false;
                }
            }
            idx++;
        }
    }

    for (int i = 0; i < nbox; ++i) {
        for (int j = i + 1; j < nbox; ++j) {
            if (boxes[i].x1 < boxes[j].x2 && boxes[i].x2 > boxes[j].x1 &&
                boxes[i].y1 < boxes[j].y2 && boxes[i].y2 > boxes[j].y1) {
                if (err_out && err_cap > 0) {
                    snprintf(err_out, err_cap,
                             "canvas 重叠: id=%s 与 id=%s 重叠(请分入上/中/下三区且留间距)",
                             boxes[i].id, boxes[j].id);
                    utf8_trim_incomplete_tail(err_out);
                }
                return false;
            }
        }
    }
    return true;
}
