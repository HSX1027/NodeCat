/**
 * @file hid_device.cpp
 * @brief PICO 蓝牙 HID（BLE 鼠标）设备实现 —— **ESP-IDF esp_hidd 版**
 *
 * 链路：S3 DSL（`sensor(gyro)` + `hid_mouse_move`）→ HSPI `WRITE_HID`
 *       → 本模块 → `esp_hidd_dev_input_set()` → BLE HID 报告 → 电脑
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 迁移说明（Arduino → ESP-IDF）
 * ══════════════════════════════════════════════════════════════════════════
 *   旧版靠第三方库 `ESP32-BLE-Mouse`（git 依赖），IDF 下不可用。
 *   现改用 IDF 自带的 **Bluedroid `esp_hidd`**：
 *     esp_hid_gap_init(ESP_HID_TRANSPORT_BLE)     ← GAP/GATT 底层（esp_hid_gap.c）
 *     esp_hidd_dev_init(&cfg, ESP_HID_TRANSPORT_BLE, cb, &hid_dev)
 *     esp_hidd_dev_input_set(hid_dev, 0, 0, buf, 4)   ← 发鼠标报告
 *
 *   `esp_hid_gap.c/h` 是 IDF 官方示例 `examples/bluetooth/esp_hid_device/`
 *   的原文件（设计为直接拷进项目 main 目录，非组件），已原样复制到本目录。
 *
 * ⚠️ BT 栈的启动顺序：
 *     `gateway_setup()` 里先调 `a2dp_source_begin()`（它做 controller/bluedroid
 *     的 init+enable），再调 `hid_device_begin()`。两者共用同一套栈，
 *     `esp_hid_gap_init()` 里的重复初始化会返回 ESP_ERR_INVALID_STATE ——
 *     本实现对其容错（只警告不中止）。
 */

#include "hid_device.h"
#include "hid_keymap.h"      /* MIG(ML-0267): 键盘报告的纯逻辑（有宿主用例） */
#include "cpet_compat.h"

#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_hidd.h"
#include "esp_hid_gap.h"

static const char* TAG = "HID";

/* ══════════════════════════════════════════════════════════════════════════
 * HID 报告描述符（取自 IDF 官方示例的 mouseReportMap，未改一字）
 *   report_id 0，输入报告 4 字节：[buttons(3bit+5pad), dx, dy, wheel]
 *   dx/dy 为 **int8 相对值（-127~127）**
 * ══════════════════════════════════════════════════════════════════════════ */
static const uint8_t kMouseReportMap[] = {
    0x05, 0x01,        // USAGE_PAGE (Generic Desktop)
    0x09, 0x02,        // USAGE (Mouse)
    0xa1, 0x01,        // COLLECTION (Application)
    0x09, 0x01,        //   USAGE (Pointer)
    0xa1, 0x00,        //   COLLECTION (Physical)
    0x05, 0x09,        //     USAGE_PAGE (Button)
    0x19, 0x01,        //     USAGE_MINIMUM (Button 1)
    0x29, 0x03,        //     USAGE_MAXIMUM (Button 3)
    0x15, 0x00,        //     LOGICAL_MINIMUM (0)
    0x25, 0x01,        //     LOGICAL_MAXIMUM (1)
    0x95, 0x03,        //     REPORT_COUNT (3)
    0x75, 0x01,        //     REPORT_SIZE (1)
    0x81, 0x02,        //     INPUT (Data,Var,Abs)
    0x95, 0x01,        //     REPORT_COUNT (1)
    0x75, 0x05,        //     REPORT_SIZE (5)
    0x81, 0x03,        //     INPUT (Cnst,Var,Abs)
    0x05, 0x01,        //     USAGE_PAGE (Generic Desktop)
    0x09, 0x30,        //     USAGE (X)
    0x09, 0x31,        //     USAGE (Y)
    0x09, 0x38,        //     USAGE (Wheel)
    0x15, 0x81,        //     LOGICAL_MINIMUM (-127)
    0x25, 0x7f,        //     LOGICAL_MAXIMUM (127)
    0x75, 0x08,        //     REPORT_SIZE (8)
    0x95, 0x03,        //     REPORT_COUNT (3)
    0x81, 0x06,        //     INPUT (Data,Var,Rel)
    0xc0,              //   END_COLLECTION
    0xc0               // END_COLLECTION
};

