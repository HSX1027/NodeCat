/**
 * @file io_engine.cpp
 * @brief v1 软硬件映射引擎实现 (纯逻辑, 可宿主机单元测试)
 */
#include "io_engine.h"
/* 🔴 v0.8.66：**必须 include 才能把名表与枚举钉在一起。**
 *
 * 这个文件里有 5 张"名字 -> 枚举值"的表（传感器 / 页面 / 表情 / 播放 / 手势），
 * 而它们对应的枚举（`SensorId` / `UiPage` / `Face` / `Mp3Cmd`）**定义在
 * `hardware_hal.h`**。先前本文件没有 include 它，于是：
 *   · 表里的下标**无法**在编译期与枚举对照；
 *   · `SENSOR_NAMES` 上方那句"顺序必须与 SensorId 枚举严格一致"
 *     只是**注释**，没有任何东西守着它 ——
 *     而它自己下一行就写着"错位会让温度读到气压，而且**不会报错**"。
 *
 * ⇒ 补上 include，并在表后面用 static_assert 把每一张都钉死。
 *    代价只是让 `io_engine.cpp` 依赖 HAL 头文件（同目录、同组件，无新耦合）。 */
#include "hardware_hal.h"
#include <string.h>
#include <stdio.h>

/* v0.9.1: for EXT_RAM_BSS_ATTR (places a static object in PSRAM).
 * The macro expands to nothing when PSRAM is disabled, so this stays portable. */
#include "esp_attr.h"

/* ---------------- 名字表 (与 hardware_hal.h 枚举一一对应) ----------------
 *
 * ⚠️ 顺序即 `ActionCode` 的编号（`find_str` 的下标被直接当成动作码）。
 *    MIG(ML-0273) 追加的 hid_* 放在**末尾**，于是既有动作编号**完全不变**，
 *    已装好的规则程序不受影响 —— 与 `SensorId` 的追加约定一致。 */
static const char* const ACTION_NAMES[] = {
    "led_set", "led_flash", "led_pulse", "beep",
    "ui_page", "ui_face", "ui_text",
    "a2dp_mute", "a2dp_volume", "mp3_control",
    "backlight", "timer_set", "system",
    /* MIG(ML-0273)：只加自终止的两个 HID 动作（见 hardware_hal.h 的说明） */
    "hid_click", "hid_move"
};
static const char* const TRIGGER_NAMES[] = {
    "key_press", "touch_gesture", "sensor_threshold", "timer", "system_event"
};
static const char* const KEYMODE_NAMES[] = {"single", "long", "double", "combo"};
static const char* const CMP_NAMES[] = {"gt", "lt", "gte", "lte", "eq"};
/* 规则引擎能引用的传感器名 -> SensorId 的映射表。
 *
 * 🔴 **顺序必须与 `SensorId` 枚举严格一致**：本表的下标就是赋给
 *    `out.sensor = (SensorId)si` 的值，错位会让"温度"读到"气压"，
 *    而且**不会报错** —— 规则照常触发，只是判据完全错误。
 * 🔴 v0.8.66：**这句话以前只是注释，现在有 static_assert 守着**（见本文件表后的断言块）。
 *    我当时实测过：把 `SensorId::PRESSURE` 与 `TEMPERATURE` 对调，编译立刻失败并指名道姓。
 *
 *
 * MIG(ML-0272)：此前这张表只有 **6** 项，而 `SensorId` 有 **15** 项、
 * `hal_bridge.cpp` 也**全部实现**了。于是规则模式（rules）下，AI 写的
 * gyro_x / accel_z / touch_x 等一一被判为"未知传感器"而拒绝 ——
 * 而 DSL 提示词**一直在告诉模型这 15 个都可用**。
 * 两个契约互相矛盾，受害的是 AI 自编程：它按提示词写，却被入口拒掉。
 *
 * 追加在**末尾**（与枚举里"追加项排在末尾"的约定一致），
 * 于是既有名字的编号**完全不变** —— 已经装好的规则程序不受影响。 */
static const char* const SENSOR_NAMES[] = {
    /* 以下 6 项的编号与 v0.8.x 完全相同，不可调整 */
    "temperature", "pressure", "humidity", "imu_shake", "battery", "steps",
    /* MIG(ML-0272) 追加：与 SensorId 的追加段一一对应 */
    "gyro_x", "gyro_y", "gyro_z",
    "accel_x", "accel_y", "accel_z",
    "touch_x", "touch_y", "touch_down"
};
/* 表长由数组本身推出，**不写字面量** —— 原来调用点写的是 `find_str(SENSOR_NAMES, 6, s)`，
 * 扩容时漏改那一处就会"表里有名字但永远找不到"，而且完全静默。 */
static constexpr int SENSOR_NAMES_N = (int)(sizeof(SENSOR_NAMES) / sizeof(SENSOR_NAMES[0]));

