#pragma once
/**
 * @file power_mgr.h
 * @brief 省电状态机 L0~L4（ESP-IDF 版）—— 依据 `verify/省电策略定案_软件待机为主.md` §C18
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 核心设计（每条都有量化依据）
 * ══════════════════════════════════════════════════════════════════════════
 * ① **省电优先用「器件自身低功耗命令」，不用「断轨」**
 *     传感器待机后仅 ~34µA；而 I²C 倒灌泄漏是 **2.36mA** ⇒ 断轨是负收益。
 * ② **I²C 上拉的域冲突**：`TP_I2C` 上拉在 `VCC_3V3_SYS`（常开）；从设备含
 *     TG28(常电)/TCA9534(同域)/屏(VSYS)/ES7210(BLDO2)。
 *     **倒灌无法用阻值解决**（到 µA 级需 65kΩ，但 tr 会达 3.86µs > Fast 300ns）
 *     ⇒ 唯一可行解：**上拉域与从设备域同开同关**
 * ③ 🔴 **L3 关断清单不能含 `BLDO2`**（更正 §C18 初稿）：
 *     ES7210 挂在 `TP_I2C`，而上拉在 `VCC_3V3_SYS`（L3 仍开）
 *     ⇒ 关 BLDO2 会被灌 1.18mA/线 ⇒ 破坏 <1mA 目标
 *     ✅ 正解：BLDO2 保持 ON + ES7210 软件 power-down
 *     ✅ `ALDO1`/`ALDO2` 可以关（其上拉域 `VCC_3V3_PICO` 已同时关掉）
 * ④ **跨域 GPIO 必须先处理**：PICO 断电前，S3 侧 `HSPI×4 + PICO_INT` 必须置高阻，
 *     否则 S3 的高电平经 PICO 的 ESD 二极管倒灌。
 * ⑤ **AI 编程界线**：`system_action(DEEP_SLEEP)` 是 AI 可调用的 ⇒ **最多到 L3**；
 *     L4 关机只在 `power_mgr_off()`（不暴露给沙箱）。
 */

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PWR_L0_FULL = 0,   /**< 全功能                             ~150 mA */
    PWR_L1_LIGHT,      /**< 轻省电：断 GNSS + 降亮度            ~110 mA */
    PWR_L2_MEDIUM,     /**< 中省电：传感器软件待机 + 屏暗 + 音频待机 ~45 mA */
    PWR_L3_SUPER,      /**< 深度待机：屏睡眠，PICO 保持供电与 Wi-Fi 关联（不断网）  数 mA */
    PWR_L4_OFF         /**< 关机：仅 RTC 走时                    <40 µA */
} power_state_t;

const char* power_state_name(power_state_t s);

/* 供上层注入的钩子（解耦：power_mgr 不依赖具体驱动） */
typedef struct {
    /** 让 PICO 把传感器全部置待机（经 HSPI）。返回 true = 已就绪 */
    bool (*sensors_standby)(void);
    bool (*sensors_active)(void);
    /** 屏 SLPIN/SLPOUT（保留电源）。返回 true = 成功 */
    bool (*panel_sleep)(bool on);
    void (*panel_backlight)(uint8_t level);
    /** ES7210 软件 power-down（**不动 BLDO2**） */
    bool (*audio_standby)(bool on);
    /**
     * 触摸唤醒（v0.10.6）。
     *
     * 🔴 为什么需要它：`cst820_sleep()` **有**调用者（hal_s3.c 的
     *    `hal_before_poweroff()`，它 `gpio_intr_disable` 掉触摸 INT），
     *    而**唯一**能把它打开的 `cst820_wake()` **零调用者** ⇒
     *    **触摸睡下去就不会再醒**。
     *
     * ⚠️ 为什么是钩子而不是在 power_mgr 里直接调 `cst820_wake()`：
     *    本文件刻意**不依赖具体驱动**（见上面那句"解耦"）——
     *    传感器的 `sensors_standby` / `sensors_active` 就是这么做的。
     *    触摸缺的正是这一对里的"恢复"那一半。
     *
     * ⚠️ 只在**恢复**方向需要：休眠方向由 `on_before_off` 走
     *    `hal_before_poweroff()`，已经有调用者，不必再加一个钩子。 */
    void (*touch_resume)(void);
    /** 进入 L4 前保存状态 */
    void (*on_before_off)(void);
} power_hooks_t;

esp_err_t      power_mgr_init(const power_hooks_t* hooks);
power_state_t  power_mgr_state(void);
esp_err_t      power_mgr_enter(power_state_t target);
void           power_mgr_off(void);

/** 主循环周期调用：处理超时类收尾（当前用于震动马达的到时关断） */
void           power_mgr_tick(void);

/* 细粒度动作 */
esp_err_t power_pico_enable(bool on);        /* PICO 域（TCA9534.P5，低有效） */
esp_err_t power_panel_enable(bool on);       /* 屏使能轨（PMIC，见 pmic_tg28.h） */
esp_err_t power_sensor_rails(bool on);       /* ALDO1/ALDO2（**不动 BLDO2**） */
esp_err_t power_vibrate(uint32_t ms);        /* 震动（PMIC DLDO1） */
void      power_vibrate_stop(void);          /* 立即中止震动状态机并关闭 DLDO1 */
esp_err_t power_vibrate_set_level(uint8_t level); /* 安全切档：先关马达→等15ms→写DLDO1档位电压(2300/2800/3300mV)→保持关闭 */
esp_err_t power_vibrate_pattern(uint8_t pattern, uint8_t level); /* 非阻塞多段震动 + 离散3档(0=soft/1=medium/2=strong) */
esp_err_t power_flashlight(bool on);         /* 手电（PMIC BLDO1） */
esp_err_t power_flashlight_level(uint8_t pct);/* 手电调光 0~100（电压调光） */

#ifdef __cplusplus
}
#endif
