#pragma once
/**
 * @file sd_card.h
 * @brief TF 卡（SDMMC 4-bit）挂载 —— ESP-IDF
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 硬件（v29 权威，见 cpet_pins.h）
 * ══════════════════════════════════════════════════════════════════════════
 *   CLK = GPIO3   CMD = GPIO6   D0 = GPIO7
 *   D1  = GPIO8   D2  = GPIO38  D3 = GPIO4
 *   每根线**串 22Ω**（不可作他用）
 *
 * ⚠️ 与 S3 内部 Flash/PSRAM 无冲突：GPIO33~37 是 Octal PSRAM（不可用），
 *    而 SDMMC 用的是 3/4/6/7/8/38 —— 均在可用区。
 *
 * 用途：MP3/图片等资源、AI 程序与日志的归档。
 *   （AI 程序的**活动副本**走 LittleFS 分区，见 program_store）
 *
 * ⚠️ 省电：卡在不使用时挂载态仍耗电（~0.2~1mA）。
 *    省电层 L2 起应 `sd_card_unmount()`；L3 不再挂载。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "sdmmc_cmd.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 挂载点（VFS 路径）*/
#define CPET_SD_MOUNT   "/sdcard"

/**
 * 挂载 TF 卡（4-bit SDMMC，默认 20MHz）。
 * 需在 `cpet_i2c_init()` 之后（会先给卡供电/断电重试）。
 * @return ESP_OK 成功；ESP_ERR_NOT_FOUND 无卡；其他见 esp_err_to_name()
 */
esp_err_t sd_card_mount(void);

/** 卸载（省电；会同步 FAT 并释放 VFS）*/
esp_err_t sd_card_unmount(void);

/** 当前是否已挂载 */
bool sd_card_mounted(void);

/** 容量信息（KB）；未挂载返回 false */
bool sd_card_info(uint64_t* total_kb, uint64_t* free_kb);

/**
 * 掉电安全写入：先写 `.tmp` 再 rename。
 * @param path 挂载点内的绝对路径（含 /sdcard 前缀）
 */
esp_err_t sd_card_write_atomic(const char* path, const void* data, size_t len);

/** 标记 TF 卡当前由 USB MSC 接管（期间禁止本地 FatFs 抢占挂载）*/
void sd_card_set_via_msc(bool on);

/** 当前是否处于 USB MSC 接管态 */
bool sd_card_is_via_msc(void);

/** 获取当前已挂载的 sdmmc_card_t 句柄（未挂载返回 NULL）*/
sdmmc_card_t* sd_card_get_card(void);

/**
 * 为 USB MSC 裸块模式初始化 TF 卡（不挂 FatFs，支持未格式化/空卡）。
 * 会先卸载已有的 FatFs 挂载，再按 4bit@20M -> 1bit@20M -> 1bit@400k_pu -> 1bit@400k_nopu 探测。
 * @param out_card 输出初始化完成的 sdmmc_card_t 指针（内部持有，由 sd_card_unmount_raw_for_msc 释放）
 */
esp_err_t sd_card_mount_raw_for_msc(sdmmc_card_t** out_card);

/** 释放 USB MSC 裸块模式的 sdmmc_card_t 与 SDMMC 宿主，并清除 via_msc 标记 */
esp_err_t sd_card_unmount_raw_for_msc(void);

/** 兼容旧接口：等价于 sd_card_mount_raw_for_msc */
esp_err_t sd_card_init_only(sdmmc_card_t** out);

#ifdef __cplusplus
}
#endif
