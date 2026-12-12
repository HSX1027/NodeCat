/**
 * @file pmic_tg28.c
 * @brief TG28-ESP PMIC 驱动实现（ESP-IDF 版）
 */
#include "pmic_tg28.h"
#include "cpet_i2c.h"
#include <string.h>
#include <strings.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "TG28";
static bool s_present = false;
static uint32_t s_rail_disable_mask = 0;
static tg28_rail_disable_cb_t s_rail_disable_cb = NULL;
static bool s_pwron_irq_inited = false;
static bool s_pwron_pressed    = false;
static bool s_pwron_pulse      = false;
static uint8_t  s_pwron_last_nz = 0;
static uint32_t s_pwron_cnt     = 0;

/* ══════════════ 寄存器映射表 ══════════════ */
static uint8_t volt_reg_of(tg28_rail_t r) {
    switch (r) {
        case TG28_RAIL_ALDO1: return TG28_REG92_ALDO1_VOLT;
        case TG28_RAIL_ALDO2: return TG28_REG93_ALDO2_VOLT;
        case TG28_RAIL_ALDO3: return TG28_REG94_ALDO3_VOLT;
        case TG28_RAIL_ALDO4: return TG28_REG95_ALDO4_VOLT;
        case TG28_RAIL_BLDO1: return TG28_REG96_BLDO1_VOLT;
        case TG28_RAIL_BLDO2: return TG28_REG97_BLDO2_VOLT;
        case TG28_RAIL_DLDO1: return TG28_REG99_DLDO1_VOLT;
        case TG28_RAIL_DLDO2: return TG28_REG9A_DLDO2_VOLT;
        case TG28_RAIL_DCDC1: return TG28_REG82_DCDC1_VOLT;
        case TG28_RAIL_DCDC2: return TG28_REG83_DCDC2_VOLT;
        case TG28_RAIL_DCDC3: return TG28_REG84_DCDC3_VOLT;
        case TG28_RAIL_DCDC4: return TG28_REG85_DCDC4_VOLT;
        default:              return 0;
    }
}

static bool en_bit_of(tg28_rail_t r, uint8_t* reg, uint8_t* mask) {
    switch (r) {
        case TG28_RAIL_ALDO1: *reg = TG28_REG90_LDO_EN0; *mask = 0x01; return true;
        case TG28_RAIL_ALDO2: *reg = TG28_REG90_LDO_EN0; *mask = 0x02; return true;
        case TG28_RAIL_ALDO3: *reg = TG28_REG90_LDO_EN0; *mask = 0x04; return true;
        case TG28_RAIL_ALDO4: *reg = TG28_REG90_LDO_EN0; *mask = 0x08; return true;
        case TG28_RAIL_BLDO1: *reg = TG28_REG90_LDO_EN0; *mask = 0x10; return true;
        case TG28_RAIL_BLDO2: *reg = TG28_REG90_LDO_EN0; *mask = 0x20; return true;
        case TG28_RAIL_DLDO1: *reg = TG28_REG90_LDO_EN0; *mask = 0x80; return true;
        case TG28_RAIL_DLDO2: *reg = TG28_REG91_LDO_EN1; *mask = 0x01; return true;
        default:              return false;   /* DCDC1 恒开；DCDC2~4 预留 */
    }
}

/* 电压编码：ALDO/BLDO/DLDO1 = 0.5V + 100mV×N (N=0..30)
 *           DCDC1          = 1.5V + 100mV×N (N=0..19)
 *           DLDO2/CPUSLDO  = 0.5V + 50mV×N  (N=0..19) —— v29 未用 */
static uint8_t volt_code(tg28_rail_t r, uint16_t mv) {
    int n;
    if (r == TG28_RAIL_DCDC1) {
        if (mv > 3400) mv = 3400;
        n = ((int)mv - 1500 + 50) / 100;
        if (n < 0) n = 0;
        if (n > 0x13) n = 0x13;   /* DCDC1 硬钳位: mv<=3400 且 REG82<=0x13 (防 0x1E=4.5V 过压) */
        return (uint8_t)n;
    } else if (r == TG28_RAIL_DLDO2) {
        n = ((int)mv - 500 + 25) / 50;
    } else {
        n = ((int)mv - 500 + 50) / 100;
    }
    if (n < 0) n = 0;
    if (n > 30) n = 30;
    return (uint8_t)n;
}

