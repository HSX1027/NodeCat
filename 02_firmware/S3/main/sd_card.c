/**
 * @file sd_card.c
 * @brief TF 卡（SDMMC 4-bit）挂载实现 —— ESP-IDF
 */

#include "sd_card.h"
#include "cpet_pins.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>      /* fsync / fileno */

#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "SD";

static sdmmc_card_t* s_card = NULL;      /* FatFs 挂载态句柄 */
static bool          s_mounted = false;
static sdmmc_card_t* s_msc_card = NULL;  /* USB MSC 裸块模式句柄 */

/* ══════════════════════════════════════════════════════════════════════════
 * 挂载
 * ══════════════════════════════════════════════════════════════════════════ */
/* U 盘模式：裸卡由 TinyUSB MSC 独占，期间禁止本地 FatFs 抢占挂载。 */
static volatile bool g_sd_via_msc = false;

void sd_card_set_via_msc(bool on) { g_sd_via_msc = on; }
bool sd_card_is_via_msc(void) { return g_sd_via_msc; }

esp_err_t sd_card_mount(void) {
    if (g_sd_via_msc) return ESP_OK;   /* 当前由 USB MSC 独占 */
    if (s_mounted) return ESP_OK;

    /* 多配置探测：每档都打印结果，方便一眼看出是"卡没接触"还是"模式不对"。
     * 顺序：4bit/20MHz -> 1bit/20MHz -> 1bit/400kHz(内部上拉) -> 1bit/400kHz(无内部上拉)
     * 注意：每次失败后要 sdmmc_host_deinit()，否则下一次 init_slot 会 INVALID_STATE。 */
    typedef struct {
        const char* name;
        int width;
        int khz;
        bool pullup;
    } sd_try_t;
    static const sd_try_t tries[] = {
        { "4bit@20M",       4, 20000, true  },
        { "1bit@20M",       1, 20000, true  },
        { "1bit@400k_pu",   1,   400, true  },
        { "1bit@400k_nopu", 1,   400, false },
    };

    esp_vfs_fat_sdmmc_mount_config_t mcfg = { 0 };
    mcfg.format_if_mount_failed = false;   /* 绝不自动格式化用户卡 */
    mcfg.max_files              = 8;
    mcfg.allocation_unit_size   = 16 * 1024;
    mcfg.disk_status_check_enable = true;

    ESP_LOGI(TAG, "探测 TF 卡（CLK=%d CMD=%d D0=%d D1=%d D2=%d D3=%d）",
             CPET_SDMMC_CLK_GPIO, CPET_SDMMC_CMD_GPIO, CPET_SDMMC_D0_GPIO,
             CPET_SDMMC_D1_GPIO, CPET_SDMMC_D2_GPIO, CPET_SDMMC_D3_GPIO);

    esp_err_t last = ESP_FAIL;
    for (size_t n = 0; n < sizeof(tries) / sizeof(tries[0]); n++) {
        sdmmc_host_t host = SDMMC_HOST_DEFAULT();
        host.max_freq_khz = tries[n].khz;

        sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
        slot.width = tries[n].width;
        slot.clk   = (gpio_num_t)CPET_SDMMC_CLK_GPIO;
        slot.cmd   = (gpio_num_t)CPET_SDMMC_CMD_GPIO;
        slot.d0    = (gpio_num_t)CPET_SDMMC_D0_GPIO;
        slot.d1    = (gpio_num_t)CPET_SDMMC_D1_GPIO;
        slot.d2    = (gpio_num_t)CPET_SDMMC_D2_GPIO;
        slot.d3    = (gpio_num_t)CPET_SDMMC_D3_GPIO;
        slot.flags = tries[n].pullup ? SDMMC_SLOT_FLAG_INTERNAL_PULLUP : 0;

        s_card = NULL;
        esp_err_t e = esp_vfs_fat_sdmmc_mount(CPET_SD_MOUNT, &host, &slot, &mcfg, &s_card);
        printf("@T SD TRY %s err=%s\n", tries[n].name, esp_err_to_name(e));
        if (e == ESP_OK) {
            s_mounted = true;
            sdmmc_card_print_info(stdout, s_card);
            uint64_t total = 0, free_kb = 0;
            if (sd_card_info(&total, &free_kb)) {
                ESP_LOGI(TAG, "已挂载 %s：总量 %llu MB / 可用 %llu MB",
                         CPET_SD_MOUNT, total / 1024, free_kb / 1024);
            }
            return ESP_OK;
        }
        last = e;
        vTaskDelay(pdMS_TO_TICKS(30));
        sdmmc_host_deinit();      /* 关键：失败后释放，否则下一次 init 会失败 */
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    ESP_LOGW(TAG, "四种配置都失败（最后错误 %s）—— 卡不在位/接触不良/卡坏/线序问题",
             esp_err_to_name(last));
    return ESP_ERR_NOT_FOUND;
}

esp_err_t sd_card_unmount(void) {
    if (!s_mounted) return ESP_OK;
    esp_err_t e = esp_vfs_fat_sdcard_unmount(CPET_SD_MOUNT, s_card);
    s_card = NULL;
    s_mounted = false;
    ESP_LOGI(TAG, "已卸载 TF 卡（省电）");
    return e;
}

bool sd_card_mounted(void) { return s_mounted; }

bool sd_card_info(uint64_t* total_kb, uint64_t* free_kb) {
    if (!s_mounted) return false;
    FATFS* fs = NULL;
    DWORD free_clusters = 0;
    if (f_getfree("0:", &free_clusters, &fs) != FR_OK) return false;
    if (total_kb) {
        *total_kb = (uint64_t)(fs->n_fatent - 2) * fs->csize * 512 / 1024;  /* KB */
    }
    if (free_kb) {
        *free_kb = (uint64_t)free_clusters * fs->csize * 512 / 1024;
    }
    return true;
}

/* ══════════════════════════════════════════════════════════════════════════
 * 掉电安全写入（与 program_store 的 LittleFS 策略一致）
 * ══════════════════════════════════════════════════════════════════════════ */
esp_err_t sd_card_write_atomic(const char* path, const void* data, size_t len) {
    if (!s_mounted) return ESP_ERR_INVALID_STATE;
    if (!path || !data) return ESP_ERR_INVALID_ARG;

    char tmp[300];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);

    FILE* f = fopen(tmp, "wb");
    if (!f) { ESP_LOGE(TAG, "无法写 %s", tmp); return ESP_FAIL; }

    size_t w = fwrite(data, 1, len, f);
    fflush(f);
    fsync(fileno(f));
    fclose(f);

    if (w != len) {
        remove(tmp);
        ESP_LOGE(TAG, "写入不完整（%u/%u）", (unsigned)w, (unsigned)len);
        return ESP_FAIL;
    }

    remove(path);                 /* FAT 的 rename 不覆盖 */
    if (rename(tmp, path) != 0) {
        remove(tmp);
        ESP_LOGE(TAG, "rename 失败");
        return ESP_FAIL;
    }
    return ESP_OK;
}

