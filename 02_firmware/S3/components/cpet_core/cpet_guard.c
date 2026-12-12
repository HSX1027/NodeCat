/**
 * @file cpet_guard.c
 * @brief 系统不变量守卫实现。轻量、无动态分配、可在任意上下文调用。
 */
#include "cpet_guard.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "soc/gpio_reg.h"
#include "soc/gpio_struct.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "CPET_GUARD";

/* USB 接管窗口：文档 140 规定 30s */
#define GUARD_USB_WINDOW_MS   30000u

static int64_t  s_boot_us      = 0;
static int      s_int_gpio     = -1;
static volatile bool s_i2c_busy = false;
static volatile int64_t s_i2c_start_us = 0;
static volatile uint32_t s_i2c_timeout_ms = 0;
static volatile uint32_t s_i2c_violations = 0;
static volatile uint32_t s_power_on_count = 0;
static volatile bool     s_sd_is_msc = false;

void cpet_guard_init(void)
{
    s_boot_us = esp_timer_get_time();
    printf("[GUARD] init: usb_window=%ums, rules=G1..G7 active\n",
           (unsigned)GUARD_USB_WINDOW_MS);
}

/* ── G1 INT 单驱 ─────────────────────────────────────────── */

void cpet_guard_int_claim_input(int gpio)
{
    s_int_gpio = gpio;
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << gpio,
        .mode         = GPIO_MODE_INPUT,       /* 纯输入：不驱动、不开输出 */
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    printf("[GUARD] G1 INT role: gpio%d = INPUT only (driver must be PICO)\n", gpio);
}

bool cpet_guard_int_is_input(int gpio)
{
    /* 直读 GPIO 输出使能寄存器：对应位为 0 才是纯输入（单驱保证）。
     * ESP32-S3: GPIO_ENABLE_REG 是输出使能位图。 */
    uint32_t out_mask = REG_READ(GPIO_ENABLE_REG);
    bool is_input = (out_mask & (1u << gpio)) == 0;
    if (!is_input) {
        printf("[GUARD] G1 VIOLATION: gpio%d has OUTPUT enabled "
               "(INT line must be input-only on this side)\n", gpio);
    }
    return is_input;
}

bool cpet_guard_int_allow_output(int gpio)
{
    s_i2c_violations++;
    printf("[GUARD] G1 VIOLATION: refused to drive gpio%d as OUTPUT "
           "(INT line is single-driver, owned by PICO)\n", gpio);
    return false;
}

/* ── G2 I2C 互斥 + 超时 ──────────────────────────────────── */

bool cpet_guard_i2c_begin(const char* who, uint32_t timeout_ms)
{
    if (s_i2c_busy) {
        int64_t held_ms = (esp_timer_get_time() - s_i2c_start_us) / 1000;
        if (held_ms > (int64_t)s_i2c_timeout_ms) {
            s_i2c_violations++;
            printf("[GUARD] G2 VIOLATION: i2c held by '%s' for %lldms (>%ums), "
                   "caller='%s' — previous transaction leaked!\n",
                   "?", (long long)held_ms, (unsigned)s_i2c_timeout_ms, who ? who : "?");
            s_i2c_busy = false;               /* 强制释放，避免永久卡死 */
        } else {
            return false;                     /* 正常并发：让调用方重试 */
        }
    }
    s_i2c_busy       = true;
    s_i2c_start_us   = esp_timer_get_time();
    s_i2c_timeout_ms = timeout_ms;
    (void)who;
    return true;
}

void cpet_guard_i2c_end(const char* who, bool ok)
{
    (void)who; (void)ok;
    s_i2c_busy = false;
}

bool cpet_guard_i2c_busy(void) { return s_i2c_busy; }

/* ── G5 USB 窗口 ─────────────────────────────────────────── */

uint32_t cpet_guard_uptime_ms(void)
{
    if (s_boot_us == 0) return 0;
    return (uint32_t)((esp_timer_get_time() - s_boot_us) / 1000);
}

bool cpet_guard_usb_takeover_allowed(void)
{
    return cpet_guard_uptime_ms() >= GUARD_USB_WINDOW_MS;
}

bool cpet_guard_usb_takeover_gate(const char* who)
{
    if (cpet_guard_usb_takeover_allowed()) return true;
    printf("[GUARD] G5 BLOCKED: '%s' tried to take over USB PHY at %ums (<%ums window)\n",
           who ? who : "?", (unsigned)cpet_guard_uptime_ms(), (unsigned)GUARD_USB_WINDOW_MS);
    return false;
}

/* ── G6 冷启动禁止循环断电 ───────────────────────────────── */

void cpet_guard_power_on(const char* who)
{
    s_power_on_count++;
    if (s_power_on_count > 1) {
        printf("[GUARD] G6 VIOLATION: power-on #%u by '%s' — cold start must power "
               "the peripheral exactly once (no power cycling!)\n",
               (unsigned)s_power_on_count, who ? who : "?");
    }
}

uint32_t cpet_guard_power_on_count(void) { return s_power_on_count; }

/* ── G7 SD 单挂载 ────────────────────────────────────────── */

void cpet_guard_sd_owner_set(bool msc) { s_sd_is_msc = msc; }
bool cpet_guard_sd_owner_is_msc(void)  { return s_sd_is_msc; }

/* ── 通用断言 ────────────────────────────────────────────── */

void cpet_guard_assert(bool cond, const char* tag, const char* msg, bool critical)
{
    if (cond) return;
    printf("[GUARD] ASSERT FAILED [%s] %s%s\n",
           tag ? tag : "?", msg ? msg : "", critical ? " (critical)" : "");
    if (critical) {
        /* 不直接 abort：先让日志出去，再让看门狗收尸，避免静默重启 */
        vTaskDelay(pdMS_TO_TICKS(50));
        abort();
    }
}