static const char* const KEY_NAMES[] = {"KEY1", "KEY2", "KEY3", "KEY4"};
static const char* const PAGE_NAMES[] = {"home", "watch", "env", "album", "mp3", "face"};
static const char* const FACE_NAMES[] = {"happy", "sad", "tired", "angry", "sleep", "idle"};
static const char* const MP3_NAMES[] = {"stop", "play", "pause", "next", "prev"};
static const char* const GESTURE_NAMES[] = {"tap", "swipe", "long_press"};
static const char* const SYS_EVENT_NAMES[] = {"boot", "sleep", "wake", "charge_start", "charge_stop", "low_battery"};

/* MIG(ML-0277)：`SystemEventCode` 与 `SYS_EVENT_NAMES` 的**编号必须一致**
 * （names[i] 的编号 = i+1）。这条 static_assert 在**编译期**就把它钉死 ——
 * 以后谁调整了名字顺序却忘了改枚举（或反之），编译直接失败，
 * 而不是等到"插上电触发了 wake 规则"才发现。 */
static_assert((int)IoRuleEngine::SYS_EV_BOOT         == 1, "SYS_EV_BOOT 必须是 1");
static_assert((int)IoRuleEngine::SYS_EV_SLEEP        == 2, "SYS_EV_SLEEP 必须是 2");
static_assert((int)IoRuleEngine::SYS_EV_WAKE         == 3, "SYS_EV_WAKE 必须是 3");
static_assert((int)IoRuleEngine::SYS_EV_CHARGE_START == 4, "SYS_EV_CHARGE_START 必须是 4");
static_assert((int)IoRuleEngine::SYS_EV_CHARGE_STOP  == 5, "SYS_EV_CHARGE_STOP 必须是 5");
static_assert((int)IoRuleEngine::SYS_EV_LOW_BATTERY  == 6, "SYS_EV_LOW_BATTERY 必须是 6");
static_assert((int)(sizeof(SYS_EVENT_NAMES) / sizeof(SYS_EVENT_NAMES[0])) == 6,
              "SYS_EVENT_NAMES 必须恰好 6 项（与 SystemEventCode 对应）");
/* ══════════════════════════════════════════════════════════════════════════
 * 🔴 v0.8.66：**把每一张名表与它对应的枚举在编译期钉死。**
 *
 * 为什么必须这么做，而不是靠注释或靠测试：
 *   · 这些表的下标**就是**发给 HAL 的枚举值（`out.sensor = (SensorId)si`），
 *     写错一位不会报错 —— 读"温度"会拿到"气压"，规则照常触发、判据完全错误；
 *   · 一个**宿主测试**确实逐项对照过（`test_sensor_contract.cpp`），
 *     但它只在跑测试时守；**固件构建时没有东西守着**；
 *   · 而这一整类缺陷（"注释承诺了、代码没做"）本项目已经连出四例。
 *
 * ⚠️ **这些断言证明什么、不证明什么（边界是实测出来的，不要高估它们）：**
 *
 *   ✅ **能抓**：枚举被**重新编号**而名表没跟着改。
 *      例如有人把 `SensorId::TOUCH_X` 插到 `ACCEL_Z` 前面 —— 编译立刻失败。
 *      （我把两处枚举值对调实测过，确实会红。）
 *   ❌ **抓不到**：名表**内容被调换**，例如把 `"temperature"` 与 `"pressure"`
 *      互换。`static_assert` 看不见字符串字面量的内容，所以这种改动
 *      **编译照过**。我实测确认了这一点 —— 一开始我以为它能抓，**是错的**。
 *
 *   内容的守卫在 **T15**（`test_sensor_contract.cpp`）：它把
 *   `IoRuleEngine::sensor_names()[i]` 与一张 `{SensorId, "名字"}` 的期望表
 *   逐项对照，**内容与顺序都验**。
 *
 *   ⇒ 两者**合起来**才完整：编译期挡住"改枚举忘了改名表"，
 *     测试期挡住"改了内容"。缺一个都会留下一条静默的错位路径。
 * ══════════════════════════════════════════════════════════════════════════ */
static_assert((int)SensorId::TEMPERATURE ==  0, "SENSOR_NAMES[0] 必须是 temperature");
static_assert((int)SensorId::PRESSURE    ==  1, "SENSOR_NAMES[1] 必须是 pressure");
static_assert((int)SensorId::HUMIDITY    ==  2, "SENSOR_NAMES[2] 必须是 humidity");
static_assert((int)SensorId::IMU_SHAKE   ==  3, "SENSOR_NAMES[3] 必须是 imu_shake");
static_assert((int)SensorId::BATTERY     ==  4, "SENSOR_NAMES[4] 必须是 battery");
static_assert((int)SensorId::STEPS       ==  5, "SENSOR_NAMES[5] 必须是 steps");
static_assert((int)SensorId::GYRO_X      ==  6, "SENSOR_NAMES[6] 必须是 gyro_x");
static_assert((int)SensorId::GYRO_Y      ==  7, "SENSOR_NAMES[7] 必须是 gyro_y");
static_assert((int)SensorId::GYRO_Z      ==  8, "SENSOR_NAMES[8] 必须是 gyro_z");
static_assert((int)SensorId::ACCEL_X     ==  9, "SENSOR_NAMES[9] 必须是 accel_x");
static_assert((int)SensorId::ACCEL_Y     == 10, "SENSOR_NAMES[10] 必须是 accel_y");
static_assert((int)SensorId::ACCEL_Z     == 11, "SENSOR_NAMES[11] 必须是 accel_z");
static_assert((int)SensorId::TOUCH_X     == 12, "SENSOR_NAMES[12] 必须是 touch_x");
static_assert((int)SensorId::TOUCH_Y     == 13, "SENSOR_NAMES[13] 必须是 touch_y");
static_assert((int)SensorId::TOUCH_DOWN  == 14, "SENSOR_NAMES[14] 必须是 touch_down");
static_assert(SENSOR_NAMES_N == 15, "SENSOR_NAMES 必须恰好 15 项（与 SensorId 对应）");

