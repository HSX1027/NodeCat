/**
 * @file cpet_i2c.c
 * @brief I²C 总线封装实现（ESP-IDF 5.x 新 i2c_master API）
 */
#include "cpet_i2c.h"
#include "cpet_pins.h"
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char* TAG = "CPET_I2C";

#define CPET_I2C_MAX_DEV 8

static i2c_master_bus_handle_t s_bus = NULL;
static SemaphoreHandle_t       s_lock = NULL;
static portMUX_TYPE            s_lock_init_mux = portMUX_INITIALIZER_UNLOCKED;

static struct {
    uint16_t addr;
    uint32_t hz;
    i2c_master_dev_handle_t dev;
} s_devs[CPET_I2C_MAX_DEV];
static int s_ndev = 0;

bool cpet_i2c_lock(uint32_t timeout_ms) {
    if (!s_lock) {
        portENTER_CRITICAL(&s_lock_init_mux);
        if (!s_lock) {
            s_lock = xSemaphoreCreateRecursiveMutex();
        }
        portEXIT_CRITICAL(&s_lock_init_mux);
    }
    if (!s_lock) return false;
    return xSemaphoreTakeRecursive(s_lock, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void cpet_i2c_unlock(void) {
    if (s_lock) {
        xSemaphoreGiveRecursive(s_lock);
    }
}

static bool i2c_lock(void) {
    return cpet_i2c_lock(500);
}

static void i2c_unlock(void) {
    cpet_i2c_unlock();
}

static esp_err_t i2c_init_locked(void) {
    if (s_bus) return ESP_OK;

    i2c_master_bus_config_t cfg = {
        .i2c_port          = CPET_I2C0_PORT,
        .sda_io_num        = CPET_I2C0_SDA_GPIO,
        .scl_io_num        = CPET_I2C0_SCL_GPIO,
        .clk_source        = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .intr_priority     = 0,
        /* 板上 R14/R27 = 2.2kΩ 外部上拉 ⇒ 关内部上拉 */
        .flags.enable_internal_pullup = false,
    };
    esp_err_t err = i2c_new_master_bus(&cfg, &s_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus 失败: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "TP_I2C 就绪: SDA=GPIO%d SCL=GPIO%d %dHz（外部 2.2k 上拉）",
             CPET_I2C0_SDA_GPIO, CPET_I2C0_SCL_GPIO, CPET_I2C0_HZ);
    return ESP_OK;
}

static i2c_master_dev_handle_t i2c_dev_locked(uint16_t addr7, uint32_t hz) {
    if (!s_bus && i2c_init_locked() != ESP_OK) return NULL;
    if (!hz) hz = CPET_I2C0_HZ;
    for (int i = 0; i < s_ndev; i++) {
        if (s_devs[i].addr == addr7 && s_devs[i].hz == hz) return s_devs[i].dev;
    }
    if (s_ndev >= CPET_I2C_MAX_DEV) {
        ESP_LOGE(TAG, "设备表已满（%d）", CPET_I2C_MAX_DEV);
        return NULL;
    }
    i2c_device_config_t dcfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = addr7,
        .scl_speed_hz    = hz,
        .scl_wait_us     = 0,
        .flags.disable_ack_check = false,
    };
    i2c_master_dev_handle_t dev = NULL;
    esp_err_t err = i2c_master_bus_add_device(s_bus, &dcfg, &dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "add_device(0x%02X) 失败: %s", addr7, esp_err_to_name(err));
        return NULL;
    }
    s_devs[s_ndev].addr = addr7;
    s_devs[s_ndev].hz   = hz;
    s_devs[s_ndev].dev  = dev;
    s_ndev++;
    return dev;
}

static esp_err_t i2c_write_reg_locked(uint16_t addr7, uint8_t reg, const uint8_t* data, size_t len) {
    i2c_master_dev_handle_t dev = i2c_dev_locked(addr7, 0);
    if (!dev) return ESP_ERR_INVALID_STATE;
    uint8_t buf[16];
    if (len > sizeof(buf) - 1) return ESP_ERR_INVALID_SIZE;
    buf[0] = reg;
    if (len && data) memcpy(&buf[1], data, len);
    return i2c_master_transmit(dev, buf, len + 1, 100);
}

static esp_err_t i2c_read_reg_locked(uint16_t addr7, uint8_t reg, uint8_t* data, size_t len) {
    i2c_master_dev_handle_t dev = i2c_dev_locked(addr7, 0);
    if (!dev) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit_receive(dev, &reg, 1, data, len, 100);
}

esp_err_t cpet_i2c_init(void) {
    if (!i2c_lock()) return ESP_ERR_TIMEOUT;
    esp_err_t err = i2c_init_locked();
    i2c_unlock();
    return err;
}

i2c_master_bus_handle_t cpet_i2c_bus(void) { return s_bus; }

i2c_master_dev_handle_t cpet_i2c_dev(uint16_t addr7, uint32_t hz) {
    if (!i2c_lock()) return NULL;
    i2c_master_dev_handle_t dev = i2c_dev_locked(addr7, hz);
    i2c_unlock();
    return dev;
}

esp_err_t cpet_i2c_write_reg(uint16_t addr7, uint8_t reg, const uint8_t* data, size_t len) {
    if (!i2c_lock()) return ESP_ERR_TIMEOUT;
    esp_err_t err = i2c_write_reg_locked(addr7, reg, data, len);
    i2c_unlock();
    return err;
}

esp_err_t cpet_i2c_read_reg(uint16_t addr7, uint8_t reg, uint8_t* data, size_t len) {
    if (!i2c_lock()) return ESP_ERR_TIMEOUT;
    esp_err_t err = i2c_read_reg_locked(addr7, reg, data, len);
    i2c_unlock();
    return err;
}

esp_err_t cpet_i2c_write8(uint16_t addr7, uint8_t reg, uint8_t val) {
    return cpet_i2c_write_reg(addr7, reg, &val, 1);
}

esp_err_t cpet_i2c_read8(uint16_t addr7, uint8_t reg, uint8_t* val) {
    return cpet_i2c_read_reg(addr7, reg, val, 1);
}

esp_err_t cpet_i2c_update_bits(uint16_t addr7, uint8_t reg, uint8_t mask, uint8_t val) {
    if (!i2c_lock()) return ESP_ERR_TIMEOUT;
    uint8_t cur = 0;
    esp_err_t err = i2c_read_reg_locked(addr7, reg, &cur, 1);
    if (err == ESP_OK) {
        cur = (uint8_t)((cur & ~mask) | (val & mask));
        err = i2c_write_reg_locked(addr7, reg, &cur, 1);
    }
    i2c_unlock();
    return err;
}

esp_err_t cpet_i2c_probe(uint16_t addr7) {
    if (!i2c_lock()) return ESP_ERR_TIMEOUT;
    esp_err_t err = i2c_init_locked();
    if (err == ESP_OK) {
        err = i2c_master_probe(s_bus, addr7, 100);
    }
    i2c_unlock();
    return err;
}
