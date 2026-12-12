/**
 * @file cpet_fs_compat.cpp
 * @brief 文件系统兼容垫层的实体定义与 `/ailib` (16MB `ai_lib` 分区) 挂载助手
 */
#include "cpet_fs_compat.h"

CpetLittleFS LittleFS;

extern "C" bool cpet_mount_ailib(size_t* out_total_kb, size_t* out_used_kb) {
    if (out_total_kb) *out_total_kb = 0;
    if (out_used_kb)  *out_used_kb  = 0;

    esp_vfs_littlefs_conf_t conf = {};
    conf.base_path              = "/ailib";
    conf.partition_label        = "ai_lib";
    conf.format_if_mount_failed = true;
    conf.dont_mount             = false;

    if (esp_vfs_littlefs_register(&conf) != ESP_OK) {
        return false;
    }
    size_t total_b = 0, used_b = 0;
    if (esp_littlefs_info("ai_lib", &total_b, &used_b) == ESP_OK) {
        if (out_total_kb) *out_total_kb = total_b / 1024;
        if (out_used_kb)  *out_used_kb  = used_b / 1024;
    }
    return true;
}
