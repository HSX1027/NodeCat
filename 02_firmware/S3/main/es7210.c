/**
 * @file es7210.c
 * @brief ES7210 音频 ADC 驱动实现（ESP-IDF）
 *
 * 省电策略见 es7210.h 头部：**软件 power-down，不关 BLDO2**。
 */
#include "es7210.h"
#include <stdio.h>
#include "cpet_i2c.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "ES7210";
static bool s_present = false;

esp_err_t es7210_write8(uint8_t reg, uint8_t val) {
    return cpet_i2c_write8(ES7210_ADDR7, reg, val);
}
esp_err_t es7210_read8(uint8_t reg, uint8_t* val) {
    return cpet_i2c_read8(ES7210_ADDR7, reg, val);
}

esp_err_t es7210_init(void) {
    esp_err_t e = cpet_i2c_probe(ES7210_ADDR7);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "❌ @0x%02X 无应答", ES7210_ADDR7);
        s_present = false;
        return e;
    }
    s_present = true;
    ESP_LOGI(TAG, "✅ ES7210 @0x%02X 就绪（供电 BLDO2，**L3 时保持 ON**）", ES7210_ADDR7);
    return ESP_OK;
}

bool es7210_present(void) { return s_present; }

esp_err_t es7210_reset(void) {
    esp_err_t e = es7210_write8(ES7210_REG_RESET, 0xFF);
    vTaskDelay(pdMS_TO_TICKS(10));
    e |= es7210_write8(ES7210_REG_RESET, 0x41);
    vTaskDelay(pdMS_TO_TICKS(10));
    return e;
}

/* ══════════════ 🔴 省电核心 ══════════════ */
esp_err_t es7210_standby(void) {
    /* REG06 = 0x07 ⇒ ADC / 模拟 / 参考全下电；顺带关 ADC 时钟 */
    esp_err_t e = es7210_write8(ES7210_REG_POWER_DOWN, 0x07);
    e |= es7210_write8(ES7210_REG_CLOCK_OFF, 0x1F);
    ESP_LOGI(TAG, "已进软件 power-down（REG06=0x07；**BLDO2 保持 ON**）");
    return e;
}

esp_err_t es7210_wake(void) {
    esp_err_t e = es7210_write8(ES7210_REG_CLOCK_OFF, 0x00);
    e |= es7210_write8(ES7210_REG_POWER_DOWN, 0x00);
    vTaskDelay(pdMS_TO_TICKS(20));      /* 手册要求的上电稳定时间 */
    ESP_LOGI(TAG, "已恢复（REG06=0x00）");
    return e;
}

/* ══════════════ 初始化序列 ══════════════
 * 2026-11-28 修正：原序列缺 MIC 偏置/供电/模拟参考，实测 peak 恒为 0（无声）。
 * 现按 Espressif 官方组件 espressif/es7210（managed_components）的
 * es7210_config_codec() 原样搬运，参数取 48kHz / MCLK 12.288MHz 那一行系数：
 *   REG07=0x20(OSR)  REG02=0xC1(adc_div=1|doubler=1|dll=1)  REG04/05=0x01/0x00(LRCK=MCLK/256)
 * 本板 BOM：MIC1/MIC2 = ZTS6216 模拟驻极体，VDD 由 ES7210 的 MICBIAS12 经 0Ω 供电
 * （netlist: MICBIAS12 → R51/R47 → MIC1/MIC2 VDD），所以偏置和 MIC power 必须打开。
 */
esp_err_t es7210_config_48k_2ch(void)
{
    esp_err_t e = ESP_OK;
#define W(reg, val) do { e |= es7210_write8((reg), (val)); } while (0)

    /* 1) 软复位 + 上电建立时间 */
    W(ES7210_REG_RESET,     0xFF);
    W(ES7210_REG_RESET,     0x32);
    W(ES7210_REG_TIME_CTL0, 0x30);
    W(ES7210_REG_TIME_CTL1, 0x30);
    /* 2) ADC1~4 高通滤波 */
    W(ES7210_ADC12_HPF1,    0x2A);
    W(ES7210_ADC12_HPF2,    0x0A);
    W(ES7210_ADC34_HPF1,    0x2A);
    W(ES7210_ADC34_HPF2,    0x0A);
    /* 3) 数据格式：标准 I2S + 16bit（REG11 = fmt|0x60），非 TDM */
    W(ES7210_REG_SDP_IF1,   0x60);
    W(ES7210_REG_SDP_IF2,   0x00);
    /* 4) 模拟电源 + VMID */
    W(ES7210_REG_ANALOG,    0xC3);
    /* 5) MIC 偏置 2.87V（ZTS6216 允许 1.5~3.6V）+ 30dB 增益 */
    W(ES7210_REG_MIC12_BIAS, 0x70);
    W(ES7210_REG_MIC34_BIAS, 0x70);
    W(ES7210_REG_MIC1_GAIN,  0x1A);   /* 10=30dB，再 |0x10 */
    W(ES7210_REG_MIC2_GAIN,  0x1A);
    W(ES7210_REG_MIC3_GAIN,  0x1A);
    W(ES7210_REG_MIC4_GAIN,  0x1A);
    /* 6) MIC1~4 上电 */
    W(ES7210_REG_MIC1_POWER, 0x08);
    W(ES7210_REG_MIC2_POWER, 0x08);
    W(ES7210_REG_MIC3_POWER, 0x08);
    W(ES7210_REG_MIC4_POWER, 0x08);
    /* 7) 48kHz / MCLK=12.288MHz 系数 */
    W(ES7210_REG_OSR,        0x20);
    W(ES7210_REG_MAINCLK,    0xC1);
    W(ES7210_REG_LRCK_DIVH,  0x01);
    W(ES7210_REG_LRCK_DIVL,  0x00);
    /* 8) DLL 下电，再打开 MIC bias + ADC + PGA */
    W(ES7210_REG_POWER_DOWN, 0x04);
    W(ES7210_REG_MIC12_POWER, 0x0F);
    W(ES7210_REG_MIC34_POWER, 0x0F);
    /* 9) 使能 */
    W(ES7210_REG_RESET,      0x71);
    W(ES7210_REG_RESET,      0x41);
    W(ES7210_REG_CLOCK_OFF,  0x00);
#undef W

    if (e == ESP_OK) ESP_LOGI(TAG, "初始化完成（48kHz / 从模式 / 2 通道 / 30dB / bias 2.87V）");
    else             ESP_LOGW(TAG, "初始化部分写入失败: 0x%X", e);
    return e;
}

/* 读回关键寄存器，确认写入生效（排查"全是 0"用） */
void es7210_dump_key_regs(void)
{
    static const uint8_t regs[] = { 0x00, 0x02, 0x06, 0x07, 0x11, 0x12,
                                    0x40, 0x41, 0x42, 0x43, 0x44, 0x47, 0x48, 0x4B };
    char line[160];
    int n = 0;
    n += snprintf(line + n, sizeof(line) - n, "@T ES7210 regs");
    for (size_t i = 0; i < sizeof(regs); i++) {
        uint8_t v = 0;
        if (es7210_read8(regs[i], &v) != ESP_OK) v = 0xEE;
        n += snprintf(line + n, sizeof(line) - n, " %02X=%02X", regs[i], v);
    }
    printf("%s\n", line);
}