/* ══════════════ 初始化 ══════════════ */
esp_err_t tg28_init(void) {
    esp_err_t err = cpet_i2c_init();
    if (err != ESP_OK) return err;

    err = cpet_i2c_probe(TG28_I2C_ADDR);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "❌ PMIC 探测失败（0x%02X 无应答）—— 省电功能不可用", TG28_I2C_ADDR);
        s_present = false;
        return err;
    }
    s_present = true;
    ESP_LOGI(TAG, "✅ TG28-ESP @0x%02X 就绪", TG28_I2C_ADDR);

    err = tg28_apply_safe_defaults();
    if (err != ESP_OK) ESP_LOGW(TAG, "⚠️ 安全默认配置未全部成功");

    /* 建立关键轨：
     *   · ALDO4 = 屏使能（见 pmic_tg28.h 的说明）
     *   · BLDO2 = ES7210（**全程保持 ON**，L3 也不关 —— 见 power_mgr.c 铁律③）
     *   · ALDO1/2/3 = 传感器分组  */
    tg28_set_rail_mv(TG28_RAIL_ALDO1, 3300);
    tg28_set_rail_mv(TG28_RAIL_ALDO2, 3300);
    tg28_set_rail_mv(TG28_RAIL_ALDO3, 3300);
    tg28_set_rail_mv(TG28_RAIL_ALDO4, 3300);
    tg28_set_rail_mv(TG28_RAIL_BLDO2, 3300);
    tg28_set_rail_mv(TG28_RAIL_BLDO1, 3300);
    tg28_set_rail_mv(TG28_RAIL_DLDO1, 3300);

    tg28_set_rail(TG28_RAIL_ALDO1, true);
    tg28_set_rail(TG28_RAIL_ALDO2, true);
    tg28_set_rail(TG28_RAIL_ALDO3, true);
    tg28_set_rail(TG28_RAIL_ALDO4, true);
    tg28_set_rail(TG28_RAIL_BLDO2, true);
    tg28_set_rail(TG28_RAIL_BLDO1, false);   /* 手电默认关 */
    tg28_set_rail(TG28_RAIL_DLDO1, false);   /* 电机默认关 */

    if (pmic_tg28_pwron_irq_init() != ESP_OK) {
        ESP_LOGW(TAG, "⚠️ PWRON 中断初始化失败");
    }
    return ESP_OK;
}

bool tg28_present(void) { return s_present; }

/* ══════════════ 🔴 安全默认配置 ══════════════ */
esp_err_t tg28_apply_safe_defaults(void) {
    esp_err_t e = ESP_OK;

    /* 🔴 AGENTS.md 规则 4 安全红线：严禁写 0x22/0x23（关机配置）及 0x61~0x68（充电配置）。
     *    自动初始化不再写入 TG28_REG23_DCDC_OVP_UVP (0x23)、TG28_REG22_PWROFF_EN (0x22)
     *    与 TG28_REG62_ICHG (0x62)。 */

    /* ④ VSYS 欠压门限 → 2.9V（0x03：高于默认 2.6V 过放，又避免 0x07=3.3V 在无电池仅 USB 瞬态跌落时误触发断电复位） */
    e |= cpet_i2c_update_bits(TG28_I2C_ADDR, TG28_REG24_VSYS_PWROFF, 0x07, 0x03);

    /* ⑤ PWROK 检查使能（所有 DCDC/LDO 有效后再等 128ms 才判定，额外裕量） */
    e |= cpet_i2c_update_bits(TG28_I2C_ADDR, TG28_REG25_PWROK_SEQ, 0x10, 0x10);

    /* ⑥ 保持关断放电使能 */
    e |= cpet_i2c_update_bits(TG28_I2C_ADDR, TG28_REG10_PMU_COMMON, 0x20, 0x20);

    /* ⑦ 电量计 + 电芯充电使能 */
    e |= cpet_i2c_update_bits(TG28_I2C_ADDR, TG28_REG18_CHG_GAUGE_WDT, 0x0A, 0x0A);

    /* ⑨ TS 恒流源使能（换 10kΩ NTC 后必须；否则 V_TS=0 被判越界而停充） */
    e |= cpet_i2c_update_bits(TG28_I2C_ADDR, TG28_REG50_TS_CTRL, 0x3C, 0x04);

    /* ⑩ VHTF_CHG 收紧（默认 0x58 ≈55°C，高于电池规格 45°C） */
    /*    阈值取 ts_threshold.json 按 10kΩ B=3380 NTC、50µA 恒流算出并核对过的值：
     *    REG55H=0x7B → 45℃ 停充，REG54H=0x2C → 0℃ 停充（原来写 0x68≈50℃，且从没写 REG54H）。
     *    ⚠️ 没接 NTC 的电池会被判越界而不充电 —— 试用版电池必须带 10k NTC。 */
    e |= cpet_i2c_write8(TG28_I2C_ADDR, TG28_REG55_VHTF_CHG, 0x7B);
    e |= cpet_i2c_write8(TG28_I2C_ADDR, TG28_REG54_VLTF_CHG, 0x2C);

    /* ⑪ 输入限流 500mA（reg16H[2:0] = 001b，手册：000=100mA 001=500mA）。 */
    e |= cpet_i2c_update_bits(TG28_I2C_ADDR, TG28_REG16_INPUT_LIMIT, 0x07, 0x01);

    if (e != ESP_OK) ESP_LOGW(TAG, "安全默认部分写入失败: 0x%X", e);
    else             ESP_LOGI(TAG, "安全默认已应用（禁写0x22/0x23/0x62 / VSYS=2.9V / IINLIM=500mA / TS=开）");
    return e;
}