/* 页面 / 表情 / 播放：三张表的下标分别发给 `UiPage` / `Face` / `Mp3Cmd`。 */
static_assert((int)UiPage::HOME  == 0, "PAGE_NAMES[0] 必须是 home");
static_assert((int)UiPage::WATCH == 1, "PAGE_NAMES[1] 必须是 watch");
static_assert((int)UiPage::ENV   == 2, "PAGE_NAMES[2] 必须是 env");
static_assert((int)UiPage::ALBUM == 3, "PAGE_NAMES[3] 必须是 album");
static_assert((int)UiPage::MP3   == 4, "PAGE_NAMES[4] 必须是 mp3");
static_assert((int)UiPage::FACE  == 5, "PAGE_NAMES[5] 必须是 face");
static_assert((int)(sizeof(PAGE_NAMES) / sizeof(PAGE_NAMES[0])) == 6, "PAGE_NAMES 必须恰好 6 项");

static_assert((int)Face::HAPPY == 0, "FACE_NAMES[0] 必须是 happy");
static_assert((int)Face::SAD   == 1, "FACE_NAMES[1] 必须是 sad");
static_assert((int)Face::TIRED == 2, "FACE_NAMES[2] 必须是 tired");
static_assert((int)Face::ANGRY == 3, "FACE_NAMES[3] 必须是 angry");
static_assert((int)Face::SLEEP == 4, "FACE_NAMES[4] 必须是 sleep");
static_assert((int)Face::IDLE  == 5, "FACE_NAMES[5] 必须是 idle");
static_assert((int)(sizeof(FACE_NAMES) / sizeof(FACE_NAMES[0])) == 6, "FACE_NAMES 必须恰好 6 项");

static_assert((int)Mp3Cmd::STOP  == 0, "MP3_NAMES[0] 必须是 stop");
static_assert((int)Mp3Cmd::PLAY  == 1, "MP3_NAMES[1] 必须是 play");
static_assert((int)Mp3Cmd::PAUSE == 2, "MP3_NAMES[2] 必须是 pause");
static_assert((int)Mp3Cmd::NEXT  == 3, "MP3_NAMES[3] 必须是 next");
static_assert((int)Mp3Cmd::PREV  == 4, "MP3_NAMES[4] 必须是 prev");
static_assert((int)(sizeof(MP3_NAMES) / sizeof(MP3_NAMES[0])) == 5, "MP3_NAMES 必须恰好 5 项");

/* 键位 / 比较 / 手势：这三个枚举就在 `io_engine.h` 里，且都是 0 基、顺序即编号。 */
static_assert((int)IoRuleEngine::KeyMode::SINGLE == 0 && (int)IoRuleEngine::KeyMode::LONG == 1 &&
              (int)IoRuleEngine::KeyMode::DOUBLE == 2 && (int)IoRuleEngine::KeyMode::COMBO == 3,
              "KEYMODE_NAMES 的顺序必须与 IoRuleEngine::KeyMode 一致");
static_assert((int)(sizeof(KEYMODE_NAMES) / sizeof(KEYMODE_NAMES[0])) == 4, "KEYMODE_NAMES 必须恰好 4 项");
static_assert((int)IoRuleEngine::CmpOp::GT == 0 && (int)IoRuleEngine::CmpOp::LT == 1 && (int)IoRuleEngine::CmpOp::GTE == 2 &&
              (int)IoRuleEngine::CmpOp::LTE == 3 && (int)IoRuleEngine::CmpOp::EQ == 4,
              "CMP_NAMES 的顺序必须与 IoRuleEngine::CmpOp 一致");
static_assert((int)(sizeof(CMP_NAMES) / sizeof(CMP_NAMES[0])) == 5, "CMP_NAMES 必须恰好 5 项");
static_assert((int)(sizeof(GESTURE_NAMES) / sizeof(GESTURE_NAMES[0])) == 3,
              "GESTURE_NAMES 必须恰好 3 项（tap / swipe / long_press）");
static_assert((int)(sizeof(KEY_NAMES) / sizeof(KEY_NAMES[0])) == 4, "KEY_NAMES 必须恰好 4 项（KEY1..KEY4）");

static int find_str(const char* const* table, int n, const char* s) {    if (!s) return -1;
    for (int i = 0; i < n; i++)
        if (table[i] && strcmp(table[i], s) == 0) return i;
    return -1;
}

