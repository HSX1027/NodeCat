/**
 * @file usb_msc.c
 * @brief USB Mass Storage（U 盘模式）安全按需实现
 */

#include "usb_msc.h"
#include "sd_card.h"

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "tinyusb.h"
#include "tusb_msc_storage.h"

static const char* TAG = "USB_MSC";

/* log_guard.c 提供的控制台挂起接口：接管 USB PHY 后挂起 stdout/stderr 防阻塞 */
extern void cpet_log_guard_set_suspend(bool suspend);

static volatile bool s_msc_active = false;
static volatile bool s_host_eject_req = false;
static int64_t       s_msc_enter_us = 0;
static int64_t       s_host_eject_us = 0;

static void on_msc_mount_changed(tinyusb_msc_event_t *event)
{
    if (!event || !s_msc_active) {
        return;
    }
    if (event->type == TINYUSB_MSC_EVENT_MOUNT_CHANGED &&
        event->mount_changed_data.is_mounted) {
        const int64_t now_us = esp_timer_get_time();
        /* 过滤进入 MSC 后前 5s 的 USB 枚举 Bus Reset / Suspend 抖动，仅置标志不直接卸载驱动 */
        if ((now_us - s_msc_enter_us) >= 5000000LL) {
            s_host_eject_us = now_us;
            s_host_eject_req = true;
        }
    }
}

bool usb_msc_is_active(void)
{
    return s_msc_active;
}

uint32_t usb_msc_guard_remaining_sec(void)
{
    int64_t now_us = esp_timer_get_time();
    if (now_us >= USB_MSC_GUARD_WINDOW_US) {
        return 0;
    }
    int64_t rem_us = USB_MSC_GUARD_WINDOW_US - now_us;
    return (uint32_t)((rem_us + 999999LL) / 1000000LL);
}

esp_err_t usb_msc_enter(void)
{
    if (s_msc_active) {
        return ESP_OK;
    }

    uint32_t rem_s = usb_msc_guard_remaining_sec();
    if (rem_s > 0) {
        ESP_LOGW(TAG, "开机 30s 抢烧窗口保护中，拒绝进入 U 盘模式（剩余 %u 秒）", (unsigned)rem_s);
        return ESP_ERR_INVALID_STATE;
    }

    ESP_LOGI(TAG, "准备进入 USB U 盘模式：卸载 FatFs 并初始化裸 TF 卡...");
    sd_card_unmount();

    sdmmc_card_t* card = NULL;
    esp_err_t err = sd_card_mount_raw_for_msc(&card);
    if (err != ESP_OK || !card) {
        ESP_LOGE(TAG, "裸 TF 卡初始化失败（%s）", esp_err_to_name(err));
        sd_card_unmount_raw_for_msc();
        return (err == ESP_OK) ? ESP_ERR_NOT_FOUND : err;
    }

    const tinyusb_msc_sdmmc_config_t msc_cfg = {
        .card = card,
        .callback_mount_changed = on_msc_mount_changed,
        .callback_premount_changed = NULL,
        .mount_config = {
            .format_if_mount_failed = false,
            .max_files = 4,
            .allocation_unit_size = 16 * 1024,
        },
    };
    err = tinyusb_msc_storage_init_sdmmc(&msc_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb_msc_storage_init_sdmmc 失败（%s）", esp_err_to_name(err));
        sd_card_unmount_raw_for_msc();
        return err;
    }

    /* 标记由 MSC 独占 TF 卡；切 USB PHY 前挂起 USB-Serial-JTAG 控制台防写阻塞 */
    sd_card_set_via_msc(true);
    ESP_LOGI(TAG, "正在切换 USB PHY 至 TinyUSB MSC（此后原生串口暂停）...");
    vTaskDelay(pdMS_TO_TICKS(50));
    cpet_log_guard_set_suspend(true);

    const tinyusb_config_t tusb_cfg = {
        .device_descriptor = NULL,        /* 使用 Kconfig 默认描述符 */
        .string_descriptor = NULL,        /* CyberPet / CYBERPET */
        .string_descriptor_count = 0,
        .external_phy = false,            /* S3 内置 USB PHY（GPIO19/20） */
        .configuration_descriptor = NULL, /* 仅 MSC，无 CDC */
        .self_powered = false,
        .vbus_monitor_io = -1,
    };
    err = tinyusb_driver_install(&tusb_cfg);
    if (err != ESP_OK) {
        cpet_log_guard_set_suspend(false);
        tinyusb_msc_storage_deinit();
        sd_card_unmount_raw_for_msc();
        ESP_LOGE(TAG, "tinyusb_driver_install 失败（%s）", esp_err_to_name(err));
        return err;
    }

    s_host_eject_req = false;
    s_host_eject_us = 0;
    s_msc_enter_us = esp_timer_get_time();
    s_msc_active = true;
    return ESP_OK;
}

esp_err_t usb_msc_exit_and_reboot(void)
{
    if (!s_msc_active) {
        return ESP_ERR_INVALID_STATE;
    }

    s_msc_active = false;
    s_host_eject_req = false;

    /* 顺序：先停 TinyUSB 任务并释放 USB PHY，再释放 MSC 存储句柄，最后释放裸卡与 SDMMC 宿主 */
    (void)tinyusb_driver_uninstall();
    tinyusb_msc_storage_deinit();
    (void)sd_card_unmount_raw_for_msc();

    /* 等待 PC 宿主识别安全断开与落盘稳定，随后重启恢复原生 USB-Serial-JTAG + FatFs 扫描 */
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();

    /* 不会到达此处 */
    return ESP_OK;
}

bool usb_msc_poll_auto_exit(void)
{
    if (!s_msc_active || !s_host_eject_req) {
        return false;
    }
    if ((esp_timer_get_time() - s_host_eject_us) < 400000LL) {
        return false;
    }
    s_host_eject_req = false;
    ESP_LOGI(TAG, "[USB_MSC] 检测到主机安全弹出，自动退出并重启");
    (void)usb_msc_exit_and_reboot();
    return true;
}
