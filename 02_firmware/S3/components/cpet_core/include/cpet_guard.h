/**
 * @file cpet_guard.h
 * @brief 系统不变量守卫：把"踩过的坑"变成运行时可断言的规则。
 *
 * 每条规则都对应一次真实事故（2026-11-28/29）：
 *
 *  G1 INT 线单驱            S3 侧 PICO_INT(GPIO46) 只能输入；驱动方只有 PICO。
 *                           曾因两端同时驱动造成总线对打。
 *  G2 I2C 事务互斥 + 超时   TP_I2C 上挂 CST820/TCA9534/TG28/ES7210；
 *                           必须串行、必须有超时，禁止无界重试。
 *  G3 任务不得返回          FreeRTOS 任务函数 return 会 abort() 导致无限重启。
 *  G4 看门狗成对            只在任务入口 add、出口 delete；播放路径禁止 add。
 *  G5 USB 30 秒窗口         开机 30s 内禁止接管 USB PHY（唯一烧录窗口）。
 *  G6 冷启动禁止循环断电    L4 曾连开连关 PICO 电源 10 次，把 PICO 搞挂。
 *  G7 SD 单挂载             MSC 与 FatFs 不能同时挂同一张卡。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── 初始化（冷启动 S0 调用一次） ─────────────────────────── */
void cpet_guard_init(void);

/* ── G1 INT 单驱 ─────────────────────────────────────────── */
/** 把 PICO_INT 引脚强制为纯输入（无上下拉驱动），并记录角色。 */
void cpet_guard_int_claim_input(int gpio);
/** 校验该引脚当前确实是输入；不符返回 false 并打印告警。 */
bool cpet_guard_int_is_input(int gpio);
/** 在任何可能把该引脚改成输出的地方调用；返回 false 表示被拒绝。 */
bool cpet_guard_int_allow_output(int gpio);

/* ── G2 I2C 互斥 + 超时 ──────────────────────────────────── */
/** 进入一次总线事务（内部计数 + 超时检查）。返回 false=上次事务超时未清。 */
bool cpet_guard_i2c_begin(const char* who, uint32_t timeout_ms);
void cpet_guard_i2c_end(const char* who, bool ok);
/** 当前是否有事务在进行（调试用）。 */
bool cpet_guard_i2c_busy(void);

/* ── G5 USB 窗口 ─────────────────────────────────────────── */
/** 开机至今的毫秒数。 */
uint32_t cpet_guard_uptime_ms(void);
/** 是否允许接管 USB PHY（>=30s）。 */
bool cpet_guard_usb_takeover_allowed(void);
/** 在接管 USB 前调用；不允许时打印并返回 false（调用方必须放弃接管）。 */
bool cpet_guard_usb_takeover_gate(const char* who);

/* ── G6 冷启动禁止循环断电 ───────────────────────────────── */
/** 记录一次"给 PICO 上电"的动作；冷启动路径中超过 1 次即告警。 */
void cpet_guard_power_on(const char* who);
uint32_t cpet_guard_power_on_count(void);

/* ── G7 SD 单挂载 ────────────────────────────────────────── */
void cpet_guard_sd_owner_set(bool msc);
bool cpet_guard_sd_owner_is_msc(void);

/* ── 通用断言 ────────────────────────────────────────────── */
/** 条件不满足时打印 [GUARD] 行；critical=true 则 abort 前先落日志。 */
void cpet_guard_assert(bool cond, const char* tag, const char* msg, bool critical);

/* ── 任务写法辅助（G3/G4） ───────────────────────────────── */
#define CPET_TASK_WDT_BEGIN()   esp_task_wdt_add(NULL)
#define CPET_TASK_EXIT()        do { esp_task_wdt_delete(NULL); vTaskDelete(NULL); } while (0)

#ifdef __cplusplus
}
#endif
