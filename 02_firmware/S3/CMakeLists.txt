# ════════════════════════════════════════════════════════════════════════════
# Cyber-Pet 掌机 · S3 主脑 —— ESP-IDF 工程（v29 / TG28-ESP）
#
# 🔴 迁移说明（PlatformIO + Arduino → **纯 ESP-IDF**）
#   · 目的：**为后续 ESP32-P4 迁移打基础** —— P4 只支持 ESP-IDF，不支持 Arduino
#   · 本工程不再使用 `framework = arduino`；全部改用 ESP-IDF 原生 API：
#       Arduino.h   → esp_log.h / freertos / driver/gpio.h
#       Wire.h      → driver/i2c_master.h（IDF 5.x 新 API）
#       Serial      → ESP_LOGI/W/E
#       millis()    → esp_timer_get_time()/1000
#       delay()     → vTaskDelay(pdMS_TO_TICKS())
#       setup/loop  → app_main()
#       SD_MMC      → esp_vfs_fat_sdmmc
#       ArduinoJson → 仍可用（idf_component.yml 拉 bblanchon/ArduinoJson）
#   · 组件划分：components/ 下按职责拆；main/ 只放启动与编排
# ════════════════════════════════════════════════════════════════════════════
cmake_minimum_required(VERSION 3.16)

# 目标切换预留：代码内按 CPET_TARGET_P4 分支（P4 迁移时 -DCPET_TARGET_P4=ON）
option(CPET_TARGET_P4 "Build for ESP32-P4 instead of ESP32-S3" OFF)

# cpet_audio 为 bringup 侧旧封装（依赖 main/es7210.h 且与 cpet_player 重复 minimp3），
# 产品主干使用 cpet_player + cpet_app，故排除自动扫描。
set(EXCLUDE_COMPONENTS cpet_audio)

# 离线接入 LVGL 8.4（复用 bringup 已下载组件，绝不改坏原目录或依赖外网）
list(APPEND EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../bringup/bringup_s3_v55/managed_components/lvgl__lvgl")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(cyber_pet_s3)

# 将 LVGL 对象/样式动态内存分配统一切到 PSRAM 优先（释放内部 DRAM）
idf_component_get_property(_cpet_lvgl_lib lvgl__lvgl COMPONENT_LIB)
if(_cpet_lvgl_lib)
    target_include_directories(${_cpet_lvgl_lib} PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/main/ui_lvgl"
    )
    target_link_libraries(${_cpet_lvgl_lib} PRIVATE idf::heap)
    target_compile_definitions(${_cpet_lvgl_lib} PUBLIC
        "LV_MEM_CUSTOM_ALLOC=cpet_lv_malloc"
        "LV_MEM_CUSTOM_REALLOC=cpet_lv_realloc"
        "LV_MEM_CUSTOM_FREE=cpet_lv_free"
    )
endif()
