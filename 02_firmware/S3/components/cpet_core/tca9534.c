/**
 * @file tca9534.c
 * @brief TCA9534 驱动实现（ESP-IDF 版）
 */
#include "tca9534.h"
#include "cpet_i2c.h"
#include "cpet_pins.h"
#include "esp_log.h"

static const char* TAG = "TCA9534";
static uint8_t s_addr = 0;
static uint8_t s_out  = 0;   /* 输出端口影子缓存（仅作读失败回退） */

#define REG_IN   0x00
#define REG_OUT  0x01
#define REG_POL  0x02
#define REG_CFG  0x03

static uint8_t tca9534_default_in_mask(void) {
    return (uint8_t)((1u << CPET_TCA_P_KEY1) | (1u << CPET_TCA_P_KEY2) |
                     (1u << CPET_TCA_P_KEY3) | (1u << CPET_TCA_P_KEY4) |
                     (1u << CPET_TCA_P_TP_INT) |
                     (1u << CPET_TCA_P_TG_INT));
}

esp_err_t tca9534_init(uint8_t addr7) {
    s_addr = addr7;
    if (!cpet_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    esp_err_t e = cpet_i2c_probe(addr7);
    if (e != ESP_OK) {
        cpet_i2c_unlock();
        ESP_LOGE(TAG, "❌ U15 @0x%02X 无应答", addr7);
        return e;
    }
    uint8_t cur = 0;
    if (cpet_i2c_read8(addr7, REG_OUT, &cur) == ESP_OK) {
        s_out = cur;
    }
    cpet_i2c_unlock();
    ESP_LOGI(TAG, "U15 @0x%02X 就绪", addr7);
    return ESP_OK;
}

esp_err_t tca9534_config(uint8_t in_mask) {
    if (!cpet_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    esp_err_t e = cpet_i2c_write8(s_addr, REG_CFG, in_mask);
    cpet_i2c_unlock();
    return e;
}

esp_err_t tca9534_write_port(uint8_t val) {
    if (!cpet_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    esp_err_t e = cpet_i2c_write8(s_addr, REG_OUT, val);
    if (e == ESP_OK) s_out = val;
    cpet_i2c_unlock();
    return e;
}

esp_err_t tca9534_read_port(uint8_t* val) {
    return cpet_i2c_read8(s_addr, REG_IN, val);
}

esp_err_t tca9534_set_pin(uint8_t pin, bool level) {
    if (pin > 7) return ESP_ERR_INVALID_ARG;
    const uint8_t in_mask = tca9534_default_in_mask();
    if ((in_mask & (uint8_t)(1u << pin)) != 0u) {
        ESP_LOGE(TAG, "拒绝写入 TCA9534 输入引脚 P%u (in_mask=0x%02X)", (unsigned)pin, in_mask);
        return ESP_ERR_INVALID_ARG;
    }
    if (!cpet_i2c_lock(50)) return ESP_ERR_TIMEOUT;

    uint8_t cfg = 0;
    if (cpet_i2c_read8(s_addr, REG_CFG, &cfg) == ESP_OK && cfg != in_mask) {
        ESP_LOGW(TAG, "检测到 REG_CFG=0x%02X 漂移，恢复为 0x%02X (保护 P4=TP_INT 输入)", cfg, in_mask);
        (void)cpet_i2c_write8(s_addr, REG_CFG, in_mask);
    }

    uint8_t cur = s_out;
    if (cpet_i2c_read8(s_addr, REG_OUT, &cur) != ESP_OK) {
        cur = s_out;
    }
    if (level) cur |=  (uint8_t)(1u << pin);
    else       cur &= (uint8_t)~(1u << pin);

    esp_err_t e = cpet_i2c_write8(s_addr, REG_OUT, cur);
    if (e == ESP_OK) s_out = cur;
    cpet_i2c_unlock();
    return e;
}

esp_err_t tca9534_get_pin(uint8_t pin, bool* level) {
    if (pin > 7 || !level) return ESP_ERR_INVALID_ARG;
    uint8_t port = 0;
    esp_err_t e = tca9534_read_port(&port);
    if (e == ESP_OK) *level = (port >> pin) & 1u;
    return e;
}

esp_err_t tca9534_init_default(void) {
    esp_err_t e = tca9534_init(CPET_ADDR_TCA9534);
    if (e != ESP_OK) return e;

    /* rev A3：输入 = P0~P3 按键 + **P4 触屏中断(TP_INT)** + P7 PMIC IRQ
     * 输出 = P5(PICO 使能) / P6(USB 路由)
     * 🔴 P4 绝不能再配成输出：会把 TP_INT 拉死 ⇒ TCA INT# 永久断言 ⇒ 唤醒风暴。 */
    const uint8_t in_mask = (uint8_t)((1u << CPET_TCA_P_KEY1) | (1u << CPET_TCA_P_KEY2) |
                                      (1u << CPET_TCA_P_KEY3) | (1u << CPET_TCA_P_KEY4) |
                                      (1u << CPET_TCA_P_TP_INT) |
                                      (1u << CPET_TCA_P_TG_INT));
    e = tca9534_config(in_mask);
    if (e != ESP_OK) return e;

    /* 输出默认：P5=1（PICO 断电，低有效）· P6=1（USB 默认接 S3 原生口）
     *
     * 🔴 P6 原来默认 0（接 CH340X），空板插 Type-C 电脑只看得到 CH340X，而 PICO 又没电，
     *    两颗芯片都烧不进去。改为 1 之后空板的 USB 直接是 S3 的 USB-Serial-JTAG；
     *    要烧 PICO 时由固件把 P5、P6 拉低（见 hal 的 PICO 烧录模式）。
     *    板上 R34 已改为上上拉（10k 到 3V3），P6 悬空时同样接 S3，这里再显式写一遍。
     *
     * 🔴 P5：S3 单独复位（看门狗、掉电检测）时 TCA 并不复位，输出寄存器还是上次的值。
     *    如果 PICO 已经有电（P5=0），这里不能再把它写回 1 —— 那会给 PICO 断电
     *    再上电，重连一次 Wi-Fi，还会在 3V3 上造成一次跌落。所以先读回再决定。 */
    if (!cpet_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    uint8_t def = (uint8_t)((1u << CPET_TCA_P_PICO_PWR_EN) | (1u << CPET_TCA_P_PICO_PROG));
    uint8_t cur = 0xFF;
    if (cpet_i2c_read8(s_addr, REG_OUT, &cur) == ESP_OK &&
        (cur & (1u << CPET_TCA_P_PICO_PWR_EN)) == 0) {
        def = (uint8_t)(def & ~(1u << CPET_TCA_P_PICO_PWR_EN));
        ESP_LOGI(TAG, "PICO 已经有电（P5=0），保持不动");
    }
    e = tca9534_write_port(def);
    cpet_i2c_unlock();
    if (e == ESP_OK) ESP_LOGI(TAG, "默认配置完成（in_mask=0x%02X out=0x%02X）", in_mask, def);
    return e;
}