/* 供 USB MSC 使用：把 sdmmc 卡句柄暴露出去（MSC 需要裸块访问） */
sdmmc_card_t* sd_card_get_card(void)
{
    return s_card ? s_card : s_msc_card;
}

/* 为 USB MSC 裸块模式初始化 SD 卡（不挂 FatFs，支持未格式化/空 128MB 卡）。
 * 背景：esp_vfs_fat_sdcard_unmount() 会 free 掉 card，拿它去 MSC 就是野指针。 */
esp_err_t sd_card_mount_raw_for_msc(sdmmc_card_t** out_card)
{
    if (!out_card) return ESP_ERR_INVALID_ARG;
    *out_card = NULL;

    if (s_msc_card) {
        *out_card = s_msc_card;
        return ESP_OK;
    }

    /* 如果 FatFs 已经挂着，先正常卸载（会释放 VFS 与旧 card），再低层重新初始化 */
    if (s_mounted) {
        sd_card_unmount();
    }

    static const struct {
        const char* name;
        int width;
        int khz;
        bool pullup;
    } tries[] = {
        { "4bit@20M",       4, 20000, true  },
        { "1bit@20M",       1, 20000, true  },
        { "1bit@400k_pu",   1,   400, true  },
        { "1bit@400k_nopu", 1,   400, false },
    };

    esp_err_t last = ESP_FAIL;
    for (size_t n = 0; n < sizeof(tries) / sizeof(tries[0]); n++) {
        sdmmc_host_t host = SDMMC_HOST_DEFAULT();
        host.max_freq_khz = tries[n].khz;

        sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
        slot.width = tries[n].width;
        slot.clk   = (gpio_num_t)CPET_SDMMC_CLK_GPIO;
        slot.cmd   = (gpio_num_t)CPET_SDMMC_CMD_GPIO;
        slot.d0    = (gpio_num_t)CPET_SDMMC_D0_GPIO;
        slot.d1    = (gpio_num_t)CPET_SDMMC_D1_GPIO;
        slot.d2    = (gpio_num_t)CPET_SDMMC_D2_GPIO;
        slot.d3    = (gpio_num_t)CPET_SDMMC_D3_GPIO;
        slot.flags = tries[n].pullup ? SDMMC_SLOT_FLAG_INTERNAL_PULLUP : 0;

        esp_err_t e = sdmmc_host_init();
        if (e == ESP_OK) {
            e = sdmmc_host_init_slot(SDMMC_HOST_SLOT_1, &slot);
        }
        if (e == ESP_OK) {
            sdmmc_card_t* card = (sdmmc_card_t*)calloc(1, sizeof(sdmmc_card_t));
            if (!card) {
                e = ESP_ERR_NO_MEM;
            } else {
                e = sdmmc_card_init(&host, card);
                if (e == ESP_OK) {
                    s_msc_card = card;
                    *out_card = card;
                    ESP_LOGI(TAG, "MSC 裸卡初始化成功：%s（sectors=%u, sector_size=%u）",
                             tries[n].name,
                             (unsigned)card->csd.capacity,
                             (unsigned)card->csd.sector_size);
                    return ESP_OK;
                }
                free(card);
            }
        }
        ESP_LOGW(TAG, "MSC 裸卡探测 %s 失败：%s", tries[n].name, esp_err_to_name(e));
        sdmmc_host_deinit();
        vTaskDelay(pdMS_TO_TICKS(30));
        last = e;
    }
    return last;
}

esp_err_t sd_card_unmount_raw_for_msc(void)
{
    if (s_msc_card) {
        free(s_msc_card);
        s_msc_card = NULL;
        sdmmc_host_deinit();
        ESP_LOGI(TAG, "已释放 MSC 裸卡与 SDMMC 宿主");
    }
    g_sd_via_msc = false;
    return ESP_OK;
}

esp_err_t sd_card_init_only(sdmmc_card_t** out)
{
    return sd_card_mount_raw_for_msc(out);
}
