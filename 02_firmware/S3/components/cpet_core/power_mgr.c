/**
 * @file power_mgr.c
 * @brief 省电状态机实现（ESP-IDF 版）。设计依据见 power_mgr.h 头部。
 */
#include "power_mgr.h"
#include "pmic_tg28.h"
#include "tca9534.h"
#include "cpet_pins.h"
/* v0.10.4: 显式包含 —— 本文件现在直接调用 `hspi_release_gpio()` /
 * `hspi_restore_gpio()`。原先它们只是**传递性**可见（经 power_mgr.h），
 * 靠传递包含工作，改一层包含关系就会断掉。 */
#include "hspi_master.h"
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_sleep.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "PWR";

typedef struct {
    uint16_t dur_ms;
    bool     on;
} vib_step_t;

static power_hooks_t s_h;
static power_state_t s_state = PWR_L0_FULL;
static uint8_t s_bl_saved = 128;
static portMUX_TYPE s_vib_mux = portMUX_INITIALIZER_UNLOCKED;
static vib_step_t s_vib_steps[6];
static uint8_t s_vib_step_count = 0;
static uint8_t s_vib_step_idx = 0;
static int64_t s_vib_off_us = 0;
static uint8_t s_vib_level = 0xFF; /* 当前已落盘到 DLDO1 REG99 的震动档位（0/1/2；0xFF=未设置） */

const char* power_state_name(power_state_t s) {
    switch (s) {
        case PWR_L0_FULL:   return "L0 全功能";
        case PWR_L1_LIGHT:  return "L1 轻省电(断GNSS)";
        case PWR_L2_MEDIUM: return "L2 中省电(传感器待机)";
        case PWR_L3_SUPER:  return "L3 深度待机(屏睡眠·保连接)";
        case PWR_L4_OFF:    return "L4 关机(仅RTC)";
    }
    return "?";
}

/* ══════════════ 跨域 GPIO 防护（设计要点④）══════════════ */
static void release_hspi_gpio(void) {
    /* SAFETY: float all 6 cross-domain pins (HSPI x4 + PICO_INT + S3_WAKE). */
    hspi_float_cross_domain_pins();
    ESP_LOGI(TAG, "   ④ HSPI×4 + PICO_INT + S3_WAKE 已置高阻（防经 PICO ESD 二极管倒灌）");
}

/* SAFETY: float every peripheral bus whose supply is about to be cut.
 * The S3 driving 3.3V into an unpowered panel / codec / PICO forces
 * current through that device's IO ESD diodes -- the only path that
 * can actually damage the board. Call this BEFORE tg28_poweroff()/
 * power_panel_enable(false)/rail shutdown. */
static void float_pins(const gpio_num_t* pins, size_t n) {
    for (size_t i = 0; i < n; i++) {
        gpio_reset_pin(pins[i]);
        gpio_set_direction(pins[i], GPIO_MODE_INPUT);
        gpio_set_pull_mode(pins[i], GPIO_FLOATING);
    }
}

static void release_peripheral_buses(void)
{
    const gpio_num_t pins[] = {
        /* ---- AMOLED QSPI (CO5300, PANEL_EN domain) ---- */
        CPET_LCD_TE_GPIO, CPET_LCD_CS_GPIO, CPET_LCD_CLK_GPIO,
        CPET_LCD_SIO0_GPIO, CPET_LCD_SIO1_GPIO,
        CPET_LCD_SIO2_GPIO, CPET_LCD_SIO3_GPIO,
        /* ---- I2S to ES7210 (BLDO2 domain) ---- */
        CPET_I2S_BCLK_GPIO, CPET_I2S_LRCK_GPIO,
        CPET_I2S_MCK_GPIO, CPET_I2S_DIN_GPIO,
    };
    float_pins(pins, sizeof(pins) / sizeof(pins[0]));
}

