#pragma once
/**
 * @file usb_msc.h
 * @brief USB Mass Storage（U 盘模式）安全按需控制器
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 安全铁律（30s 开机抢烧窗口）
 * ══════════════════════════════════════════════════════════════════════════
 * 1. 开机默认绝不初始化 TinyUSB，保持原生 USB-Serial-JTAG（VID:PID 303A:1001）
 *    以保证任何时候上电都能在 30s 内抢烧固件，绝不自锁。
 * 2. 仅当用户主动触发（设置页或串口命令）调用 `usb_msc_enter()`，
 *    且开机已满 30 秒（`esp_timer_get_time() >= 30000000LL`）时，
 *    才卸载 FatFs、初始化裸 TF 卡并接管 USB PHY（GPIO19/20）枚举 U 盘。
 * 3. 退出 U 盘模式统一调用 `usb_msc_exit_and_reboot()`：卸载 TinyUSB 与裸卡，
 *    等待落盘稳定后执行 `esp_restart()`，重启后恢复原生 USB-Serial-JTAG
 *    并由系统重新挂载 FatFs 扫描新拷入的 MP3/壁纸。
 */

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 开机抢烧保护窗口（30 秒，微秒）*/
#define USB_MSC_GUARD_WINDOW_US  (30000000LL)

/** 当前是否处于 USB U 盘模式 */
bool usb_msc_is_active(void);

/**
 * 距离允许进入 U 盘模式还剩多少秒（向上取整）。
 * @return 0 表示已过 30s 保护窗口，可安全调用 usb_msc_enter()；1~30 表示尚在窗口内。
 */
uint32_t usb_msc_guard_remaining_sec(void);

/**
 * 进入 USB U 盘模式：
 * - 若开机未满 30s，立即返回 ESP_ERR_INVALID_STATE；
 * - 卸载本地 FatFs VFS，以裸块模式初始化 TF 卡（支持未格式化空卡）；
 * - 启动 TinyUSB MSC（仅 MSC，无 CDC），将 TF 卡暴露给 PC。
 */
esp_err_t usb_msc_enter(void);

/**
 * 安全退出 USB U 盘模式并重启：
 * - 卸载 TinyUSB 驱动与 MSC 存储句柄，释放裸卡与 SDMMC 宿主；
 * - 延时 300ms 等待主机识别断开与落盘稳定，随后调用 esp_restart()。
 * @return 若当前未处于 U 盘模式，返回 ESP_ERR_INVALID_STATE；成功时不会返回。
 */
esp_err_t usb_msc_exit_and_reboot(void);

/**
 * 轮询主机安全弹出 (Host-Eject) 自动退出事件（必须在主循环任务上下文调用，严禁在 TinyUSB 回调内直调重启）：
 * - 当检测到主机安全弹出后延时满 400ms 时，自动执行 `usb_msc_exit_and_reboot()` 返回 `true`；
 * - 平时未触发时立即返回 `false`（建议外层先判 `usb_msc_is_active()` 以零开销跳过）。
 */
bool usb_msc_poll_auto_exit(void);

#ifdef __cplusplus
}
#endif
