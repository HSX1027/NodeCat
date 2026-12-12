/**
 * @file cpet_pins_revA3.h
 * @brief **rev A3 硬件对齐增量** —— 只新增定义，不修改任何既有语义（非破坏性）
 *
 * 背景（2026-10-24）：
 *   rev A3 原理图（228 器件/163 网络）相对固件 v0.10.29 的引脚表有 **1 处语义变更 + 1 根新线**：
 *     · TCA9534 **P4**：旧 `TP_RST`(输出) ⇒ 新 **`TP_INT`(输入，触屏中断，低有效)**
 *     · 新增 **`S3_WAKE`**：PICO IO8 → S3 **GPIO21**（开漏低脉冲 10 ms；S3 用 ext1 ANY_LOW 唤醒）
 *   另：`AMOLED_RST` / `TP_RST` 在硬件上已改为 **RC 上电复位**（10 kΩ + 1 µF ≈ 10 ms，
 *   满足 CO5300「VDDI 上电→RESET 拉高 ≥10 ms」），**固件不应再驱动它们**。
 *
 * 用法：在 `cpet_pins.h` 末尾加一行
 *     #include "cpet_pins_revA3.h"
 * 然后按 §3 的迁移表改调用点（本文件不替调用点做决定，避免破坏既有构建）。
 */
#ifndef CPET_PINS_REV_A3_H
#define CPET_PINS_REV_A3_H

#define CPET_FW_REV_A3 1

/* ── 1. TCA9534 端口（rev A3 语义） ───────────────────────────────── */
#define CPET_TCA_P_KEY1        0   /* 输入：电源键，与 PMIC PWRON 共网，按下=0（不变） */
#define CPET_TCA_P_KEY2        1   /* 输入（不变） */
#define CPET_TCA_P_KEY3        2   /* 输入（不变） */
#define CPET_TCA_P_KEY4        3   /* 输入（不变） */
#define CPET_TCA_P_TP_INT      4   /* ★ 输入：触屏中断（低有效）—— 取代旧 CPET_TCA_P_TP_RST */
#define CPET_TCA_P_PICO_PWR_EN 5   /* 输出：低=PICO 上电（不变；R5 已改接源极，语义不变） */
#define CPET_TCA_P_PICO_PROG   6   /* 输出：USB 复用 U18.S，低=CH340 侧（不变） */
#define CPET_TCA_P_TG_INT      7   /* 输入：PMIC IRQ（不变） */

/* ── 2. 新增唤醒链 ───────────────────────────────────────────────── */
#define CPET_S3_WAKE_GPIO      21  /* S3：ext1 ANY_LOW 唤醒输入（外部 10 kΩ 上拉） */
#define CPET_PICO_S3_WAKE_OUT   8  /* PICO：输出到 S3_WAKE 的脉冲脚（低 10 ms） */
#define CPET_PICO_WAKE_TCA_INT 32  /* PICO：TCA INT# 输入（gpio_wakeup LOW） */
#define CPET_PICO_WAKE_IMU_INT 20  /* PICO：IMU INT1 输入 */

/* ── 3. 迁移表（改调用点时照此办理） ─────────────────────────────── */
/*  CPET_TCA_P_TP_RST   → 已删除（v0.10.54）；P4 是输入，读它判断触摸  */
/*  CPET_LCD_RST_GPIO / CPET_TCA_INT_GPIO / CPET_TP_INT_GPIO → 已删除   */
/*     GPIO21 现在是 S3_WAKE；GPIO44 悬空；GPIO45 只是 strap           */
/*  amoled_reset()/tp_reset() → 删除 GPIO 驱动，仅保留软复位命令       */
/*  GPIO45               → **禁止使用**（仅 VDD_SPI strap，外部 R15 下拉）*/
/*  TCA P0               → **永不配成输出**（输出低＝按住电源键）        */

/* ── 4. PMIC / 传感器地址（与 rev A3 硬件 strap 一致） ────────────── */
#define CPET_ADDR_QMI8658A   0x6B  /* SDO/SA0=GND：RevD 手册 SA0=0 -> 0x6B（备用 0x6A，PICO 侧探测） */
#define CPET_ADDR_DPS368     0x76  /* SDO=GND（备用 0x77，PICO 侧探测） */
#define CPET_ADDR_QMC5883P   0x2C  /* 手册默认地址（0x0D 是旧型号 QMC5883L） */
#define CPET_ADDR_ES7210     0x41
#define CPET_ADDR_TCA9534    0x20
#define CPET_ADDR_TP_CST820  0x15

/* ── 5. PMIC 寄存器基线（rev A3） ─────────────────────────────────── */
#define CPET_PMIC_REG80_DCDC4_OFF  0x00  /* 关闭 DCDC4（外围未接） */
#define CPET_PMIC_REG55_TS_HOT     0x7B  /* 45 ℃ */
#define CPET_PMIC_REG54_TS_COLD    0x2C  /* 0 ℃  */
/* ADC_5V 恒约 2.5 V（升压常开）⇒ 判 USB 请用 reg00H[5] / reg49H[7] */

#endif /* CPET_PINS_REV_A3_H */
