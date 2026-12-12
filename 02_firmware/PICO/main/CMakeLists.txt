# ════════════════════════════════════════════════════════════════════════════
# main —— PICO 网关启动与编排（ESP-IDF）
#
# 🔴 **状态：迁移进行中（WIP），尚未编译通过**
#
# 已完成：
#   · IDF 工程骨架（CMakeLists / sdkconfig.defaults(esp32) / partitions.csv）
#   · Arduino 兼容垫层（cpet_compat / cpet_string / cpet_net_compat）复用自 S3
#   · 文件迁移：gateway / hspi_slave / sensors / a2dp_source / hid_device
#   · 引脚表 Pins.h -> cpet_pins.h
#   · ArduinoJson 7.4.3 经组件管理器拉取成功
#   · `idf.py set-target esp32` 通过
#
# 待完成（当前编译错误，逐条列出以免被误认为已完成）：
#   1. `Wire` 对象缺失  -> 需移植 S3 的 cpet_i2c 到本工程作 I2C 垫层
#   2. `HardwareSerial` -> 需为 GNSS（ATGM336H）提供 UART 垫层
#   3. WiFi 命名不匹配  -> gateway.cpp 用 WL_CONNECTED/HTTPClient，
#                          而 cpet_net_compat.h 是 CPET_WL_CONNECTED/CpetHTTPClient。
#                          **且 PICO 是联网网关，WiFi 必须用 esp_wifi 真移植，不能长期 stub**
#   4. `VCC_SENSOR_CE` 残留 -> v29 已删除该宏（传感器改由 PMIC ALDO1/ALDO2 供电）
#   5. `atan2f` / `PI`  -> 需 math.h 与 Arduino 常量
#   6. `-Werror=misleading-indentation` 等 -> 已在本文件降级
# ════════════════════════════════════════════════════════════════════════════
idf_component_register(
    SRCS
        "main.c"
        "pico_net.c"
        "pico_prov.c"
        "pico_asr.cpp"
        "cpet_compat.cpp"
        "cpet_hw_compat.cpp"
        "cpet_net_compat.cpp"
        "gateway.cpp"
        "hspi_slave.cpp"
        "a2dp_source.cpp"
        "hid_device.cpp"
        "esp_hid_gap.c"
        "ws2812_rmt.c"
        "ws2812_encode.c"
        "hid_keymap.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        driver
        esp_timer
        nvs_flash
        esp_wifi
        esp_event
        esp_netif
        esp_http_client
        esp-tls
        esp_http_server
        bt
        esp_hid
        esp_driver_gpio
        esp_driver_spi
        esp_driver_i2c
        # MIG(ML-0266): WS2812 走 RMT（ws2812_rmt.c）。刻意**不**引
        # espressif/led_strip 外部组件：本项目要求构建不依赖网络，
        # 而 WS2812B 的位编码就是 4 个 tick 常量（见 ws2812_encode.h）。
        esp_driver_rmt
        json
        bblanchon__arduinojson
)

# 迁移期放宽的告警（同 S3 的 cpet_app）
target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wno-error=misleading-indentation
    -Wno-error=unused-variable
    -Wno-error=unused-but-set-variable
    # format-truncation：WiFi SSID 规范上限即 **32 字节**、密码上限 64 字节，
    # 而 pico_net.c 用 64/64 的缓冲暂存（便于 NVS 读写），snprintf 截断是
    # **预期行为**且安全（wifi_config_t 的字段本身就是 32/64 字节）。
    # 编译器无法从类型上证明，故降级为警告。
    -Wno-error=format-truncation
    -Wno-error=sign-compare
    -Wno-error=format=
    -Wno-error=unused-value
)

# ArduinoJson 配置（同 S3：避免 ARDUINO_STRING/STD_STRING 探测冲突）
target_compile_definitions(${COMPONENT_LIB} PUBLIC
    ARDUINOJSON_ENABLE_STD_STRING=1
    ARDUINOJSON_ENABLE_ARDUINO_STRING=0
    ARDUINOJSON_ENABLE_STD_STREAM=0
    ARDUINOJSON_ENABLE_PROGMEM=0
)

# 跨工程共享协议头（Shared_Protocol/hspi_protocol.h）
target_include_directories(${COMPONENT_LIB} PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/../../shared_protocol")