static void on_pmic_rail_disabled(tg28_rail_t rail) {
    if (rail == TG28_RAIL_DLDO1) {
        portENTER_CRITICAL(&s_vib_mux);
        s_vib_step_count = 0;
        s_vib_step_idx   = 0;
        s_vib_off_us     = 0;
        portEXIT_CRITICAL(&s_vib_mux);
    } else if (rail == TG28_RAIL_ALDO4) {
        const gpio_num_t lcd_pins[] = {
            CPET_LCD_TE_GPIO, CPET_LCD_CS_GPIO, CPET_LCD_CLK_GPIO,
            CPET_LCD_SIO0_GPIO, CPET_LCD_SIO1_GPIO,
            CPET_LCD_SIO2_GPIO, CPET_LCD_SIO3_GPIO,
        };
        float_pins(lcd_pins, sizeof(lcd_pins) / sizeof(lcd_pins[0]));
    } else if (rail == TG28_RAIL_BLDO2) {
        const gpio_num_t i2s_pins[] = {
            CPET_I2S_BCLK_GPIO, CPET_I2S_LRCK_GPIO,
            CPET_I2S_MCK_GPIO, CPET_I2S_DIN_GPIO,
        };
        float_pins(i2s_pins, sizeof(i2s_pins) / sizeof(i2s_pins[0]));
    }
}

/* ══════════════ 细粒度动作 ══════════════ */
esp_err_t power_pico_enable(bool on) {
    /* TCA9534.P5 **低有效**：低 → Q4 P-MOS 导通 → PICO 域上电
     * SAFETY: 关断前强制浮空全部 6 根跨域引脚，杜绝经 PICO ESD 二极管倒灌 */
    if (!on) {
        hspi_float_cross_domain_pins();
    }
    return tca9534_set_pin(CPET_TCA_P_PICO_PWR_EN, !on);
}

esp_err_t power_panel_enable(bool on) { return tg28_set_rail(TG28_RAIL_PANEL_EN, on); }

esp_err_t power_sensor_rails(bool on) {
    /* 🔴 只关 ALDO1/ALDO2 —— 它们的上拉域 VCC_3V3_PICO 已同时关掉 ⇒ 零倒灌
     * 🔴 **不动 BLDO2**：BLDO2(ES7210) 属 TP_I2C，上拉在 VCC_3V3_SYS（仍开） */
    esp_err_t e = tg28_set_rail(TG28_RAIL_ALDO1, on);
    e |= tg28_set_rail(TG28_RAIL_ALDO2, on);
    if (on) vTaskDelay(pdMS_TO_TICKS(5));   /* 传感器上电稳定 */
    return e;
}

static uint16_t vib_level_to_mv(uint8_t level) {
    switch (level) {
        case 0:  return 2300; /* CPET_VIB_SOFT */
        case 2:  return 3300; /* CPET_VIB_STRONG */
        case 1:
        default: return 2800; /* CPET_VIB_MEDIUM */
    }
}

void power_vibrate_stop(void) {
    portENTER_CRITICAL(&s_vib_mux);
    s_vib_step_count = 0;
    s_vib_step_idx   = 0;
    s_vib_off_us     = 0;
    portEXIT_CRITICAL(&s_vib_mux);
    if (tg28_present()) {
        (void)tg28_set_rail(TG28_RAIL_DLDO1, false);
    }
}

esp_err_t power_vibrate_set_level(uint8_t level) {
    if (level > 2) level = 2;
    if (tg28_is_rail_disabled(TG28_RAIL_DLDO1)) {
        power_vibrate_stop();
        return ESP_ERR_INVALID_STATE;
    }

    /* 1. 强制先关闭马达，清除并中止任何进行中的震动/节拍状态机 */
    portENTER_CRITICAL(&s_vib_mux);
    s_vib_step_count = 0;
    s_vib_step_idx   = 0;
    s_vib_off_us     = 0;
    portEXIT_CRITICAL(&s_vib_mux);

    if (!tg28_present()) return ESP_ERR_INVALID_STATE;

    esp_err_t e = tg28_set_rail(TG28_RAIL_DLDO1, false);
    /* 2. 短暂等待马达断电稳定（绝不带电改压） */
    vTaskDelay(pdMS_TO_TICKS(15));
    /* 3. 写入新档位对应的 DLDO1 REG 0x99 电压（仅 2300/2800/3300 mV 三选一） */
    e |= tg28_set_rail_mv(TG28_RAIL_DLDO1, vib_level_to_mv(level));
    /* 4. 改完后保持马达关闭状态（绝不顺带启动震动） */
    e |= tg28_set_rail(TG28_RAIL_DLDO1, false);
    if (e == ESP_OK) {
        s_vib_level = level;
    }
    return e;
}

