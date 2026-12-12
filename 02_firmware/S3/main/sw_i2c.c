/**
 * @file sw_i2c.c
 * @brief 纯软件 I2C 主机实现（GPIO 位翻转，100 kHz 量级）
 */
#include "sw_i2c.h"

#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "cpet_pins.h"

#define SW_SDA  CPET_I2C0_SDA_GPIO
#define SW_SCL  CPET_I2C0_SCL_GPIO

/* 半周期延时：约 5 us → ≤100 kHz */
static inline void sw_dly(void)
{
    esp_rom_delay_us(5);
}

static inline void sda_low(void)  { gpio_set_level(SW_SDA, 0); }
static inline void sda_high(void) { gpio_set_level(SW_SDA, 1); }
static inline void scl_low(void)  { gpio_set_level(SW_SCL, 0); }
static inline void scl_high(void) { gpio_set_level(SW_SCL, 1); }
static inline int  sda_read(void) { return gpio_get_level(SW_SDA); }

void sw_i2c_init(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << SW_SDA) | (1ULL << SW_SCL),
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,   /* 关键：开漏输出 + 保留输入，才能读 ACK */
        .pull_up_en = GPIO_PULLUP_DISABLE,   /* 板上已有 2.2k 外部上拉 */
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
    sda_high();
    scl_high();
    sw_dly();
}

static void sw_pins_mode(gpio_mode_t mode)
{
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << SW_SDA) | (1ULL << SW_SCL),
        .mode = mode,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
}

void sw_i2c_set_pushpull(int pushpull)
{
    sw_pins_mode(pushpull ? GPIO_MODE_INPUT_OUTPUT : GPIO_MODE_INPUT_OUTPUT_OD);
    sda_high();
    scl_high();
    sw_dly();
}

static void sw_start(void)
{
    sda_high(); scl_high(); sw_dly();
    sda_low();  sw_dly();
    scl_low();  sw_dly();
}

static void sw_stop(void)
{
    sda_low();  sw_dly();
    scl_high(); sw_dly();
    sda_high(); sw_dly();
}

/* 返回 1 = 收到 ACK，0 = NACK/无应答 */
static int sw_write_byte(uint8_t b)
{
    for (int i = 0; i < 8; i++) {
        if (b & 0x80) sda_high(); else sda_low();
        b = (uint8_t)(b << 1);
        sw_dly();
        scl_high(); sw_dly();
        scl_low();  sw_dly();
    }
    sda_high();          /* 释放 SDA，等从机拉低表示 ACK */
    sw_dly();
    scl_high(); sw_dly();
    int ack = (sda_read() == 0) ? 1 : 0;
    scl_low();  sw_dly();
    return ack;
}

static uint8_t sw_read_byte(int send_ack)
{
    uint8_t v = 0;
    sda_high();
    for (int i = 0; i < 8; i++) {
        sw_dly();
        scl_high(); sw_dly();
        v = (uint8_t)((v << 1) | (sda_read() & 1));
        scl_low();  sw_dly();
    }
    if (send_ack) sda_low(); else sda_high();
    sw_dly();
    scl_high(); sw_dly();
    scl_low();  sw_dly();
    sda_high();
    return v;
}

int sw_i2c_write(uint8_t addr7, const uint8_t *buf, int len)
{
    sw_start();
    if (!sw_write_byte((uint8_t)(addr7 << 1))) { sw_stop(); return -1; }
    for (int i = 0; i < len; i++) {
        if (!sw_write_byte(buf[i])) { sw_stop(); return -2; }
    }
    sw_stop();
    return 0;
}

int sw_i2c_read(uint8_t addr7, uint8_t reg, uint8_t *buf, int len)
{
    sw_start();
    if (!sw_write_byte((uint8_t)(addr7 << 1))) { sw_stop(); return -1; }
    if (!sw_write_byte(reg))                   { sw_stop(); return -2; }
    sw_start();                                 /* repeated START */
    if (!sw_write_byte((uint8_t)((addr7 << 1) | 1))) { sw_stop(); return -3; }
    for (int i = 0; i < len; i++) {
        buf[i] = sw_read_byte(i < (len - 1));   /* 最后一字节 NACK */
    }
    sw_stop();
    return 0;
}

int sw_i2c_write_reg(uint8_t addr7, uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };
    return sw_i2c_write(addr7, b, 2);
}

int sw_i2c_read_reg(uint8_t addr7, uint8_t reg, uint8_t *val)
{
    return sw_i2c_read(addr7, reg, val, 1);
}