/* ══════════════════════════════════════════════════════════════════════════
 * HID 报告描述符 ②：键盘（MIG(ML-0267)）
 *
 * 标准 8 字节键盘报告：[modifiers][reserved][key1..key6]
 *   · modifiers 是位标志（Ctrl/Shift/Alt/GUI），不是数组槽；
 *   · key1..6 存 **HID Usage ID**，最多同时 6 个普通键；
 *   · 有 OUTPUT 报告（LED 状态：NumLock 等），主机靠它下发灯状态 ——
 *     少了这个集合，某些系统会拒绝枚举键盘。
 *
 * report_id = 1（鼠标是 0）。
 * ══════════════════════════════════════════════════════════════════════════ */
static const uint8_t kKeyboardReportMap[] = {
    0x05, 0x01,        // USAGE_PAGE (Generic Desktop)
    0x09, 0x06,        // USAGE (Keyboard)
    0xa1, 0x01,        // COLLECTION (Application)
    0x85, 0x01,        //   REPORT_ID (1)
    0x05, 0x07,        //   USAGE_PAGE (Keyboard)
    0x19, 0xe0,        //   USAGE_MINIMUM (Left Control)
    0x29, 0xe7,        //   USAGE_MAXIMUM (Right GUI)
    0x15, 0x00,        //   LOGICAL_MINIMUM (0)
    0x25, 0x01,        //   LOGICAL_MAXIMUM (1)
    0x95, 0x08,        //   REPORT_COUNT (8)
    0x75, 0x01,        //   REPORT_SIZE (1)
    0x81, 0x02,        //   INPUT (Data,Var,Abs)      <- modifiers
    0x95, 0x01,        //   REPORT_COUNT (1)
    0x75, 0x08,        //   REPORT_SIZE (8)
    0x81, 0x01,        //   INPUT (Const)             <- reserved
    0x95, 0x05,        //   REPORT_COUNT (5)
    0x75, 0x01,        //   REPORT_SIZE (1)
    0x05, 0x08,        //   USAGE_PAGE (LEDs)
    0x19, 0x01,        //   USAGE_MINIMUM (Num Lock)
    0x29, 0x05,        //   USAGE_MAXIMUM (Kana)
    0x91, 0x02,        //   OUTPUT (Data,Var,Abs)     <- LED 状态（主机 -> 设备）
    0x95, 0x01,        //   REPORT_COUNT (1)
    0x75, 0x03,        //   REPORT_SIZE (3)
    0x91, 0x01,        //   OUTPUT (Const)            <- LED 填充
    0x95, 0x06,        //   REPORT_COUNT (6)
    0x75, 0x08,        //   REPORT_SIZE (8)
    0x15, 0x00,        //   LOGICAL_MINIMUM (0)
    0x25, 0x65,        //   LOGICAL_MAXIMUM (101)
    0x05, 0x07,        //   USAGE_PAGE (Keyboard)
    0x19, 0x00,        //   USAGE_MINIMUM (0)
    0x29, 0x65,        //   USAGE_MAXIMUM (101)
    0x81, 0x00,        //   INPUT (Data,Array)        <- key1..key6
    0xc0               // END_COLLECTION
};

static esp_hid_raw_report_map_t s_report_maps[] = {
    { .data = kMouseReportMap,    .len = sizeof(kMouseReportMap) },
    { .data = kKeyboardReportMap, .len = sizeof(kKeyboardReportMap) },
};

static esp_hid_device_config_t s_hid_config = {
    .vendor_id         = 0x16C0,
    .product_id        = 0x05DF,
    .version           = 0x0100,
    .device_name       = "CyberPet HID",
    .manufacturer_name = "CyberPet",
    .serial_number     = "0001",
    .report_maps       = s_report_maps,
    /* MIG(ML-0267)：**2 份**报告描述符（0=鼠标，1=键盘）。
     * 这个数字与实际数组长度必须一致：写 1 而数组有 2 项时，键盘描述符
     * 根本不会被枚举 —— 主机会认为设备只有鼠标，而设备这边发键盘报告
     * 也不报错，表现就是"键盘完全没反应"。 */
    .report_maps_len   = 2,
};

#define HID_RPT_ID_MOUSE      0
#define HID_MOUSE_IN_RPT_LEN  4
#define HID_RPT_ID_KEYBOARD   1

/* 报告缓冲：[buttons, dx, dy, wheel] */
static uint8_t s_report[HID_MOUSE_IN_RPT_LEN] = {0, 0, 0, 0};

/* MIG(ML-0267)：键盘报告缓冲，槽位与修饰位逻辑全部在 hid_keymap.c
 * （纯逻辑，已有 55 项宿主用例）。这里只负责"填好后发出去"。 */
static uint8_t s_kbd_report[HID_KEYBOARD_REPORT_LEN] = {0};