esp_err_t power_vibrate(uint32_t ms) {
    if (ms == 0) ms = 80;
    if (!tg28_present() || tg28_is_rail_disabled(TG28_RAIL_DLDO1)) return ESP_ERR_INVALID_STATE;
    if (s_vib_level > 2) {
        esp_err_t e = power_vibrate_set_level(1); /* 默认中等 2800mV，先关断再调压 */
        if (e != ESP_OK) return e;
    }
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_vib_mux);
    s_vib_step_count = 0;
    s_vib_step_idx   = 0;
    s_vib_off_us     = now + (int64_t)ms * 1000;
    portEXIT_CRITICAL(&s_vib_mux);
    return tg28_set_rail(TG28_RAIL_DLDO1, true);
}

esp_err_t power_vibrate_pattern(uint8_t pattern, uint8_t level) {
    if (level > 2) level = 2;
    if (!tg28_present() || tg28_is_rail_disabled(TG28_RAIL_DLDO1)) return ESP_ERR_INVALID_STATE;

    if (s_vib_level != level) {
        esp_err_t e = power_vibrate_set_level(level);
        if (e != ESP_OK) return e;
    }

    vib_step_t steps[6];
    uint8_t count = 0;
    switch (pattern) {
        case 1: /* DOUBLE: 120ms-停120ms-180ms */
            steps[0] = (vib_step_t){ 120, true };
            steps[1] = (vib_step_t){ 120, false };
            steps[2] = (vib_step_t){ 180, true };
            count = 3;
            break;
        case 2: /* LONG: 450ms */
            steps[0] = (vib_step_t){ 450, true };
            count = 1;
            break;
        case 3: /* TRIPLE / CELEBRATE: 90ms x 3 */
            steps[0] = (vib_step_t){ 90, true };
            steps[1] = (vib_step_t){ 90, false };
            steps[2] = (vib_step_t){ 90, true };
            steps[3] = (vib_step_t){ 90, false };
            steps[4] = (vib_step_t){ 90, true };
            count = 5;
            break;
        case 4: /* HEARTBEAT: 80ms-停90ms-140ms */
            steps[0] = (vib_step_t){ 80, true };
            steps[1] = (vib_step_t){ 90, false };
            steps[2] = (vib_step_t){ 140, true };
            count = 3;
            break;
        case 5: /* TAP: 60ms 轻点 */
            steps[0] = (vib_step_t){ 60, true };
            count = 1;
            break;
        case 0: /* SINGLE: 200ms */
        default:
            steps[0] = (vib_step_t){ 200, true };
            count = 1;
            break;
    }

    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_vib_mux);
    memcpy(s_vib_steps, steps, count * sizeof(vib_step_t));
    s_vib_step_count = count;
    s_vib_step_idx   = 0;
    s_vib_off_us     = now + (int64_t)steps[0].dur_ms * 1000;
    portEXIT_CRITICAL(&s_vib_mux);
    return tg28_set_rail(TG28_RAIL_DLDO1, steps[0].on);
}

esp_err_t power_flashlight(bool on) {
    if (on) tg28_set_rail_mv(TG28_RAIL_BLDO1, 3300);
    return tg28_set_rail(TG28_RAIL_BLDO1, on);
}

esp_err_t power_flashlight_level(uint8_t pct) {
    if (pct == 0) return tg28_set_rail(TG28_RAIL_BLDO1, false);
    if (pct > 100) pct = 100;
    /* LED 正向压降约 2.8V(白光) ⇒ 可用区间取 2.9V~3.4V，亮度近似线性跟随电压 */
    uint16_t mv = (uint16_t)(2900 + (3400 - 2900) * pct / 100);
    tg28_set_rail_mv(TG28_RAIL_BLDO1, mv);
    return tg28_set_rail(TG28_RAIL_BLDO1, true);
}

