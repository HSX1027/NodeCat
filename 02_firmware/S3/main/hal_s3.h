#pragma once
/**
 * @file hal_s3.h
 * @brief S3 主脑硬件抽象层（ESP-IDF 版 · v29 / TG28-ESP）
 *
 * 职责：把「省电状态机」与具体驱动解耦 —— `power_mgr` 只认这里注入的钩子。
 *
 * 🔴 AI 编程界线：
 *   `hal_system_action()` 是**沙箱可调用**的入口 ⇒ 它**最多到 L3**（断网省电），
 *   **绝不能到 L4 关机**。L4 只在 `power_mgr_off()`（不在 HAL 接口上）。
 *   配合 PMIC 层 `REG22H[1]=0`（关掉 TG28 默认开启的长按关机）双重保障。
 */

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "power_mgr.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 供 `power_mgr` 注入的钩子（签名与 `power_hooks_t` 一致）*/
bool hal_sensors_standby(void);   /* 经 HSPI 请 PICO 把四颗传感器置待机 */
bool hal_sensors_active(void);
bool hal_panel_sleep(bool on);    /* 屏 SLPIN/SLPOUT（保留电源）*/
void hal_panel_backlight(uint8_t level);
bool hal_audio_standby(bool on);  /* ES7210 软件 power-down（**不动 BLDO2**）*/
void hal_before_poweroff(void);
/** v0.10.6: 触摸唤醒 —— `hal_before_poweroff()` 里 cst820_sleep() 的另一半 */
void hal_touch_resume(void);

/* 主循环调用 */
void hal_poll_keys(void);         /* 读 KEY1~KEY4（TCA9534），20ms 去抖 */
void hal_poll(uint32_t now_ms);   /* 内务：震动超时 / 定时器 */

/* MIG(ML-0274)：按键**按下跳变**的回调挂点。
 *
 * 为什么需要它（实测缺口）：`hal_poll_keys()` 原来只更新 `s_keys[]` 并打印一句
 * "占位：接 io_engine"。于是：
 *   · DSL 程序**能用** `input(KEY1)` 轮询按键（读的是 s_keys，是好的）；
 *   · 但规则引擎的 `key_press` 触发器**永远收不到事件** ——
 *     AI 写的"按 KEY1 闪灯"规则**在真机上永远不会触发**，而且不报任何错。
 * 自编程最核心的诉求就是"按键→动作"，这条断链让一半的规则模式形同虚设。
 *
 * 为什么不直接在 hal_s3.c 里调 io_engine：本文件是 **C**，而 io_engine 是 C++
 * 且属于业务层。驱动层反过来依赖业务层会把"唯一能力面"的边界搅乱。
 * 所以这里只提供一个**C 回调挂点**，由上层（hal_bridge.cpp）注入，
 * 与触摸走的 `cpet_hal_poll_touch()` 是同一种分层方式。
 *
 * @param key_index 0~3 对应 KEY1~KEY4
 * @param pressed   1=按下跳变，0=抬起跳变
 * ⚠️ 只在**跳变**时调用（20ms 去抖之后），不会按住就反复触发。 */
typedef void (*hal_key_event_fn)(uint8_t key_index, uint8_t pressed);
void hal_set_key_event_hook(hal_key_event_fn fn);

/* 外设初始化（I²C → TCA9534 → PMIC → HSPI → 屏 → 音频）*/
esp_err_t hal_init(void);

/* 上层动作（AI 沙箱经此触达硬件）*/
esp_err_t hal_system_action_deep_sleep(void);   /* 🔴 只到 L3 */
esp_err_t hal_backlight(uint8_t level);
esp_err_t hal_vibrate(uint32_t ms);
esp_err_t hal_vibrate_set_level(uint8_t level);
esp_err_t hal_vibrate_pattern(uint8_t pattern, uint8_t level);
esp_err_t hal_flashlight(bool on);
esp_err_t hal_flashlight_level(uint8_t pct);
esp_err_t hal_usb_host_mode(bool host);         /* 转发给 PICO（信号在其 IO7）*/
int32_t   hal_input_read(uint8_t key_idx);      /* 0~3 → KEY1~KEY4 */

/** 充电状态：bit0=充电中 / bit1=已充满（v29 由 PMIC IRQ 推导） */
uint8_t   hal_charging_status(void);

#ifdef __cplusplus
}
#endif
