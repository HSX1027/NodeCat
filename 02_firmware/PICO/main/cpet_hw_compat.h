#pragma once
/**
 * @file cpet_hw_compat.h
 * @brief PICO 侧硬件兼容垫层（Wire / HardwareSerial / math 常量）
 *
 * 补齐 `cpet_compat.h` 未覆盖、而业务代码实际用到的 Arduino API：
 *   Wire.begin(sda,scl,hz) / beginTransmission / write / endTransmission /
 *   requestFrom / read / available      -> ESP-IDF 5.x i2c_master
 *   HardwareSerial(port) / begin / available / read / write / print
 *                                        -> ESP-IDF uart
 *   PI / atan2f / sqrtf / ...            -> <math.h> + Arduino 常量
 *
 * 📌 迁移过渡用。P4 阶段建议直接调 IDF API。
 */

#include "cpet_compat.h"
#include <math.h>

extern "C" {
#include "driver/i2c_master.h"
#include "driver/uart.h"
}

#ifndef PI
#define PI 3.14159265358979323846f
#endif
#ifndef TWO_PI
#define TWO_PI (2.0f * PI)
#endif
#ifndef DEG_TO_RAD
#define DEG_TO_RAD 0.017453292519943295769f
#endif
/* Arduino 串口配置常量 */
#ifndef SERIAL_8N1
#define SERIAL_8N1 0x800001c
#endif

#ifndef RAD_TO_DEG
#define RAD_TO_DEG 57.295779513082320877f
#endif

/* ══════════════════════════════════════════════════════════════════════════
 * Wire —— Arduino I2C 外壳（ESP-IDF 5.x 新 i2c_master API）
 * ══════════════════════════════════════════════════════════════════════════ */
class CpetWire {
public:
    esp_err_t begin(int sda, int scl, uint32_t hz = 400000) {
        if (bus_) return ESP_OK;
        hz_ = hz;
        i2c_master_bus_config_t cfg = {};
        cfg.i2c_port          = I2C_NUM_0;
        cfg.sda_io_num        = (gpio_num_t)sda;
        cfg.scl_io_num        = (gpio_num_t)scl;
        cfg.clk_source        = I2C_CLK_SRC_DEFAULT;
        cfg.glitch_ignore_cnt = 7;
        /* 对齐 bringup_pico：开启内部上拉，消除 i2c.master 上拉检测警告 */
        cfg.flags.enable_internal_pullup = true;
        return i2c_new_master_bus(&cfg, &bus_);
    }

    void beginTransmission(uint8_t addr) {
        cur_ = addr;
        txlen_ = 0;
        rep_pending_ = false;
    }
    size_t write(uint8_t b) {
        if (txlen_ < sizeof(tx_)) tx_[txlen_++] = b;
        return 1;
    }
    size_t write(const uint8_t* p, size_t n) {
        for (size_t i = 0; i < n; i++) write(p[i]);
        return n;
    }
    uint8_t endTransmission(bool stop = true) {
        if (!bus_) return 4;
        if (txlen_ == 0) {
            rep_pending_ = false;
            return i2c_master_probe(bus_, cur_, 100) == ESP_OK ? 0 : 4;
        }
        i2c_master_dev_handle_t d = dev(cur_);
        if (!d) {
            rep_pending_ = false;
            return 4;
        }
        if (!stop) {
            /* Repeated-START：暂存待发字节，由紧接着的 requestFrom() 走 i2c_master_transmit_receive */
            rep_pending_ = true;
            return 0;
        }
        rep_pending_ = false;
        return i2c_master_transmit(d, tx_, txlen_, 100) == ESP_OK ? 0 : 4;
    }

    size_t requestFrom(uint8_t addr, size_t n) {
        rxlen_ = 0;
        rxpos_ = 0;
        i2c_master_dev_handle_t d = dev(addr);
        if (!d || n == 0) {
            rep_pending_ = false;
            return 0;
        }
        if (n > sizeof(rx_)) n = sizeof(rx_);
        esp_err_t e;
        if (rep_pending_ && addr == cur_ && txlen_ > 0) {
            rep_pending_ = false;
            e = i2c_master_transmit_receive(d, tx_, txlen_, rx_, n, 100);
            txlen_ = 0;
        } else {
            rep_pending_ = false;
            e = i2c_master_receive(d, rx_, n, 100);
        }
        rxlen_ = (e == ESP_OK) ? n : 0;
        return rxlen_;
    }
    int available() { return (int)(rxlen_ - rxpos_); }
    int read() { return (rxpos_ < rxlen_) ? rx_[rxpos_++] : -1; }

private:
    i2c_master_bus_handle_t bus_ = nullptr;
    uint32_t hz_ = 400000;

    /* 简易设备句柄缓存（按地址索引）*/
    struct { uint8_t addr; i2c_master_dev_handle_t h; } cache_[8] = {};
    int ncache_ = 0;

    i2c_master_dev_handle_t dev(uint8_t addr) {
        if (!bus_) return nullptr;
        for (int i = 0; i < ncache_; i++)
            if (cache_[i].addr == addr) return cache_[i].h;
        if (ncache_ >= 8) return nullptr;
        i2c_device_config_t dc = {};
        dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        dc.device_address  = addr;
        dc.scl_speed_hz    = hz_;
        i2c_master_dev_handle_t h = nullptr;
        if (i2c_master_bus_add_device(bus_, &dc, &h) != ESP_OK) return nullptr;
        cache_[ncache_].addr = addr;
        cache_[ncache_].h    = h;
        ncache_++;
        return h;
    }

    uint8_t cur_ = 0;
    uint8_t tx_[64] = {};
    size_t  txlen_ = 0;
    bool    rep_pending_ = false;
    uint8_t rx_[64] = {};
    size_t  rxlen_ = 0;
    size_t  rxpos_ = 0;
};

/* ══════════════════════════════════════════════════════════════════════════
 * HardwareSerial —— Arduino UART 外壳（GNSS ATGM336H 用）
 * ══════════════════════════════════════════════════════════════════════════ */
class HardwareSerial {
public:
    explicit HardwareSerial(int port) : port_((uart_port_t)port) {}

    void begin(unsigned long baud, uint32_t cfg = 0x800001c, int rx = -1, int tx = -1) {
        (void)cfg;
        uart_config_t c = {};
        c.baud_rate = (int)baud;
        c.data_bits = UART_DATA_8_BITS;
        c.parity    = UART_PARITY_DISABLE;
        c.stop_bits = UART_STOP_BITS_1;
        c.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
        c.source_clk = UART_SCLK_DEFAULT;
        uart_driver_install(port_, 1024, 0, 0, nullptr, 0);
        uart_param_config(port_, &c);
        if (rx >= 0 || tx >= 0)
            uart_set_pin(port_, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    }

    int available() {
        size_t n = 0;
        uart_get_buffered_data_len(port_, &n);
        return (int)n;
    }
    int read() {
        uint8_t b = 0;
        return (uart_read_bytes(port_, &b, 1, 0) == 1) ? (int)b : -1;
    }
    size_t write(uint8_t b) { return uart_write_bytes(port_, &b, 1); }
    size_t write(const uint8_t* p, size_t n) { return uart_write_bytes(port_, p, n); }
    size_t print(const char* s) { return s ? uart_write_bytes(port_, s, strlen(s)) : 0; }
    size_t println(const char* s) { size_t n = print(s); n += print("\r\n"); return n; }
    void flush() { uart_wait_tx_done(port_, pdMS_TO_TICKS(100)); }

private:
    uart_port_t port_;
};

/* 全局实例（与 Arduino 同名，业务代码无需改）*/
extern CpetWire Wire;