static int clamp_i(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* MIG(ML-0272)：供契约测试读取（见 io_engine.h 的说明）。 */
const char* const* IoRuleEngine::sensor_names() { return SENSOR_NAMES; }
int IoRuleEngine::sensor_names_count() { return SENSOR_NAMES_N; }
/* MIG(ML-0273)：动作名表同理。项数由数组推出，**不写字面量** ——
 * 表扩容时漏改调用点的字面量就会"表里有名字却永远找不到"，且完全静默。 */
static constexpr int ACTION_NAMES_N = (int)(sizeof(ACTION_NAMES) / sizeof(ACTION_NAMES[0]));
const char* const* IoRuleEngine::action_names_all() { return ACTION_NAMES; }
int IoRuleEngine::action_names_count() { return ACTION_NAMES_N; }

/* v0.8.82：触发类型名表的**枚举**接口。
 * ⚠️ `trigger_names_count()` 必须与 `TriggerType` 的项数一致 ——
 *    错位不会报错，只会让"提示词漏了某种触发"这件事查不出来。 */
const char* const* IoRuleEngine::trigger_names_all() { return TRIGGER_NAMES; }
int IoRuleEngine::trigger_names_count() {
    return (int)(sizeof(TRIGGER_NAMES) / sizeof(TRIGGER_NAMES[0]));
}

/* ---------------- 全局实例 ----------------
 *
 * v0.9.1: both objects moved into PSRAM via EXT_RAM_BSS_ATTR.
 *
 * WHY THIS IS NECESSARY. IoRuleEngine embeds a RuleSet holding 64 rules plus
 * 256 actions, so the object is about 67 KB of static DRAM. dram0_0_seg on this
 * part is only 341,760 B, and the measured static .bss overflow is 189,744 B --
 * the firmware does NOT LINK. This is the second largest single consumer, so
 * moving it is one of the highest-value steps.
 *
 * WHY IT IS SAFE, checked rather than assumed:
 *   - io_engine is only called from task context (dispatch, evaluate_sensors).
 *     It is not touched from an interrupt and is not a DMA target.
 *   - A project-wide search for IRAM_ATTR, _isr and FromISR finds ZERO hits in
 *     the application layer. The only DMA use is in i2s_in.c, which uses its own
 *     buffer.
 *   - ESP32-S3 PSRAM is CPU-accessible, so placing a static object there is
 *     ordinary practice. The 80 KB ui_engine canvas already lives in PSRAM.
 *
 * s_null_hal moves with it: the constructor takes its address, so keeping both
 * in the same memory keeps lifetime and visibility trivial.
 *
 * COST, recorded honestly: PSRAM access is slower than internal SRAM. Rule
 * evaluation runs every main-loop tick, but a tick touches only a few dozen
 * rules -- far less traffic than the per-frame pixel movement of the display. */
static EXT_RAM_BSS_ATTR NullHal s_null_hal;
EXT_RAM_BSS_ATTR IoRuleEngine io_engine(s_null_hal);

/* ---------------- 名字查询 ---------------- */
const char* IoRuleEngine::action_name(ActionCode c) {
    int i = (int)c;
    if (i < 0 || i >= (int)ActionCode::COUNT) return "?";
    return ACTION_NAMES[i];
}
const char* IoRuleEngine::trigger_name(TriggerType t) {
    int i = (int)t;
    if (i < 0 || i >= 5) return "?";
    return TRIGGER_NAMES[i];
}

/* ---------------- 参数解析 ---------------- */
bool IoRuleEngine::pack_rgb(JsonArrayConst rgb, int32_t* out) {
    if (rgb.isNull() || rgb.size() < 3) return false;
    int r = rgb[0].as<int>(), g = rgb[1].as<int>(), b = rgb[2].as<int>();
    if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255) return false;
    *out = ((r & 0xFF) << 16) | ((g & 0xFF) << 8) | (b & 0xFF);
    return true;
}

static int key_index(const char* k) {
    for (int i = 0; i < 4; i++)
        if (strcmp(KEY_NAMES[i], k) == 0) return i + 1;  /* 1..4 */
    return -1;
}
static int gesture_code(const char* g) {
    if (!g || g[0] == 0) return 0;  /* 0 = 任意手势 */
    int i = find_str(GESTURE_NAMES, 3, g);
    return i < 0 ? -1 : i + 1;
}
static int sys_event_code(const char* e) {
    if (!e || e[0] == 0) return 0;  /* 0 = 任意系统事件 */
    int i = find_str(SYS_EVENT_NAMES, 6, e);
    return i < 0 ? -1 : i + 1;
}