/* ══════════════ 轨控制 ══════════════ */
void tg28_set_rail_disable_cb(tg28_rail_disable_cb_t cb) {
    __atomic_store_n(&s_rail_disable_cb, cb, __ATOMIC_RELEASE);
}

const char* tg28_rail_name(tg28_rail_t rail) {
    static const char* const kNames[TG28_RAIL_COUNT] = {
        "ALDO1", "ALDO2", "ALDO3", "ALDO4",
        "BLDO1", "BLDO2", "DLDO1", "DLDO2",
        "DCDC1", "DCDC2", "DCDC3", "DCDC4"
    };
    return ((unsigned)rail < TG28_RAIL_COUNT) ? kNames[rail] : "UNKNOWN";
}

bool tg28_rail_from_name(const char* name, tg28_rail_t* out) {
    if (!name || !name[0]) return false;
    for (int i = 0; i < (int)TG28_RAIL_COUNT; ++i) {
        if (strcasecmp(name, tg28_rail_name((tg28_rail_t)i)) == 0) {
            if (out) *out = (tg28_rail_t)i;
            return true;
        }
    }
    return false;
}

bool tg28_rail_is_core(tg28_rail_t rail) {
    return rail == TG28_RAIL_DCDC1 || rail == TG28_RAIL_BLDO2;
}

bool tg28_rail_has_pico_i2c_clamp(tg28_rail_t rail) {
    return rail == TG28_RAIL_ALDO1 || rail == TG28_RAIL_ALDO2;
}

bool tg28_rail_is_safe_all_ext(tg28_rail_t rail) {
    return rail == TG28_RAIL_ALDO3 || rail == TG28_RAIL_ALDO4 ||
           rail == TG28_RAIL_BLDO1 || rail == TG28_RAIL_DLDO1 ||
           rail == TG28_RAIL_DLDO2;
}

bool tg28_is_rail_disabled(tg28_rail_t rail) {
    if ((unsigned)rail >= TG28_RAIL_COUNT) return false;
    uint32_t m = __atomic_load_n(&s_rail_disable_mask, __ATOMIC_ACQUIRE);
    return (m & (1u << (unsigned)rail)) != 0u;
}

