# ════════════════════════════════════════════════════════════════════════════
# Cyber-Pet 掌机 · PICO 网关 —— ESP-IDF 工程
#
# 🔴 与 S3 主脑的关键差异：
#   · 芯片是 **ESP32**（ESP32-PICO-MINI-02-N8R2），**不是 ESP32-S3**
#     ⇒ 目标 esp32 / 无 8MB Octal PSRAM / 无原生 USB / 用经典 BT 栈
#   · PICO 承担**联网**（WiFi + BLE），S3 一切出网经它代理
#   · 它是**最后一级省电**才关（关 = 断网，只留手表基础功能）
#
# 迁移说明（PlatformIO+Arduino → 纯 ESP-IDF）：
#   与 S3 一致的机械替换：Arduino.h→esp_log.h / Wire.h→driver/i2c_master.h /
#   Serial→ESP_LOG / setup+loop→app_main
#   ⚠️ BLE(HID) 与 A2DP 在 IDF 上用 **esp_hid / esp_a2dp**（Bluedroid 或 NimBLE），
#      与 Arduino 的 `BLEDevice` / `ESP32-A2DP` 是不同 API，需按组件重写。
#      ⇒ 这两块在迁移中先以 stub 占位（见 main/hid_device.c 注释）。
# ════════════════════════════════════════════════════════════════════════════
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(cyber_pet_pico)