bool IoRuleEngine::parse_action(JsonObjectConst a, Action& out, char* err, size_t elen) {
    const char* do_name = a["do"] | (const char*)nullptr;
    int code = find_str(ACTION_NAMES, ACTION_NAMES_N, do_name);
    if (code < 0) {
        snprintf(err, elen, "未知动作: %s", do_name ? do_name : "(null)");
        return false;
    }
    out.code = (ActionCode)code;
    memset(out.a, 0, sizeof(out.a));
    out.text[0] = 0;

    switch (out.code) {
        case ActionCode::LED_SET:
        case ActionCode::LED_FLASH:
        case ActionCode::LED_PULSE: {
            int32_t c = 0;
            if (!pack_rgb(a["color"].as<JsonArrayConst>(), &c)) {
                snprintf(err, elen, "动作 %s: color 需为 [r,g,b] 且 0-255", ACTION_NAMES[code]);
                return false;
            }
            out.a[0] = c;
            if (out.code == ActionCode::LED_FLASH) {
                out.a[1] = clamp_i(a["count"].is<int>() ? a["count"].as<int>() : 1, 1, 10);
                out.a[2] = clamp_i(a["period_ms"].is<int>() ? a["period_ms"].as<int>() : 300, 50, 5000);
            } else if (out.code == ActionCode::LED_PULSE) {
                out.a[1] = clamp_i(a["duration_ms"].is<int>() ? a["duration_ms"].as<int>() : 1000, 50, 10000);
            }
            break;
        }
        case ActionCode::BEEP:
            out.a[0] = clamp_i(a["freq_hz"].is<int>() ? a["freq_hz"].as<int>() : 880, 0, 4000);
            out.a[1] = clamp_i(a["duration_ms"].is<int>() ? a["duration_ms"].as<int>() : 200, 1, 5000);
            break;
        case ActionCode::UI_PAGE: {
            const char* p = a["page"] | (const char*)nullptr;
            int pi = find_str(PAGE_NAMES, 6, p);
            if (pi < 0) { snprintf(err, elen, "未知页面: %s", p ? p : "(null)"); return false; }
            out.a[0] = pi;
            break;
        }
        case ActionCode::UI_FACE: {
            const char* f = a["face"] | (const char*)nullptr;
            int fi = find_str(FACE_NAMES, 6, f);
            if (fi < 0) { snprintf(err, elen, "未知表情: %s", f ? f : "(null)"); return false; }
            out.a[0] = fi;
            break;
        }
        case ActionCode::UI_TEXT:
            if (a["text"].is<const char*>()) {
                strncpy(out.text, a["text"].as<const char*>(), MAX_TEXT_LEN - 1);
                out.text[MAX_TEXT_LEN - 1] = 0;
            }
            if (a["scale"].is<int>()) {
                out.a[0] = clamp_i(a["scale"].as<int>(), 1, 6);
            }
            break;
        case ActionCode::A2DP_MUTE:
            out.a[0] = (a["on"] | true) ? 1 : 0;
            break;
        case ActionCode::A2DP_VOLUME:
            out.a[0] = clamp_i(a["volume"].is<int>() ? a["volume"].as<int>() : 50, 0, 100);
            break;
        case ActionCode::MP3_CONTROL: {
            const char* m = a["cmd"] | (const char*)nullptr;
            int mi = find_str(MP3_NAMES, 5, m);
            if (mi < 0) { snprintf(err, elen, "未知 MP3 命令: %s", m ? m : "(null)"); return false; }
            out.a[0] = mi;
            break;
        }
        case ActionCode::BACKLIGHT:
            out.a[0] = clamp_i(a["level"].is<int>() ? a["level"].as<int>() : 50, 0, 100);
            break;
        case ActionCode::TIMER_SET:
            if (a["name"].is<const char*>()) {
                strncpy(out.text, a["name"].as<const char*>(), MAX_TEXT_LEN - 1);
                out.text[MAX_TEXT_LEN - 1] = 0;
            }
            out.a[0] = clamp_i(a["seconds"].is<int>() ? a["seconds"].as<int>() : 60, 1, 86400);
            break;
        case ActionCode::SYSTEM: {
            const char* s = a["action"] | (const char*)nullptr;
            /* system 动作: 目前仅 "deep_sleep" */
            if (!s || strcmp(s, "deep_sleep") != 0) {
                snprintf(err, elen, "未知系统动作: %s", s ? s : "(null)");
                return false;
            }
            out.a[0] = (int)SystemAction::DEEP_SLEEP;
            break;
        }
        /* MIG(ML-0273)：HID 动作。
         * 两个都是**自终止**的（pico 侧按下即抬起 / 发一次位移就结束），
         * 所以与"事件驱动 + 无松开时机"的模型相容。 */
        case ActionCode::HID_CLICK: {
            /* button: 0=左 1=右 2=中 —— 与 sandbox_vm 的 hid_click 取值一致 */
            out.a[0] = clamp_i(a["button"].is<int>() ? a["button"].as<int>() : 0, 0, 2);
            break;
        }
        case ActionCode::HID_MOVE: {
            /* dx/dy 是**相对位移**，单位与 HID 报告一致（-127..127）。
             * ⚠️ 超范围会被 pico 侧拆分，但规则模式下**主动 clamp 到 ±127**
             *    更清楚：规则是"一次动作"，不是"持续移动"，超出部分没有语义。 */
            out.a[0] = clamp_i(a["dx"].is<int>() ? a["dx"].as<int>() : 0, -127, 127);
            out.a[1] = clamp_i(a["dy"].is<int>() ? a["dy"].as<int>() : 0, -127, 127);
            break;
        }
        default:
            return false;
    }
    return true;
}