esp_err_t tg28_set_rail_disabled(tg28_rail_t rail, bool disabled) {
    if ((unsigned)rail >= TG28_RAIL_COUNT) return ESP_ERR_INVALID_ARG;
    if (disabled && tg28_rail_is_core(rail)) {
        ESP_LOGE(TAG, "拒绝禁用核心/主I2C钳位保护轨 %s（防系统掉电或主I2C失联）", tg28_rail_name(rail));
        return ESP_ERR_NOT_SUPPORTED;
    }
    uint8_t reg = 0, mask = 0;
    if (!en_bit_of(rail, &reg, &mask)) {
        ESP_LOGW(TAG, "轨 %s 无可控使能位（DCDC1 恒开 / DCDC2~4 预留）", tg28_rail_name(rail));
        return ESP_ERR_NOT_SUPPORTED;
    }
    const uint32_t bit = (1u << (unsigned)rail);
    if (disabled) {
        __atomic_fetch_or(&s_rail_disable_mask, bit, __ATOMIC_ACQ_REL);
        tg28_rail_disable_cb_t cb = __atomic_load_n(&s_rail_disable_cb, __ATOMIC_ACQUIRE);
        if (cb) cb(rail);
        if (!s_present) return ESP_OK;
        return cpet_i2c_update_bits(TG28_I2C_ADDR, reg, mask, 0x00);
    }
    __atomic_fetch_and(&s_rail_disable_mask, ~bit, __ATOMIC_ACQ_REL);
    return ESP_OK;
}

esp_err_t tg28_get_rail_info(tg28_rail_t rail, uint16_t* out_mv, bool* out_on, bool* out_locked_off) {
    if ((unsigned)rail >= TG28_RAIL_COUNT) return ESP_ERR_INVALID_ARG;
    if (out_locked_off) *out_locked_off = tg28_is_rail_disabled(rail);
    if (out_mv) *out_mv = 0;
    if (out_on) *out_on = false;
    if (!s_present) return ESP_ERR_INVALID_STATE;

    esp_err_t e = ESP_OK;
    uint8_t vreg = volt_reg_of(rail);
    if (vreg != 0 && out_mv) {
        uint8_t raw = 0;
        e |= cpet_i2c_read8(TG28_I2C_ADDR, vreg, &raw);
        uint8_t code = (uint8_t)(raw & 0x1Fu);
        if (rail == TG28_RAIL_DCDC1) {
            *out_mv = (uint16_t)(1500u + (uint16_t)code * 100u);
        } else if (rail == TG28_RAIL_DLDO2) {
            *out_mv = (uint16_t)(500u + (uint16_t)code * 50u);
        } else if (rail <= TG28_RAIL_DLDO1) {
            *out_mv = (uint16_t)(500u + (uint16_t)code * 100u);
        }
    }
    if (out_on) {
        uint8_t ereg = 0, emask = 0;
        if (en_bit_of(rail, &ereg, &emask)) {
            uint8_t ev = 0;
            e |= cpet_i2c_read8(TG28_I2C_ADDR, ereg, &ev);
            *out_on = (ev & emask) != 0;
        } else if (rail >= TG28_RAIL_DCDC1 && rail <= TG28_RAIL_DCDC4) {
            uint8_t ev = 0;
            e |= cpet_i2c_read8(TG28_I2C_ADDR, TG28_REG80_DCDC_EN, &ev);
            uint8_t dmask = (uint8_t)(1u << (unsigned)(rail - TG28_RAIL_DCDC1));
            *out_on = (ev & dmask) != 0;
        }
    }
    return e;
}