static esp_hidd_dev_t* s_hid_dev    = NULL;
static bool            s_connected  = false;
static bool            s_inited     = false;

#define BTN_LEFT   0x01
#define BTN_RIGHT  0x02
#define BTN_MIDDLE 0x04

/* ══════════════════════════════════════════════════════════════════════════
 * 发送一份鼠标报告
 * ══════════════════════════════════════════════════════════════════════════ */
static void hid_flush(void) {
    if (!s_inited || !s_hid_dev || !s_connected) return;
    /* report_id=0, 报告 0（输入报告），长度 4 */
    esp_hidd_dev_input_set(s_hid_dev, 0, HID_RPT_ID_MOUSE,
                           s_report, HID_MOUSE_IN_RPT_LEN);
}

/* MIG(ML-0267)：发送一份键盘报告。
 *
 * ⚠️ 空报告也要发：HID 主机的自动重复(typematic repeat)是**主机根据持续按下
 * 自行产生的**，但它需要一个"全 0"报告才能确认所有键已松开。少发这一份，
 * 表现就是**最后一个键被卡住一直重复**。 */
static void hid_kbd_flush(void) {
    if (!s_inited || !s_hid_dev || !s_connected) return;
    esp_hidd_dev_input_set(s_hid_dev, 0, HID_RPT_ID_KEYBOARD,
                           s_kbd_report, HID_KEYBOARD_REPORT_LEN);
}

/* 把超范围位移拆成多次 int8 报告（HID 相对位移字段只有 8 位）*/
static void move_axis(int16_t* rem, int8_t* out) {
    int v = *rem;
    if (v > 127)       { *out = 127;  *rem = (int16_t)(v - 127); }
    else if (v < -127) { *out = -127; *rem = (int16_t)(v + 127); }
    else               { *out = (int8_t)v; *rem = 0; }
}

/* ══════════════════════════════════════════════════════════════════════════
 * HID 事件回调
 * ══════════════════════════════════════════════════════════════════════════ */
#if CONFIG_BT_BLE_ENABLED && !defined(CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY)
static void hidd_event_cb(void* handler_args, esp_event_base_t base,
                          int32_t id, void* event_data) {
    (void)handler_args; (void)base;
    esp_hidd_event_t event = (esp_hidd_event_t)id;
    esp_hidd_event_data_t* param = (esp_hidd_event_data_t*)event_data;

    switch (event) {
    case ESP_HIDD_START_EVENT:
        ESP_LOGI(TAG, "HID 服务已启动，开始 BLE 广播");
        esp_hid_ble_gap_adv_start();
        break;
    case ESP_HIDD_CONNECT_EVENT:
        s_connected = true;
        ESP_LOGI(TAG, "✅ 电脑已连接（BLE HID）");
        break;
    case ESP_HIDD_DISCONNECT_EVENT:
        s_connected = false;
        ESP_LOGW(TAG, "电脑已断开");
        break;
    default:
        break;
    }
    (void)param;
}
#endif

/* ══════════════════════════════════════════════════════════════════════════
 * 公开接口
 * ══════════════════════════════════════════════════════════════════════════ */
void hid_device_begin(void) {
#if !(CONFIG_BT_BLE_ENABLED && !defined(CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY))
    ESP_LOGI(TAG, "BR/EDR-only 模式，跳过 BLE HID 初始化");
    return;
#else
    esp_err_t e;

    /* ① GAP/GATT 底层（BLE 模式）—— 与 A2DP 共用 BT 栈，重复初始化容错 */
    e = esp_hid_gap_init(ESP_HID_TRANSPORT_BLE);
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "❌ esp_hid_gap_init 失败：%s", esp_err_to_name(e));
        return;
    }
    if (e == ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "esp_hid_gap_init: ESP_ERR_INVALID_STATE（已初始化）");
    }

    /* ② 广播参数 + 设备名
     * MIG(ML-0267)：设备现在同时提供**鼠标与键盘**两个 HID 集合，外观取
     * KEYBOARD(0x03C1) 而不是 MOUSE(0x03C2)。主机据此选择图标与默认行为；
     * 声明成鼠标却上报键盘集合，部分系统会直接丢弃键盘报告。 */
    e = esp_hid_ble_gap_adv_init(ESP_HID_APPEARANCE_KEYBOARD, s_hid_config.device_name);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "❌ 广播参数设置失败：%s", esp_err_to_name(e));
        return;
    }

    /* ③ 注册 HID Device */
    e = esp_hidd_dev_init(&s_hid_config, ESP_HID_TRANSPORT_BLE,
                          hidd_event_cb, &s_hid_dev);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "❌ esp_hidd_dev_init 失败：%s", esp_err_to_name(e));
        ESP_LOGE(TAG, "   检查 sdkconfig：CONFIG_BT_HID_DEVICE_ENABLED / "
                      "CONFIG_BT_BLE_ENABLED / CONFIG_BT_BLUEDROID_ENABLED");
        return;
    }

    s_inited = true;
    s_report[0] = s_report[1] = s_report[2] = s_report[3] = 0;
    ESP_LOGI(TAG, "BLE HID 鼠标就绪（%s）；等待电脑配对",
             s_hid_config.device_name);
