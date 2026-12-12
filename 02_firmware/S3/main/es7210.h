#pragma once
/**
 * @file es7210.h
 * @brief ES7210 四通道音频 ADC 驱动（ESP-IDF 版，TP_I2C 400kHz，地址 0x41）
 *
 * 供电：PMIC `BLDO2`（3.3V）
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 省电：**用软件 power-down，绝不关 `BLDO2`**
 * ══════════════════════════════════════════════════════════════════════════
 * ES7210 挂 **`TP_I2C`**，而上拉（`R14`/`R27` = 2.2kΩ）在 **`VCC_3V3_SYS`（常开）**
 * ⇒ 若关 `BLDO2` 而 3V3_SYS 仍在：`(3.3−0.7)/2.2k = 1.18mA` 每线，双线 **2.36mA**
 * ⇒ 直接打破 L3 的 <1mA 目标，并把 ES7210 抬到 ~2.6V 半供电。
 * **✅ 正解：`BLDO2` 保持 ON，用 `REG06=0x07` 软件下电（µA 级）。**
 *
 * 寄存器表来源：Espressif 官方 ADF 驱动（`Datasheets/_notes/_dl/es7210_adf.{h,c}`）
 *   `REG00` 复位 `0xFF→0x41` · `REG01` 关 ADC 时钟 `0x1F` · **`REG06` 掉电 `0x07`/上电 `0x00`**
 *   `REG09/0A` 状态周期 · `REG11/12` 采样格式/引脚 · `REG40` 模拟电源 · `REG4B` MIC bias+ADC+PGA
 */

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ES7210_ADDR7   0x41

/* 寄存器 */
#define ES7210_REG_RESET        0x00
#define ES7210_REG_CLOCK_OFF    0x01
#define ES7210_REG_MAINCLK      0x02
#define ES7210_REG_MASTER_CLK   0x03
#define ES7210_REG_LRCK_DIVH    0x04
#define ES7210_REG_LRCK_DIVL    0x05
#define ES7210_REG_POWER_DOWN   0x06   /* 🔴 0x07=全下电 / 0x00=上电 */
#define ES7210_REG_OSR          0x07
#define ES7210_REG_MODE_CFG     0x08
#define ES7210_REG_TIME_CTL0    0x09
#define ES7210_REG_TIME_CTL1    0x0A
#define ES7210_REG_SDP_IF1      0x11
#define ES7210_REG_SDP_IF2      0x12
#define ES7210_REG_ANALOG       0x40
#define ES7210_REG_MIC12_BIAS   0x41
#define ES7210_REG_MIC34_BIAS   0x42
#define ES7210_REG_MIC1_GAIN    0x43
#define ES7210_REG_MIC2_GAIN    0x44
#define ES7210_REG_MIC3_GAIN    0x45
#define ES7210_REG_MIC4_GAIN    0x46
#define ES7210_REG_MIC1_POWER   0x47
#define ES7210_REG_MIC2_POWER   0x48
#define ES7210_REG_MIC3_POWER   0x49
#define ES7210_REG_MIC4_POWER   0x4A
#define ES7210_REG_MIC12_POWER  0x4B
#define ES7210_REG_MIC34_POWER  0x4C
/* ADC1~4 高通滤波（官方序列会写 0x2A/0x0A 两组） */
#define ES7210_ADC34_HPF2       0x20
#define ES7210_ADC34_HPF1       0x21
#define ES7210_ADC12_HPF2       0x22
#define ES7210_ADC12_HPF1       0x23

esp_err_t es7210_init(void);
bool      es7210_present(void);
esp_err_t es7210_reset(void);

/** 🔴 省电核心：软件 power-down（**不动 BLDO2**） */
esp_err_t es7210_standby(void);
esp_err_t es7210_wake(void);

/** 完整初始化（48kHz / MCLK 12.288MHz / 从模式 / 2 通道 / 30dB / bias 2.87V）
 *  序列对齐 espressif/es7210 官方组件；分频系数取 48k@12.288MHz 那一行 */
esp_err_t es7210_config_48k_2ch(void);

/** 读回关键寄存器并打印一行 "@T ES7210 regs ..."（排查无声用） */
void es7210_dump_key_regs(void);

esp_err_t es7210_write8(uint8_t reg, uint8_t val);
esp_err_t es7210_read8(uint8_t reg, uint8_t* val);

#ifdef __cplusplus
}
#endif
