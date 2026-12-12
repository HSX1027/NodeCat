#pragma once
/**
 * @file cpet_compat.h
 * @brief Arduino → ESP-IDF 兼容垫层
 *
 * 目的：让上层业务（io_engine / sandbox_vm / emotion_engine / life_system …）
 * **以最小改动**跑在纯 ESP-IDF 上，从而为 ESP32-P4 迁移铺路。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 映射表
 * ══════════════════════════════════════════════════════════════════════════
 *   Arduino              →  ESP-IDF
 *   ─────────────────────────────────────────────────────────────────────
 *   Serial.begin(baud)   →  空操作（IDF 控制台由 sdkconfig 配置）
 *   Serial.print/println →  ESP_LOGI（带行号友好格式）
 *   Serial.printf        →  ESP_LOGI
 *   millis()             →  cpet_millis()   = esp_timer_get_time()/1000
 *   micros()             →  cpet_micros()
 *   delay(ms)            →  vTaskDelay(pdMS_TO_TICKS(ms))
 *   delayMicroseconds()  →  esp_rom_delay_us()
 *   String               →  std::string（`using String = std::string;`）
 *   HIGH / LOW / INPUT / OUTPUT → GPIO 常量
 *   pinMode/digitalWrite/digitalRead → IDF gpio API 包装
 *
 * ⚠️ **不是完整 Arduino 仿真** —— 只覆盖本项目实际用到的子集。
 *    若将来发现缺口，在此补充即可，不要在业务文件里直接写 Arduino API。
 *
 * 🔴 注意：本层是**迁移过渡用**。P4 阶段建议逐步去掉，直接调 IDF。
 */

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string>
#include <algorithm>

#include "esp_log.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* ══════════════ 类型 ══════════════
 * `String` 用**独立子类**而非 `using std::string` —— 否则 ArduinoJson 的
 * ARDUINO_STRING / STD_STRING 两条探测路径会冲突（见 cpet_string.h 说明）。*/
#include "cpet_string.h"

/* ══════════════ 时间 ══════════════ */
static inline uint32_t cpet_millis(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}
static inline uint32_t cpet_micros(void) {
    return (uint32_t)esp_timer_get_time();
}
static inline void cpet_delay(uint32_t ms) {
    vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1));
}
static inline void cpet_delay_us(uint32_t us) {
    esp_rom_delay_us(us);
}

#ifndef millis
#define millis()  cpet_millis()
#endif
#ifndef micros
#define micros()  cpet_micros()
#endif
#ifndef delay
#define delay(ms) cpet_delay(ms)
#endif
#ifndef delayMicroseconds
#define delayMicroseconds(us) cpet_delay_us(us)
#endif

/* ══════════════ GPIO ══════════════ */
#define HIGH 1
#define LOW  0
#define INPUT        GPIO_MODE_INPUT
#define OUTPUT       GPIO_MODE_OUTPUT
#define INPUT_PULLUP GPIO_MODE_INPUT

static inline void pinMode(int pin, gpio_mode_t mode) {
    gpio_config_t c = {};
    c.pin_bit_mask = 1ULL << pin;
    c.mode         = mode;
    if (mode == GPIO_MODE_INPUT) c.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&c);
}
static inline void digitalWrite(int pin, int level) {
    gpio_set_level((gpio_num_t)pin, level ? 1 : 0);
}
static inline int digitalRead(int pin) {
    return gpio_get_level((gpio_num_t)pin);
}

/* ══════════════ Serial ══════════════
 * 业务代码里大量 `Serial.printf(...)`。这里提供一个极薄的包装，
 * 打印到 IDF 日志（默认 UART0；v29 中 U0RXD 已复用为 TP_INT，只剩 TX）。
 * 用 `CPET_LOG_TAG` 便于按模块过滤。 */
#ifndef CPET_LOG_TAG
#define CPET_LOG_TAG "APP"
#endif

class CpetSerial {
public:
    void begin(unsigned long = 115200) {}
    void end(void) {}

    void print(const char* s)          { if (s) fputs(s, stdout); }
    void print(const String& s)        { fputs(s.c_str(), stdout); }
    void print(char c)                 { fputc(c, stdout); }
    void print(int v)                  { printf("%d", v); }
    void print(unsigned v)             { printf("%u", v); }
    void print(long v)                 { printf("%ld", v); }
    void print(unsigned long v)        { printf("%lu", v); }
    void print(double v)               { printf("%f", v); }

    void println(void)                 { fputc('\n', stdout); }
    void println(const char* s)        { printf("%s\n", s ? s : ""); }
    void println(const String& s)      { printf("%s\n", s.c_str()); }
    void println(int v)                { printf("%d\n", v); }
    void println(unsigned v)           { printf("%u\n", v); }
    void println(long v)               { printf("%ld\n", v); }
    void println(unsigned long v)      { printf("%lu\n", v); }
    void println(double v)             { printf("%f\n", v); }

    int printf(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        va_list ap; va_start(ap, fmt);
        int n = vprintf(fmt, ap);
        va_end(ap);
        return n;
    }
    int printlnf(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        va_list ap; va_start(ap, fmt);
        int n = vprintf(fmt, ap);
        va_end(ap);
        fputc('\n', stdout);
        return n;
    }

    /* ── 串口读（REPL 用）──────────────────────────────────────────────
     * v29 上 U0RXD(GPIO44) 已复用为触摸中断 ⇒ 只剩 TX。
     * 但 REPL 仍要走「调试焊盘 U0TXD + 外接 USB-UART 的 TX→本板 RX」，
     * 故这里用 IDF UART 驱动读 UART0（非阻塞）。*/
    int available();
    int read();

    /* ── ArduinoJson 的 Writer<TDestination> 需要这两个重载 ──
     * 见 cpet_string.h 对同一问题的说明。*/
    size_t write(uint8_t c) { fputc(c, stdout); return 1; }
    size_t write(const uint8_t* buf, size_t n) {
        return fwrite(buf, 1, n, stdout);
    }
};

extern CpetSerial Serial;

typedef bool (*cpet_serial_msc_active_fn)(void);
extern "C" void cpet_serial_set_msc_hook(cpet_serial_msc_active_fn fn);