/* 给 PICO 上电；如果它原来是断电的，等它起来；已经有电就什么都不等。
 * P5 高 = 断电（低有效），读不到时按"断电"处理。 */
static void pico_power_on_and_wait(void) {
    bool lvl = true;
    const bool was_off = (tca9534_get_pin(CPET_TCA_P_PICO_PWR_EN, &lvl) != ESP_OK) || lvl;
    power_pico_enable(true);
    if (was_off) vTaskDelay(pdMS_TO_TICKS(200));   /* 等 PICO 启动（其 EN 随轨上升）*/
}

/* ══════════════ 各层 ══════════════ */
static esp_err_t apply_L0(void) {
    pico_power_on_and_wait();
    power_sensor_rails(true);
    tg28_set_rail(TG28_RAIL_ALDO3, true);  /* GNSS */
    if (s_h.sensors_active)   s_h.sensors_active();
    if (s_h.audio_standby)    s_h.audio_standby(false);
    if (s_h.panel_sleep)      s_h.panel_sleep(false);
    if (s_h.panel_backlight)  s_h.panel_backlight(s_bl_saved);
    /* 🔴 v0.10.6：触摸也要醒。`apply_L0` 是**回到全功能**的公共路径
     * （`apply_L1`/`apply_L2` 都先调它），所以恢复放在这里能覆盖所有向上转换。
     *
     * 缺了这一句的后果：`cst820_sleep()` 关掉的触摸 INT **永远不会被打开**
     * ——而 `hal_poll_touch()` 只看 `cst820_present()`（仍为真），
     * 于是它一直轮询一个**中断已死的控制器**：**触摸静默失效，不报任何错**。
     *
     * ⚠️ 幂等：`cst820_wake()` 只做 `gpio_intr_enable`，重复调用无害，
     *    所以在每次进入 L0 时调它是安全的。 */
    if (s_h.touch_resume)     s_h.touch_resume();
    ESP_LOGI(TAG, "L0 全功能就绪");
    return ESP_OK;
}

static esp_err_t apply_L1(void) {
    apply_L0();
    /* ✅ ALDO3(GNSS) 走 UART **不在 I²C 上** ⇒ 可单独关，无倒灌风险 */
    tg28_set_rail(TG28_RAIL_ALDO3, false);
    if (s_h.panel_backlight) s_h.panel_backlight((uint8_t)(s_bl_saved * 3 / 4));
    ESP_LOGI(TAG, "L1：GNSS 已断（省 ~35mA），亮度降至 75%%");
    return ESP_OK;
}

static esp_err_t apply_L2(void) {
    apply_L1();
    /* 传感器**软件待机**（不断轨，保住电源质量）+ 音频待机 + 屏极低亮 */
    if (s_h.sensors_standby) s_h.sensors_standby();
    if (s_h.audio_standby)   s_h.audio_standby(true);
    if (s_h.panel_backlight) s_h.panel_backlight(16);
    ESP_LOGI(TAG, "L2：传感器软件待机 + 音频待机 + 屏极低亮（**轨全保留**）");
    return ESP_OK;
}

