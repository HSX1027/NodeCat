# ════════════════════════════════════════════════════════════════════════════
# main —— 启动与编排（ESP-IDF · v29 / TG28-ESP）
#
# 依赖：cpet_core（引脚 / I2C / TCA9534 / PMIC / 省电 / HSPI 主端）
#       cpet_app （上层业务：规则引擎 / 沙箱 / 生命系统 / UI / 音频）
# 本层：HAL + 屏驱动 + 音频驱动 + app_main
# ════════════════════════════════════════════════════════════════════════════
idf_component_register(
    SRCS
        "main.c"
        "sw_i2c.c"
        "log_guard.c"
        "hal_s3.c"
        "hal_bridge.cpp"
        "cpet_app_glue.cpp"
        "amoled_co5300.c"
        "es7210.c"
        "i2s_in.c"
        "cst820.c"
        "sd_card.c"
        "usb_msc.c"
        "ui_lvgl_port.c"
        "cpet_font_pack.c"
        "ui_lvgl/ui_theme_ds.c"
        "ui_lvgl/ui_lvgl_app.c"
        "ui_lvgl/cpet_wallpapers.c"
        "ui_lvgl/cpet_line_cat.c"
        "ui_lvgl/cpet_boot_anim.c"
        "ui_lvgl/page_welcome.c"
        "ui_lvgl/page_companion.c"
        "ui_lvgl/page_desktop.c"
        "ui_lvgl/page_wallpaper.c"
        "ui_lvgl/page_home.c"
        "ui_lvgl/page_music.c"
        "ui_lvgl/page_ai_lab.c"
        "ui_lvgl/page_settings.c"
        "ui_lvgl/page_status.c"
        "ui_lvgl/page_radar.c"
        "ui_lvgl/overlay_lock.c"
        "ui_lvgl/overlay_poke.c"
        "ui_lvgl/overlay_skill_stage.c"
        "ui_lvgl/skill_canvas_fx.c"
        "ui_lvgl/fonts/cpet_font_icons_20.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        cpet_core
        cpet_app
        cpet_player
        lvgl__lvgl
        bblanchon__arduinojson
        esp_lcd
        espressif__esp_lcd_co5300
        espressif__esp_tinyusb
        espressif__tinyusb
        driver
        esp_timer
        nvs_flash
        fatfs
        sdmmc
        esp_driver_sdmmc
        esp_driver_gpio
        esp_driver_i2s
        esp_driver_spi
        esp_driver_i2c
        esp_partition
        esp_pm
    )

# IDF 5.5 不再传递 esp_timer.h
target_compile_options(${COMPONENT_LIB} PRIVATE -include esp_timer.h)

# 防阻塞日志保护：仅在 USB 无对端或主动挂起时丢弃 stdout/stderr
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=_write_r")
