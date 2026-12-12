#pragma once
/**
 * @file cpet_i2c.h
 * @brief I²C 总线封装（**ESP-IDF 5.x 新 i2c_master API**）
 *
 * 迁移自 Arduino `Wire`：
 *   `Wire.begin(sda,scl,hz)`            → `cpet_i2c_init()`
 *   `Wire.beginTransmission(addr)` +    → `cpet_i2c_write_reg()` / `cpet_i2c_write()`
 *   `Wire.write()` + `Wire.endTransmission()`
 *   `Wire.requestFrom()` + `Wire.read()` → `cpet_i2c_read_reg()` / `cpet_i2c_read()`
 *
 * ⚠️ IDF 5.x 的新驱动是**线程安全**的（内部有互斥），多任务可并发调用。
 */

#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 初始化 TP_I2C（`CPET_I2C0_*`），可重复调用（幂等） */
esp_err_t cpet_i2c_init(void);

/** 全局可重入 I²C 总线锁（用于多步读-改-写原子操作，如 TCA9534 P5/P6 切换） */
bool cpet_i2c_lock(uint32_t timeout_ms);
void cpet_i2c_unlock(void);

/** 取总线句柄（供需要自建 device 的驱动用） */
i2c_master_bus_handle_t cpet_i2c_bus(void);

/** 为某从机地址获取（或创建）设备句柄；`hz`=0 用总线默认 400kHz */
i2c_master_dev_handle_t cpet_i2c_dev(uint16_t addr7, uint32_t hz);

/** 写寄存器：START | addr+W | reg | data[] | STOP */
esp_err_t cpet_i2c_write_reg(uint16_t addr7, uint8_t reg, const uint8_t* data, size_t len);

/** 读寄存器：START | addr+W | reg | RESTART | addr+R | data[] | STOP */
esp_err_t cpet_i2c_read_reg(uint16_t addr7, uint8_t reg, uint8_t* data, size_t len);

/** 便捷单字节 */
esp_err_t cpet_i2c_write8(uint16_t addr7, uint8_t reg, uint8_t val);
esp_err_t cpet_i2c_read8(uint16_t addr7, uint8_t reg, uint8_t* val);

/** 读-改-写（掩码写），用于 PMIC 的位域配置 */
esp_err_t cpet_i2c_update_bits(uint16_t addr7, uint8_t reg, uint8_t mask, uint8_t val);

/** 探测从机是否存在（返回 ESP_OK / ESP_ERR_NOT_FOUND） */
esp_err_t cpet_i2c_probe(uint16_t addr7);

#ifdef __cplusplus
}
#endif

esp_err_t cpet_i2c_recover(void);   /* 总线锁死恢复：9 时钟 + STOP */
