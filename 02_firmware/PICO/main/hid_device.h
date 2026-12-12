#ifndef HID_DEVICE_H
#define HID_DEVICE_H

/**
 * @file hid_device.h
 * @brief PICO 网关蓝牙 HID（鼠标/键盘）设备 —— 经 BLE 连接电脑
 *
 * 链路：S3 DSL（`sensor(gyro)` + `hid_mouse_move`）→ HSPI `WRITE_HID`
 *       → 本模块 → BLE HID 报告 → 电脑
 *
 * ══════════════════════════════════════════════════════════════════════════
 * ✅ 状态：**传输层已实现**（v0.8.4 更新；此前标注为"未实现（占位）"）
 * ══════════════════════════════════════════════════════════════════════════
 * 现已实现：
 *   · **鼠标**：`report_id 0`，4 字节 [buttons, dx, dy, wheel]，
 *     `hid_device_mouse_move/click` 真实调用 `esp_hidd_dev_input_set`。
 *   · **键盘**（MIG(ML-0267)）：`report_id 1`，8 字节
 *     [modifiers, reserved, key1..key6]；槽位/修饰位逻辑在 `hid_keymap.c`
 *     （**纯逻辑，55 项宿主用例**，见 `tests/test_hid_keymap.cpp`）。
 *   两份报告描述符都以 `s_report_maps[]` 注册，`report_maps_len = 2`。
 *
 * 🔴 仍**未在真机验证**：BLE 配对、报告是否被主机正确接收、与 A2DP 共存时的
 *    时隙争用，都需要真机。**"能编译"不等于"能用"。**
 *
 * ── 历史记录（保留，避免重犯）─────────────────────────────────────────────
 * 旧 Arduino 版靠第三方库 `ESP32-BLE-Mouse`（git 依赖），IDF 下不可用。
 * 早期本文件曾写「NimBLE 内置 HID 服务 `ble_hids_*`」——**错的**：
 * 实测 IDF v5.3.2 自带的 NimBLE **不含 HID 服务**
 * （`components/bt/host/nimble/nimble/src/services/` 下无 `hid` 目录）。
 * ⇒ HID 只能走 **Bluedroid 的 `esp_hidd`**。所需 sdkconfig 已就位：
 *        CONFIG_BT_ENABLED=y
 *        CONFIG_BT_BLUEDROID_ENABLED=y
 *        CONFIG_BTDM_CTRL_MODE_BTDM=y        # 双模：HID 走 BLE，A2DP 走经典
 *        CONFIG_BT_CLASSIC_ENABLED=y         # A2DP 需要
 *        CONFIG_BT_BLE_ENABLED=y
 *        CONFIG_BT_HID_ENABLED=y
 *        CONFIG_BT_HID_DEVICE_ENABLED=y      # ★ 关键
 *        CONFIG_BT_A2DP_ENABLE=y
 *      （均已在 sdkconfig.defaults 中，并已实测生成到 sdkconfig）
 *
 * ── 实现步骤 ──────────────────────────────────────────────────────────────
 *   参考 IDF 官方示例（**926 + 1136 行的完整实现，直接照搬骨架**）：
 *     $IDF_PATH/examples/bluetooth/esp_hid_device/
 *       main/esp_hid_device_main.c   ← HID 报告与事件处理
 *       main/esp_hid_gap.c           ← GAP/广播/配对（可整文件复用）
 *   1. CMakeLists 的 REQUIRES 加 `esp_hid` 与 `bt`
 *   2. 准备 HID report map（鼠标 4 字节 + 键盘 8 字节），照抄示例的
 *      `s_ble_hid_param` 初始化块
 *   3. `esp_hidd_dev_init(&cfg, ESP_HID_TRANSPORT_BLE, hidd_event_cb, &hid_dev)`
 *   4. 发报告（第 2 个参数是 report_id，本设计只用 0）：
 *        esp_hidd_dev_input_set(hid_dev, 0, 0, buf, len);
 *      鼠标 buf = [buttons, dx, dy, wheel]（4 字节）
 *   5. 连接状态从回调 `ESP_HIDD_CONNECT_EVENT` / `ESP_HIDD_DISCONNECT_EVENT`
 *      更新到本文件的 `s_connected`
 *   6. ⚠️ dx/dy 是 **int8（-127~127）**：陀螺仪积分出的位移必须在应用层
 *      拆成多次发送，否则溢出跳变（`move_axis()` 已实现该拆分）。
 *
 * ── 与 A2DP 的共存 ────────────────────────────────────────────────────────
 *   `CONFIG_BTDM_CTRL_MODE_BTDM=y` 已开双模（HID 走 BLE，A2DP 走 BR/EDR）。
 *   代价：Flash/RAM 上升；且 2.4G 共存会与 WiFi 抢时隙（PICO 同时是网关）
 *   ⇒ `CONFIG_BT_BLUEDROID_ESP_COEX_VSC=y` 已开，仍需真机调优先级。
 *   若 RAM 吃紧，先关 A2DP 只留 BLE HID：`CONFIG_BT_A2DP_ENABLE=n`
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 初始化：建 GAP、设广播参数、注册两份报告描述符（鼠标 id0 + 键盘 id1） */
void hid_device_begin(void);

/** BLE 主机是否已连接 */
bool hid_device_connected(void);

/** 相对位移移动鼠标。⚠️ 内部需按 int8 范围拆分，见文件头说明 */
void hid_device_mouse_move(int16_t dx, int16_t dy);

/** 点击：0=左 1=右 2=中 */
void hid_device_mouse_click(uint8_t button);

/** 键盘：keycode 为 **HID Usage ID**（不是 ASCII），press=1 按下 / 0 抬起。
 *
 * ⚠️ HID 键盘报告是"当前按下的 6 个键"数组，不是按下/抬起事件：
 *    · 抬起必须清**对应槽位**，否则那个键会被主机认为一直按着（卡键）；
 *    · 同时最多 6 个普通键，超出会被明确拒绝（返回时打日志）；
 *    · 自动重复(typematic)由主机产生，所以全 0 的报告也必须发。
 *    以上逻辑在 `hid_keymap.c`，是**纯函数**，有 55 项宿主用例。
 *
 * 想打字符而不是按键位，用 `hid_keymap_from_ascii()`
 * （它会替你带上 Shift —— 'A' 与 'a' 是同一个 usage，差在修饰位）。 */
void hid_device_keyboard(uint8_t keycode, uint8_t press);

#ifdef __cplusplus
}
#endif

#endif /* HID_DEVICE_H */