bool IoRuleEngine::parse_rule(JsonObjectConst r, Rule& out, Action* pool, uint16_t& used,
                              char* err, size_t elen) {
    memset(&out, 0, sizeof(out));
    out.enabled = true;

    const char* id = r["id"] | (const char*)nullptr;
    if (id) { strncpy(out.id, id, MAX_ID_LEN - 1); out.id[MAX_ID_LEN - 1] = 0; }
    out.priority = (uint16_t)(r["priority"].is<int>() ? r["priority"].as<int>() : 0);
    if (r["enabled"].is<bool>()) out.enabled = r["enabled"].as<bool>();

    JsonObjectConst when = r["when"].as<JsonObjectConst>();
    if (when.isNull()) { snprintf(err, elen, "规则缺少 when"); return false; }
    const char* tname = when["type"] | (const char*)nullptr;
    int t = find_str(TRIGGER_NAMES, 5, tname);
    if (t < 0) { snprintf(err, elen, "未知触发类型: %s", tname ? tname : "(null)"); return false; }
    out.trigger = (TriggerType)t;

    switch (out.trigger) {
        case TriggerType::KEY_PRESS: {
            const char* k = when["key"] | (const char*)nullptr;
            int ki = key_index(k ? k : "");
            if (ki < 0) { snprintf(err, elen, "未知按键: %s", k ? k : "(null)"); return false; }
            out.key = (uint8_t)ki;
            const char* m = when["mode"] | "single";
            int mi = find_str(KEYMODE_NAMES, 4, m);
            if (mi < 0) { snprintf(err, elen, "未知按键模式: %s", m); return false; }
            out.mode = (KeyMode)mi;
            break;
        }
        case TriggerType::TOUCH: {
            out.key = (uint8_t)clamp_i(when["region"].is<int>() ? when["region"].as<int>() : 0, 0, 255);
            const char* g = when["gesture"] | (const char*)nullptr;
            int gc = gesture_code(g);
            if (gc < 0) { snprintf(err, elen, "未知手势: %s", g); return false; }
            out.value = gc;
            break;
        }
        case TriggerType::SENSOR_THRESHOLD: {
            const char* s = when["sensor"] | (const char*)nullptr;
            int si = find_str(SENSOR_NAMES, SENSOR_NAMES_N, s);
            if (si < 0) { snprintf(err, elen, "未知传感器: %s", s ? s : "(null)"); return false; }
            out.sensor = (SensorId)si;
            const char* op = when["op"] | (const char*)nullptr;
            int ci = find_str(CMP_NAMES, 5, op);
            if (ci < 0) { snprintf(err, elen, "未知比较符: %s", op ? op : "(null)"); return false; }
            out.cmp = (CmpOp)ci;
            if (!when["value"].is<int>()) { snprintf(err, elen, "阈值 value 需为整数"); return false; }
            out.value = when["value"].as<int>();
            break;
        }
        case TriggerType::TIMER:
            out.value = when["seconds"].is<int>() ? when["seconds"].as<int>() : 0;
            break;
        case TriggerType::SYSTEM_EVENT: {
            const char* e = when["event"] | (const char*)nullptr;
            int ec = sys_event_code(e);
            if (ec < 0) { snprintf(err, elen, "未知系统事件: %s", e); return false; }
            out.value = ec;
            break;
        }
    }

    JsonArrayConst then = r["then"].as<JsonArrayConst>();
    if (then.isNull() || then.size() == 0) { snprintf(err, elen, "规则缺少 then"); return false; }
    if (then.size() > 8) { snprintf(err, elen, "规则动作数超上限(8)"); return false; }
    if (used + then.size() > MAX_ACTIONS) { snprintf(err, elen, "动作池已满"); return false; }

    out.action_start = used;
    out.action_count = (uint8_t)then.size();
    for (size_t i = 0; i < then.size(); i++) {
        JsonObjectConst a = then[i].as<JsonObjectConst>();
        if (!parse_action(a, pool[used], err, elen)) return false;
        used++;
    }
    return true;
}

