/**
 * @file main.c
 * @brief Cyber-Pet PICO 网关启动与主循环 —— **ESP-IDF 版**
 *
 * 迁移自 Arduino/PlatformIO 的 `src/main.cpp`（33 行 `setup()/loop()`）。
 *
 * 🔴 本芯片是 **ESP32**（ESP32-PICO-MINI-02-N8R2），不是 ESP32-S3：
 *    · 双核 Xtensa LX6 @240MHz · 8MB Flash · **无 PSRAM** · 无原生 USB
 *    · 无线：WiFi + BLE（HID 鼠标/键盘）
 *
 * 职责（v29 架构）：
 *    · **联网**：S3 一切出网经本机代理（`HSPI_CMD_WRITE_NET_REQ`/`READ_NET_RESP`）
 *    · **传感器**：四颗挂在本地 `DPS_I2C`（QMI8658A/DPS310/QMC5883P/SHT40）
 *      ⇒ 它们的**待机命令只能由本机执行**（S3 无法直连）
 *    · **省电协调**：`HSPI_CMD_WRITE_POWER` 服务端（见 `hspi_slave.cpp`）
 *    · 本机由 S3 经 `TCA9534.P5` 控制电源；**它是最后一级省电才关**
 *
 * ⚠️ 未完成：BLE HID 与 A2DP 需按 IDF 的 `esp_hid` / `esp_a2dp` 重写
 *    （Arduino 的 `BLEDevice` / `ESP32-A2DP` API 不同），当前为占位。
 */

#include <stdio.h>
#include <string.h>

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "cpet_pins.h"
#include "gateway.h"
#include "hspi_slave.h"

/* ⚠️ 本文件是 **C**（`main.c`），不可包含 C++ 的 `cpet_compat.h`
 *    （它用到 <string> 与 class String）。C 侧只需 ESP-IDF 原生头。*/

static const char* TAG = "PICO";

/* gateway.cpp 提供 */
extern void gateway_hooks(GatewayHooks* out);

/* ══════════════════════════════════════════════════════════════════════════
 * 初始化
 * ══════════════════════════════════════════════════════════════════════════ */
static esp_err_t pico_init(void) {
    ESP_LOGI(TAG, "======== Cyber-Pet PICO 网关（ESP-IDF / v29）========");
    ESP_LOGI(TAG, "  芯片 ESP32 · 8MB Flash · 无 PSRAM · WiFi+BLE");

    /* ① 先在内部 DRAM 充裕时初始化 HSPI 从端并创建 6KB 栈任务（先于 BT/WiFi 分配） */
    static GatewayHooks s_gateway_hooks;
    memset(&s_gateway_hooks, 0, sizeof(s_gateway_hooks));
    gateway_hooks(&s_gateway_hooks);
    hspi_slave_init(&s_gateway_hooks);

    /* Core 1 专职实时外设与 HSPI 从端（prio 6 > loop/net prio 4），避免 Core 0 WiFi/BT 抢占 500us 窗口 */
    BaseType_t rc = xTaskCreatePinnedToCore(
        task_hspi_slave, "hspi_slave", 6144, NULL, 6, NULL, 1);
    if (rc != pdPASS) {
        ESP_LOGE(TAG, "❌ 创建 task_hspi_slave 失败 (rc=%d, free_int=%u)",
                 (int)rc, (unsigned)esp_get_free_internal_heap_size());
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "✅ HSPI 从端任务已启动（Core1 prio=6 stack=6144 B）");

    /* ② 业务层（传感器 I2C / BT-A2DP / WiFi / 事件环 / 网络代理）*/
    gateway_setup();

    BaseType_t nrc = xTaskCreatePinnedToCore(
        gateway_net_task, "pico_net", 8192, NULL, 4, NULL, 1);
    if (nrc != pdPASS) {
        ESP_LOGE(TAG, "❌ 创建 gateway_net_task 失败 (rc=%d)", (int)nrc);
    }

    return ESP_OK;
}

/* ══════════════════════════════════════════════════════════════════════════
 * 主循环（事件唤醒 + 自适应休眠：空闲 50ms，活动 10ms）
 * ══════════════════════════════════════════════════════════════════════════ */
static void pico_loop_task(void* arg) {
    (void)arg;
    gateway_set_loop_task(xTaskGetCurrentTaskHandle());
    while (1) {
        gateway_loop();     /* 传感器轮询 / GNSS 解析 / IO / A2DP 空闲管理 */
        uint32_t wait_ms = gateway_loop_wait_ms();
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms));
    }
}

void app_main(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    ESP_LOGI(TAG, "CPU 固定 160MHz (DFS=OFF, Tickless=OFF, 减少 BBPLL 切换与发热)");

    if (pico_init() != ESP_OK) {
        ESP_LOGE(TAG, "❌ 初始化失败，进入降级模式（仅日志）");
    }

    xTaskCreatePinnedToCore(pico_loop_task, "pico_loop", 8192, NULL, 4, NULL, 1);
    ESP_LOGI(TAG, "启动完成");
}