esp_err_t tg28_set_rail(tg28_rail_t rail, bool on) {
    if (!on && tg28_rail_is_core(rail)) {
        ESP_LOGE(TAG, "拒绝关断核心/主I2C钳位保护轨 %s（防系统掉电或主I2C失联）", tg28_rail_name(rail));
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (on && tg28_is_rail_disabled(rail)) {
        ESP_LOGW(TAG, "轨 %s 已被全局禁用锁熔断 (LOCKED_OFF)，拦截上电", tg28_rail_name(rail));
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t reg, mask;
    if (!en_bit_of(rail, &reg, &mask)) {
        ESP_LOGW(TAG, "轨 %d 无使能位（DCDC1 恒开 / DCDC2~4 预留）", (int)rail);
        return ESP_ERR_NOT_SUPPORTED;
    }
    return cpet_i2c_update_bits(TG28_I2C_ADDR, reg, mask, on ? mask : 0x00);
}

esp_err_t tg28_set_rail_mv(tg28_rail_t rail, uint16_t mv) {
    uint8_t reg = volt_reg_of(rail);
    if (!reg) return ESP_ERR_INVALID_ARG;
    if (rail == TG28_RAIL_DCDC1 && mv > 3400) {
        ESP_LOGW(TAG, "DCDC1 请求 %umV 越限，硬钳位至 3400mV (REG82<=0x13)", (unsigned)mv);
        mv = 3400;
    }
    return cpet_i2c_update_bits(TG28_I2C_ADDR, reg, 0x1F, volt_code(rail, mv));
}

/* ══════════════ 系统动作 ══════════════ */
/* 仅触发 REG10[0] 软关机；遵守 AGENTS.md 规则 4，绝不触碰禁写寄存器 0x22/0x23/0x61-0x68 */
esp_err_t tg28_poweroff(void) { return cpet_i2c_update_bits(TG28_I2C_ADDR, TG28_REG10_PMU_COMMON, 0x01, 0x01); }
esp_err_t tg28_restart(void)  { return cpet_i2c_update_bits(TG28_I2C_ADDR, TG28_REG10_PMU_COMMON, 0x02, 0x02); }
esp_err_t tg28_sleep(bool on){ return cpet_i2c_update_bits(TG28_I2C_ADDR, TG28_REG26_SLEEP_WAKE, 0x01, on ? 1 : 0); }

esp_err_t tg28_read_irq(uint8_t* st0, uint8_t* st1, uint8_t* st2) {
    esp_err_t e = cpet_i2c_read8(TG28_I2C_ADDR, TG28_REG48_IRQ_ST0, st0);
    e |= cpet_i2c_read8(TG28_I2C_ADDR, TG28_REG49_IRQ_ST1, st1);
    e |= cpet_i2c_read8(TG28_I2C_ADDR, TG28_REG4A_IRQ_ST2, st2);
    if (e == ESP_OK) {   /* 写 1 清零 */
        cpet_i2c_write8(TG28_I2C_ADDR, TG28_REG48_IRQ_ST0, *st0);
        cpet_i2c_write8(TG28_I2C_ADDR, TG28_REG49_IRQ_ST1, *st1);
        cpet_i2c_write8(TG28_I2C_ADDR, TG28_REG4A_IRQ_ST2, *st2);
    }
    return e;
}

esp_err_t pmic_tg28_pwron_irq_init(void) {
    /* 1. 使能 REG 0x41[3:0] (POS/NEG/LONG/SHORT)，保留 [7:4] VBUS/BAT 使能位 */
    esp_err_t e = cpet_i2c_update_bits(TG28_I2C_ADDR, TG28_REG41_IRQ_EN1,
                                       TG28_IRQ1_PWRON_MASK, TG28_IRQ1_PWRON_MASK);
    /* 2. 写 REG 0x49 = 0x0F 清除残留旧 PWRON 中断（W1C，不动 [7:4]） */
    e |= cpet_i2c_write8(TG28_I2C_ADDR, TG28_REG49_IRQ_ST1, TG28_IRQ1_PWRON_MASK);
    if (e == ESP_OK) {
        s_pwron_pressed    = false;
        s_pwron_pulse      = false;
        s_pwron_irq_inited = true;
    }
    return e;
}

esp_err_t pmic_tg28_poll_pwron(uint8_t *irq49_out, bool *pressed_out) {
    if (!s_pwron_irq_inited) {
        esp_err_t ie = pmic_tg28_pwron_irq_init();
        if (ie != ESP_OK) {
            if (irq49_out)   *irq49_out   = 0;
            if (pressed_out) *pressed_out = s_pwron_pressed;
            return ie;
        }
    }

    uint8_t st1 = 0;
    esp_err_t e = cpet_i2c_read8(TG28_I2C_ADDR, TG28_REG49_IRQ_ST1, &st1);
    if (e != ESP_OK) {
        if (irq49_out)   *irq49_out   = 0;
        if (pressed_out) *pressed_out = s_pwron_pressed;
        return e;
    }

    const uint8_t pwron_bits = (uint8_t)(st1 & TG28_IRQ1_PWRON_MASK);
    if (pwron_bits != 0) {
        /* 仅对置位比特写 1 清除（W1C），绝不误清 [7:4] */
        esp_err_t we = cpet_i2c_write8(TG28_I2C_ADDR, TG28_REG49_IRQ_ST1, pwron_bits);
        if (we != ESP_OK) {
            if (irq49_out)   *irq49_out   = st1;
            if (pressed_out) *pressed_out = s_pwron_pressed;
            return we;
        }
        s_pwron_last_nz = pwron_bits;
    }

    if (s_pwron_pulse) {
        s_pwron_pressed = false;
        s_pwron_pulse   = false;
    }

    const bool has_neg   = (pwron_bits & TG28_IRQ1_PWRON_NEG) != 0;
    const bool has_pos   = (pwron_bits & TG28_IRQ1_PWRON_POS) != 0;
    const bool has_press = (pwron_bits & (TG28_IRQ1_PWRON_SHORT | TG28_IRQ1_PWRON_LONG)) != 0;

    if (has_neg && !has_pos) {
        if (!s_pwron_pressed) {
            s_pwron_cnt++;
        }
        s_pwron_pressed = true;
    } else if (has_pos && !has_neg) {
        s_pwron_pressed = false;
    } else if (has_neg && has_pos) {
        /* 单次轮询周期内同时看到按下与松开：产生一次瞬态按下脉冲 */
        s_pwron_cnt++;
        s_pwron_pressed = true;
        s_pwron_pulse   = true;
    } else if (has_press && !s_pwron_pressed) {
        /* 仅见 SHORT/LONG 且无 NEG/POS：产生一次瞬态按下脉冲 */
        s_pwron_cnt++;
        s_pwron_pressed = true;
        s_pwron_pulse   = true;
    }

    if (irq49_out)   *irq49_out   = st1;
    if (pressed_out) *pressed_out = s_pwron_pressed;
    return ESP_OK;
}

void pmic_tg28_get_pwron_stats(uint8_t *last_irq49_out, uint32_t *press_cnt_out) {
    if (last_irq49_out) *last_irq49_out = s_pwron_last_nz;
    if (press_cnt_out)  *press_cnt_out  = s_pwron_cnt;
}

uint8_t tg28_charging_status(void) {
    /* 依据 AXP2101 / TG28-ESP 数据手册：
     * REG01H[2:0] 为实时只读充电状态（只读，非写 1 清零的中断）：
     *   000b (0): 涓流充电 (Tri-charge)
     *   001b (1): 预充电 (Pre-charge)
     *   010b (2): 恒流充电 (CC)
     *   011b (3): 恒压充电 (CV)
     *   100b (4): 充满 (Charge done)
     *   101b (5): 未充电 (Not charging)
     * REG01H[6:5] 为电池电流方向：01b = 充电中
     * 相比旧实现读 REG48H（写1清零的中断寄存器），读 REG01H 为实时无副作用只读，
     * 彻底解决 serial_repl / cpet_app_glue / hal_bridge 多处轮询互吃中断位导致充电状态闪烁的问题。*/
    uint8_t st2 = 0;
    if (cpet_i2c_read8(TG28_I2C_ADDR, TG28_REG01_PMU_STATUS2, &st2) == ESP_OK) {
        uint8_t chg_mode = st2 & 0x07;
        uint8_t dir = (st2 >> 5) & 0x03;
        uint8_t r = 0;
        if (chg_mode == 4) {
            r |= 2; /* bit1: 已充满 */
        } else if (chg_mode <= 3 || dir == 1) {
            r |= 1; /* bit0: 充电中 */
        }
        return r;
    }
    /* 读 REG01H 失败时的备用兜底（读中断状态） */
    uint8_t s0 = 0, s1 = 0, s2 = 0;
    if (tg28_read_irq(&s0, &s1, &s2) != ESP_OK) return 0;
    uint8_t r = 0;
    if (s0 & (1u << 5)) r |= 1;
    if (s0 & (1u << 4)) r |= 2;
    return r;
}

void tg28_dump(void) {
    static const char* names[TG28_RAIL_COUNT] = {
        "ALDO1 IMU", "ALDO2 气压/地磁/温湿", "ALDO3 GNSS", "ALDO4 屏使能",
        "BLDO1 手电", "BLDO2 音频(ES7210)", "DLDO1 电机", "DLDO2",
        "DCDC1 主轨", "DCDC2", "DCDC3", "DCDC4"};
    ESP_LOGI(TAG, "── 各轨状态（读回 REG90H/91H）──");
    for (int i = 0; i < TG28_RAIL_COUNT; i++) {
        uint8_t reg, mask;
        if (!en_bit_of((tg28_rail_t)i, &reg, &mask)) continue;
        uint8_t v = 0;
        if (cpet_i2c_read8(TG28_I2C_ADDR, reg, &v) == ESP_OK)
            ESP_LOGI(TAG, "   %-22s : %s", names[i], (v & mask) ? "ON" : "OFF");
    }
}
