/**
 * @file sw_i2c.h
 * @brief 纯软件（GPIO 位翻转）I2C 主机 —— 绕开 IDF driver_ng 与 legacy driver 的冲突/异常
 *
 * 用途：板 2 上 IDF 硬件 I2C 事务稳定超时（GPIO 位翻转却能通），
 *       用本模块直接访问 PMIC，完成"读 REG82 → 写 3.3V → 打开传感器轨"等关键配置。
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 初始化：把 SDA/SCL 配成 输入+开漏输出（必须保留输入，否则读不到 ACK） */
void sw_i2c_init(void);

/** 切换驱动方式：true=推挽（可顶穿未上电器件的 ESD 钳位，但 ACL 读不可靠）
 *              false=开漏（正常 I2C，可正确读 ACK/数据） */
void sw_i2c_set_pushpull(int pushpull);

/** 写：addr7 为 7 位地址；buf/len 为要写的字节（寄存器地址 + 数据） */
int sw_i2c_write(uint8_t addr7, const uint8_t *buf, int len);

/** 读：先写寄存器地址，再读 len 字节 */
int sw_i2c_read(uint8_t addr7, uint8_t reg, uint8_t *buf, int len);

/** 单寄存器读写便捷接口；返回 0 成功 */
int sw_i2c_write_reg(uint8_t addr7, uint8_t reg, uint8_t val);
int sw_i2c_read_reg(uint8_t addr7, uint8_t reg, uint8_t *val);

#ifdef __cplusplus
}
#endif