/* ---------------- 装载 ---------------- */
bool IoRuleEngine::load(const char* json, size_t len, char* err, size_t elen) {
    if (err && elen) err[0] = 0;

    JsonDocument doc;
    DeserializationError de = deserializeJson(doc, json, len);
    if (de) {
        if (err && elen) snprintf(err, elen, "JSON 解析失败: %s", de.c_str());
        return false;
    }
    if (!doc.is<JsonObjectConst>()) { if (err && elen) snprintf(err, elen, "顶层非对象"); return false; }

    const char* sv = doc["schema_version"] | (const char*)nullptr;
    if (!sv || strcmp(sv, "1.0.0") != 0) { if (err && elen) snprintf(err, elen, "schema_version 不支持"); return false; }

    JsonArrayConst rules = doc["rules"].as<JsonArrayConst>();
    if (rules.isNull() || rules.size() == 0) { if (err && elen) snprintf(err, elen, "rules 缺失"); return false; }
    if (rules.size() > MAX_RULES) { if (err && elen) snprintf(err, elen, "规则数超上限(%d)", MAX_RULES); return false; }

    RuleSet* st = staging_;
    st->rule_count = 0;
    st->action_count = 0;
    uint16_t used = 0;

    for (size_t i = 0; i < rules.size(); i++) {
        JsonObjectConst r = rules[i].as<JsonObjectConst>();
        Rule rule;
        if (!parse_rule(r, rule, st->actions, used, err, elen)) return false;
        if (rule.id[0] == 0) snprintf(rule.id, MAX_ID_LEN, "rule_%u", (unsigned)st->rule_count);
        st->rules[st->rule_count++] = rule;
    }
    st->action_count = used;

    /* 原子换装 (规则引擎只在单一 io_task 内访问, 无并发) */
    RuleSet* old = current_;
    current_ = st;
    staging_ = old;

    /* MIG(ML-0278)：清零**换下来那个缓冲区**的边沿状态 —— 也就是下一次装载
     * 将要复用的 `staging_`。位置在这里很关键，我第一版放错了：
     *
     *   ❌ 放在循环之前（对 `st` 清）—— 那时 `st` 是**本次**的 staging，
     *      清它没有意义（它马上被规则覆盖），而**真正会被复用**的是 `old`
     *      （交换后成为下一次的 staging），它带着上一次的 last_true 位。
     *   后果：新规则集继承旧规则集的"已为真"位 ⇒ 首次跨越阈值**不触发**。
     *   这是那种"偶尔少触发一次"的隐蔽 bug，而且只在**重装**时才出现。
     *
     * 现在清的是交换后的 `staging_`，即下一次装载的落点。 */
    memset(staging_->last_true, 0, sizeof(staging_->last_true));
    return true;
}

/* ---------------- 传感器阈值求值（MIG(ML-0278)） ----------------
 *
 * `SENSOR_THRESHOLD` 此前从来没有被派发过：引擎有名字表、提示词也列着，
 * 而驱动侧零调用 ⇒ 规则永远是死的。
 *
 * 注意这里**不走 dispatch()** 的通用匹配：那条路径对 SENSOR_THRESHOLD 用的是
 * "条件为真即匹配"，广播同一个值会让**所有**读该传感器的规则都触发；
 * 若其中一条已处于"真"，它就会被**重复触发**。所以这里自己按规则逐一做边沿判定。
 */
int IoRuleEngine::evaluate_sensors(const SensorId* sensors, int n, int max_fire) {
    if (!sensors || n <= 0 || max_fire <= 0) return 0;
    RuleSet* cs = current_;
    if (!cs || cs->rule_count == 0) return 0;

    /* 同一传感器只读一次（列表里可能重复） */
    SensorId seen[SENSOR_LIMIT];
    int seen_n = 0;

    int fired = 0;
    bool res_matched = false;
    bool res_ok = true;
    int  res_code = 0;

    for (int si = 0; si < n && fired < max_fire; ++si) {
        const SensorId sid = sensors[si];

        bool dup = false;
        for (int k = 0; k < seen_n; ++k) if (seen[k] == sid) { dup = true; break; }
        if (dup) continue;
        if (seen_n < (int)SENSOR_LIMIT) seen[seen_n++] = sid;

        const int32_t now = hal_->sensor_read(sid);

        for (uint16_t i = 0; i < cs->rule_count && fired < max_fire; ++i) {
            const Rule& r = cs->rules[i];
            if (!r.enabled) continue;
            if (r.trigger != TriggerType::SENSOR_THRESHOLD) continue;
            if (r.sensor != sid) continue;

            /* `cmp_true` 的实参顺序与 match() 保持一致：
             * 左 = 当前读数，右 = 规则里的阈值 value。 */
            const bool truth = cmp_true(r.cmp, now, r.value);
            const bool was   = cs->was_true(i);

            /* 🔴 **先判定、再执行**：先更新边沿状态并取出该执行的动作范围，
             * 再跑动作。若把"执行"放在前面，一个动作失败会提前 return，
             * 留下"状态已更新但动作没跑完"的不一致。
             * 动作失败只影响 ok/code，不应影响边沿追踪。 */
            if (truth != was) cs->set_true(i, truth);

            if (truth && !was) {
                for (uint8_t k = 0; k < r.action_count; ++k) {
                    if (!exec(cs->actions[r.action_start + k])) { res_ok = false; res_code = 1; }
                }
                res_matched = true;
                ++fired;
            }
        }
    }
    (void)res_matched; (void)res_ok; (void)res_code;
    return fired;
}

/* ---------------- 事件分发 ---------------- */
bool IoRuleEngine::cmp_true(CmpOp op, int32_t lhs, int32_t rhs) {
    switch (op) {
        case CmpOp::GT: return lhs > rhs;
        case CmpOp::LT: return lhs < rhs;
        case CmpOp::GTE: return lhs >= rhs;
        case CmpOp::LTE: return lhs <= rhs;
        case CmpOp::EQ: return lhs == rhs;
    }
    return false;
}

