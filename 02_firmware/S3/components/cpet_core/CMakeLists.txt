# ════════════════════════════════════════════════════════════════════════════
# cpet_core —— 硬件抽象核心（ESP-IDF · v29）
#   含：引脚定义 / I2C 总线 / TCA9534 / TG28 PMIC / 省电状态机 / HSPI 主端
# ════════════════════════════════════════════════════════════════════════════
idf_component_register(
    SRCS
        "cpet_i2c.c"
        "tca9534.c"
        "pmic_tg28.c"
        "pmic_tg29.c"
        "power_mgr.c"
        "hspi_master.c"
    INCLUDE_DIRS
        "include"
    REQUIRES
        driver
        esp_timer
        esp_driver_gpio
        esp_driver_i2c
        esp_driver_spi
)

# 跨工程共享协议头（Shared_Protocol/hspi_protocol.h）—— hspi_master.h 依赖它
target_include_directories(${COMPONENT_LIB} PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/../../../shared_protocol")

# IDF 5.5 不再传递 esp_timer.h
target_compile_options(${COMPONENT_LIB} PRIVATE -include esp_timer.h)