static esp_err_t apply_L3(void) {
    if (s_state != PWR_L2_MEDIUM) apply_L2();   /* 保证前置：传感器已进待机 */

    ESP_LOGI(TAG, "===== 进入 L3 深度待机（屏睡眠 · PICO 保持供电与连接）=====");

    /* rev A3 的待机策略（2026-10-30 定案）：PICO 一直有电、Wi-Fi 保持关联，S3 唤醒后不用重连。
     * 所以这里**不再**给 PICO 断电，也**不再**关传感器轨：
     *   · PICO 的 DPS_I2C 上拉在 VCC_3V3_PICO，传感器在 ALDO1/ALDO2，两边必须同开同关；
     *     PICO 不关，传感器轨就不能关，否则上拉经传感器的 ESD 二极管倒灌约 2.4 mA。
     *   · 省电靠器件自己的待机命令（IMU/气压/地磁），不靠断轨。
     * 旧做法（断 PICO + 断网）会让每次唤醒都重新联网，和"永远在线"的目标矛盾。 */
    if (s_h.sensors_standby) s_h.sensors_standby();
    tg28_set_rail(TG28_RAIL_ALDO3, false);   /* GNSS 走 UART，不在 I2C 上，可单独关 */
    ESP_LOGI(TAG, "   GNSS(ALDO3) 关");
    if (s_h.panel_sleep) s_h.panel_sleep(true);        /* 屏 SLPIN，保留屏电源 */
    if (s_h.audio_standby) s_h.audio_standby(true);    /* ES7210 软件待机，不断 BLDO2 */
    tg28_set_rail(TG28_RAIL_DLDO1, false);   /* 电机：不在 I2C 上，可自由关 */

    /* S3_WAKE(GPIO21 ← PICO IO8)：读一次 TCA9534 清零遗留 INT# 锁存，再挂 RTC EXT1 低电平唤醒源 */
    uint8_t dummy_port = 0;
    (void)tca9534_read_port(&dummy_port);
    esp_sleep_enable_ext1_wakeup(1ULL << CPET_S3_WAKE_GPIO, ESP_EXT1_WAKEUP_ANY_LOW);

    ESP_LOGI(TAG, "L3 就绪 ⇒ 保留：DCDC1 + PICO 域 + 传感器轨 + 屏使能 + BLDO2(软件待机) + 电池域 + RTC（GPIO21 低电平唤醒）");
    return ESP_OK;
}

static esp_err_t leave_L3(void) {
    ESP_LOGI(TAG, "===== 退出 L3 =====");
    /* 立即读一次 TCA9534 端口以释放 INT#(PICO IO32)，让 PICO 侧重武装 IO32 中断 */
    uint8_t dummy_port = 0;
    (void)tca9534_read_port(&dummy_port);
    /* PICO 和传感器轨一直有电，只需要把 L3 里关掉的东西打开 */
    tg28_set_rail(TG28_RAIL_ALDO3, true);
    vTaskDelay(pdMS_TO_TICKS(5));
    if (s_h.sensors_active) s_h.sensors_active();
    if (s_h.audio_standby)  s_h.audio_standby(false);
    return ESP_OK;
}

/* ══════════════ 生命周期 ══════════════ */
esp_err_t power_mgr_init(const power_hooks_t* hooks) {
    if (hooks) s_h = *hooks;

    esp_err_t e = tca9534_init_default();
    if (e != ESP_OK) return e;

    tg28_set_rail_disable_cb(on_pmic_rail_disabled);
    e = tg28_init();

    /* 🔴 开机给 PICO 上电。此前整个工程里没有任何地方在开机时做这件事：
     *    本函数把状态直接置为 L0，而 power_pico_enable(true) 只在 apply_L0() 里，
     *    power_mgr_enter(L0) 又因为"已经是 L0"直接返回 ⇒ PICO 从不上电，
     *    拉 API key、联网、传感器、GNSS 全部不可用，而且没有任何报错。
     *
     * 顺序：先 tg28_init（它会打开传感器轨），再给 PICO 上电。
     *    传感器先有电、上拉后有电：没有倒灌路径；反过来才有。
     *    HSPI 的 S3 侧引脚此时还没初始化（hal_init 里才做），不会往没电的 PICO 里灌电。
     * PMIC 初始化失败时 PICO 也照样上电：没有省电功能，但设备仍可联网。 */
    pico_power_on_and_wait();

    if (e != ESP_OK) {
        ESP_LOGW(TAG, "⚠️ PMIC 未就绪，省电功能受限");
        return e;
    }
    s_state = PWR_L0_FULL;
    ESP_LOGI(TAG, "init ✅ 当前 %s", power_state_name(s_state));
    return ESP_OK;
}

power_state_t power_mgr_state(void) { return s_state; }