#endif
}

bool hid_device_connected(void) { return s_connected; }

void hid_device_mouse_move(int16_t dx, int16_t dy) {
    /* 按 int8 范围拆分 —— 陀螺仪积分出的位移常超 127
     * ⚠️ 限次防止卡死（最多 8 次 = 1016 像素/次调用）*/
    int guard = 8;
    while ((dx != 0 || dy != 0) && guard-- > 0) {
        int8_t mx = 0, my = 0;
        move_axis(&dx, &mx);
        move_axis(&dy, &my);
        s_report[1] = (uint8_t)mx;
        s_report[2] = (uint8_t)my;
        s_report[3] = 0;                 /* wheel */
        hid_flush();
    }
}

void hid_device_mouse_click(uint8_t button) {
    uint8_t b = 0;
    switch (button) {
        case 1:  b = BTN_RIGHT;  break;
        case 2:  b = BTN_MIDDLE; break;
        default: b = BTN_LEFT;   break;
    }
    s_report[0] = b;
    s_report[1] = s_report[2] = s_report[3] = 0;
    hid_flush();

    /* 抬起 —— HID 报告是电平语义，必须显式发一次 0 */
    s_report[0] = 0;
    hid_flush();
}

/* MIG(ML-0267)：键盘 —— 原来是明确的"未实现"占位，而 BT 提示词一直在
 * 告诉模型 `hid_key` 可用。也就是说 AI 生成的键盘程序**一定静默无效**。
 *
 * 这里的职责很薄：把 (keycode, press) 交给 hid_keymap.c 的纯逻辑维护报告，
 * 然后发出去。槽位/修饰位的正确性由 55 项宿主用例守住。 */
void hid_device_keyboard(uint8_t keycode, uint8_t press) {
    /* 与 S3 的编码一致：低 8 位 = HID Usage ID，高 8 位 = 修饰位。
     * S3 侧 `hid_key(keycode, press)` 只带 8 位，所以这里高 8 位为 0；
     * 需要组合键时改由 DSP 侧用 16 位键码表达（见 hid_keymap.h 的约定）。 */
    const uint16_t code = (uint16_t)(keycode & 0xFF);

    int rc = hid_keyboard_apply(s_kbd_report, code, press ? 1 : 0);
    if (rc == -1) {
        /* usage 非法：如实记录，不要发一个全 0 报告假装成功 */
        ESP_LOGW(TAG, "键盘：键码非法（0x%02X），已忽略", keycode);
        return;
    }
    if (rc == -2) {
        /* 六个槽全满：协议上限。明确告知，否则用户只看到"有的键没反应"。 */
        ESP_LOGW(TAG, "键盘：已按下 6 个键，忽略 0x%02X（HID 上限）", keycode);
        return;
    }
    hid_kbd_flush();

    /* 松开时补发一次空报告：主机的 typematic repeat 靠它确认按键已释放，
     * 少了这一份会表现为"最后一个键被卡住一直重复"。 */
    if (!press && hid_keyboard_is_idle(s_kbd_report)) hid_kbd_flush();
}

/* ══════════════════════════════════════════════════════════════════════════
 * `esp_hid_gap.c` 的外部依赖
 * ══════════════════════════════════════════════════════════════════════════
 * 官方示例的 `esp_hid_gap.c` 在 BLE 连接建立后会调用
 * `ble_hid_task_start_up()` —— 那是示例 `esp_hid_device_main.c` 里
 * 为「按键模拟鼠标」演示而起的任务。
 *
 * 本工程用**推送模型**：数据由 `hid_device_mouse_move()` 主动调
 * `esp_hidd_dev_input_set()` 发出，不需要轮询任务。
 * ⇒ 提供空实现满足链接，语义上等价于"连接后无需额外启动动作"。
 */
extern "C" void ble_hid_task_start_up(void) {
    ESP_LOGI(TAG, "连接建立（本工程用推送模型，无需启动 HID 任务）");
}