bool IoRuleEngine::match(const Rule& r, const Event& ev) const {
    if (r.trigger != ev.type) return false;
    switch (r.trigger) {
        case TriggerType::KEY_PRESS: return r.key == ev.key && r.mode == ev.mode;
        case TriggerType::TOUCH: return (r.key == 0 || r.key == ev.key) && (r.value == 0 || r.value == ev.value);
        case TriggerType::SENSOR_THRESHOLD: return r.sensor == ev.sensor && cmp_true(r.cmp, ev.value, r.value);
        case TriggerType::TIMER: return r.value == 0 || r.value == ev.value;
        case TriggerType::SYSTEM_EVENT: return r.value == 0 || r.value == ev.value;
    }
    return false;
}

bool IoRuleEngine::exec(const Action& a) const {
    switch (a.code) {
        case ActionCode::LED_SET:     hal_->led_set((uint32_t)a.a[0]); return true;
        case ActionCode::LED_FLASH:   hal_->led_flash((uint32_t)a.a[0], (uint16_t)a.a[1], (uint16_t)a.a[2]); return true;
        case ActionCode::LED_PULSE:   hal_->led_pulse((uint32_t)a.a[0], (uint16_t)a.a[1]); return true;
        case ActionCode::BEEP:        hal_->beep((uint16_t)a.a[0], (uint16_t)a.a[1]); return true;
        case ActionCode::UI_PAGE:     hal_->ui_page((UiPage)a.a[0]); return true;
        case ActionCode::UI_FACE:     hal_->ui_face((Face)a.a[0]); return true;
        case ActionCode::UI_TEXT:
            if (a.a[0] > 0) { hal_->ui_font_size((uint8_t)a.a[0]); }
            hal_->ui_text(a.text);
            return true;
        case ActionCode::A2DP_MUTE:   hal_->a2dp_mute(a.a[0] != 0); return true;
        case ActionCode::A2DP_VOLUME: hal_->a2dp_volume((uint8_t)a.a[0]); return true;
        case ActionCode::MP3_CONTROL: hal_->mp3_control((Mp3Cmd)a.a[0]); return true;
        case ActionCode::BACKLIGHT:   hal_->backlight((uint8_t)a.a[0]); return true;
        case ActionCode::TIMER_SET:   hal_->timer_set(a.text, (uint32_t)a.a[0]); return true;
        case ActionCode::SYSTEM:       hal_->system_action((SystemAction)a.a[0]); return true;
    /* MIG(ML-0273)：HID。规则模式此前**一个 HID 动作都做不到**，而 DSL 模式有。
     * 现在补上自终止的两个；`hid_key` 仍**刻意缺席**（见 hardware_hal.h 的说明）。 */
    case ActionCode::HID_CLICK:    hal_->hid_mouse_click((uint8_t)a.a[0]); return true;
    case ActionCode::HID_MOVE:     hal_->hid_mouse_move((int16_t)a.a[0], (int16_t)a.a[1]); return true;
        default: return false;
    }
}

IoRuleEngine::DispatchResult IoRuleEngine::dispatch(const Event& ev) {
    DispatchResult res;
    RuleSet* cs = current_;

    uint16_t idx[MAX_RULES];
    int cnt = 0;
    for (uint16_t i = 0; i < cs->rule_count; i++) {
        const Rule& r = cs->rules[i];
        if (r.enabled && match(r, ev)) idx[cnt++] = i;
    }
    if (cnt == 0) return res;

    /* 按 (priority 降序, index 升序) 插入排序 */
    for (int i = 1; i < cnt; i++) {
        uint16_t v = idx[i];
        int j = i - 1;
        while (j >= 0) {
            const Rule& a = cs->rules[idx[j]];
            const Rule& b = cs->rules[v];
            if (a.priority < b.priority || (a.priority == b.priority && idx[j] > v)) {
                idx[j + 1] = idx[j];
                j--;
            } else break;
        }
        idx[j + 1] = v;
    }

    res.matched = true;
    for (int i = 0; i < cnt; i++) {
        const Rule& r = cs->rules[idx[i]];
        for (int k = 0; k < r.action_count; k++) {
            if (!exec(cs->actions[r.action_start + k])) {
                res.ok = false;
                res.code = 1;
                return res;
            }
        }
    }
    return res;
}

/* ---------------- 运行期控制 ---------------- */
bool IoRuleEngine::set_enabled(const char* id, bool en) {
    for (uint16_t i = 0; i < current_->rule_count; i++) {
        if (strcmp(current_->rules[i].id, id) == 0) {
            current_->rules[i].enabled = en;
            return true;
        }
    }
    return false;
}

void IoRuleEngine::to_json(JsonDocument& out) const {
    out.clear();
    out["schema_version"] = "1.0.0";
    JsonArray arr = out["rules"].to<JsonArray>();
    for (uint16_t i = 0; i < current_->rule_count; i++) {
        const Rule& r = current_->rules[i];
        JsonObject o = arr.add<JsonObject>();
        o["id"] = r.id;
        o["enabled"] = r.enabled;
        o["priority"] = r.priority;
        o["trigger"] = trigger_name(r.trigger);
    }
}