esp_err_t power_mgr_enter(power_state_t target) {
    if (!tg28_present()) { ESP_LOGE(TAG, "PMIC 未初始化"); return ESP_ERR_INVALID_STATE; }
    if (target == s_state) return ESP_OK;
    ESP_LOGI(TAG, "%s → %s", power_state_name(s_state), power_state_name(target));

    esp_err_t e;
    if (target == PWR_L3_SUPER) {
        e = apply_L3();
    } else if (s_state == PWR_L3_SUPER) {
        e = leave_L3();
        if (e == ESP_OK) {
            if (target == PWR_L2_MEDIUM)      e = apply_L2();
            else if (target == PWR_L1_LIGHT)  e = apply_L1();
            else if (target == PWR_L0_FULL)   e = apply_L0();
        }
    } else {
        switch (target) {
            case PWR_L0_FULL:   e = apply_L0(); break;
            case PWR_L1_LIGHT:  e = apply_L1(); break;
            case PWR_L2_MEDIUM: e = apply_L2(); break;
            default:            e = ESP_ERR_INVALID_ARG; break;
        }
    }
    if (e == ESP_OK) {
        s_state = target;
        ESP_LOGI(TAG, "✅ 现在处于 %s", power_state_name(s_state));
    }
    return e;
}

/* 🔴 L4 关机 —— **不在 HardwareHal 接口上**，AI 沙箱无法触达 */
void power_mgr_off(void) {
    ESP_LOGW(TAG, "===== 软关机（L4，仅 RTC 走时）=====");
    if (s_h.on_before_off) s_h.on_before_off();
    if (s_h.panel_sleep)   s_h.panel_sleep(true);
    /* SAFETY: float LCD QSPI + I2S BEFORE their rails die */
    release_peripheral_buses();
    power_panel_enable(false);
    /* SAFETY ORDER: float the cross-domain pins BEFORE cutting the rails.
     * ALDO1/ALDO2 are the VCC_3V3_PICO pull-up domain; if they die first
     * while the S3 still drives CLK/MOSI/CS at 3.3V, current is forced
     * through the PICO IO ESD diodes -- the only real damage path. */
    release_hspi_gpio();
    hspi_release_gpio();
    vTaskDelay(pdMS_TO_TICKS(1));

    const tg28_rail_t rails[] = { TG28_RAIL_ALDO1, TG28_RAIL_ALDO2, TG28_RAIL_ALDO3,
                                  TG28_RAIL_BLDO1, TG28_RAIL_BLDO2, TG28_RAIL_DLDO1 };
    for (size_t i = 0; i < sizeof(rails) / sizeof(rails[0]); i++) tg28_set_rail(rails[i], false);
    if (s_state != PWR_L3_SUPER) {
        /* v0.10.4：与 L3 同一处理 —— 浮引脚**并且**拆掉 HSPI 总线。
         * 关机后虽然不会再唤醒，但把驱动状态留在"自称就绪、其实引脚已 reset"
         * 会误导下一次上电后的调试（`hspi_master_ready()` 说 true）。 */
        power_pico_enable(false);
    }
    vTaskDelay(pdMS_TO_TICKS(5));
    tg28_poweroff();     /* PMIC 关 DCDC1 与所有 LDO，RTCLDO1 保活（<40µA） */
    /* 此后 SoC 掉电 */
}

/* 供主循环调用：震动超时关断与多段序列调度（非阻塞） */
void power_mgr_tick(void) {
    int64_t now = esp_timer_get_time();
    bool do_rail = false;
    bool next_on = false;

    portENTER_CRITICAL(&s_vib_mux);
    if (s_vib_off_us && now >= s_vib_off_us) {
        if (s_vib_step_count > 0 && (uint8_t)(s_vib_step_idx + 1) < s_vib_step_count) {
            s_vib_step_idx++;
            next_on = s_vib_steps[s_vib_step_idx].on;
            s_vib_off_us = now + (int64_t)s_vib_steps[s_vib_step_idx].dur_ms * 1000;
            do_rail = true;
        } else {
            next_on = false;
            s_vib_off_us = 0;
            s_vib_step_count = 0;
            s_vib_step_idx = 0;
            do_rail = true;
        }
    }
    portEXIT_CRITICAL(&s_vib_mux);

    if (do_rail) {
        tg28_set_rail(TG28_RAIL_DLDO1, next_on);   /* v29：关/切 DLDO1 而非 TCA9534 端口 */
    }
}
