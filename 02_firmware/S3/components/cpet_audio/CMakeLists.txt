# cpet_audio —— TF 卡音频播放/录制（WAV / MP3）
#
# 依赖：cpet_core（HSPI 主端）、fatfs（SD 卡）、nvs（断点续播）
# 对外只暴露 include/cpet_audio.h，内部实现（minimp3、环形缓冲、节拍）不外泄。
idf_component_register(
    SRCS
        "cpet_audio.c"
        "third_party/minimp3/minimp3.c"
    INCLUDE_DIRS
        "include"
        "third_party/minimp3"
    REQUIRES
        cpet_core
        esp_timer
        nvs_flash
        fatfs
        esp_driver_i2s
        esp_driver_gpio
        esp_driver_spi
)
