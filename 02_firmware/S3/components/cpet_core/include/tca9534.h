#pragma once
/**
 * @file tca9534.h
 * @brief TCA9534 8-bit I²C GPIO 扩展器驱动（ESP-IDF 版，TP_I2C 400kHz）
 *
 * 寄存器：0x00 输入端口(读) / 0x01 输出端口(读写) / 0x02 极性反转 / 0x03 配置(1=输入)
 *
 * v29 板上**只有一颗**：`U15` @ **0x20**（A0/A1/A2 接地）
 *   P0~P3 = KEY1~KEY4（输入，按下=0，外部上拉）
 *   P4    = `TP_INT`（输入，触屏中断，严禁配成输出）
 *   P5    = `PICO_PWR_EN`（输出，**低=上电**，经 Q1 P-MOS）
 *   P6    = `PICO_PROG`（输出，USB 通道路由 U18.S）
 *   P7    = `TG_INT`（输入，PMIC IRQ 开漏，R12 4.7k 上拉）
 *
 * ⚠️ **上电默认所有 I/O = 高阻输入** ⇒ 外部电阻定默认电平（`R19` 上拉保 `TP_RST` 高）
 */

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t tca9534_init(uint8_t addr7);
esp_err_t tca9534_config(uint8_t in_mask);      /* 1=输入, 0=输出 */
esp_err_t tca9534_write_port(uint8_t val);
esp_err_t tca9534_read_port(uint8_t* val);
esp_err_t tca9534_set_pin(uint8_t pin, bool level);
esp_err_t tca9534_get_pin(uint8_t pin, bool* level);

/** rev A3 默认配置：P0~P4+P7 输入；输出 P5=1（PICO 断电，但已有电则保持）/ P6=1（USB 接 S3） */
esp_err_t tca9534_init_default(void);

#ifdef __cplusplus
}
#endif
