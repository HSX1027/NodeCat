/**
 * @file cpet_compat.cpp
 * @brief Arduino → ESP-IDF 兼容垫层的实体定义
 */
#include "cpet_compat.h"
#include "sdkconfig.h"
#include <stdarg.h>

extern "C" {
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag.h"
#else
#include "driver/uart.h"
#endif
}

/* 全局 Serial 实例（业务代码里的 Serial.printf 都落到这里）*/
CpetSerial Serial;

static cpet_serial_msc_active_fn s_msc_active_fn = nullptr;

extern "C" void cpet_serial_set_msc_hook(cpet_serial_msc_active_fn fn) {
    s_msc_active_fn = fn;
}

#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
static uint8_t s_usj_rx_buf[256];
static size_t  s_usj_rx_head = 0;
static size_t  s_usj_rx_tail = 0;
static bool    s_usj_init_tried = false;

static inline size_t usj_ring_count(void) {
    return (s_usj_rx_head >= s_usj_rx_tail)
        ? (s_usj_rx_head - s_usj_rx_tail)
        : (sizeof(s_usj_rx_buf) - s_usj_rx_tail + s_usj_rx_head);
}

static void usj_pump_rx(void) {
    /* U 盘激活期间 TinyUSB 独占 USB PHY（GPIO19/20），绝不读写 USB-Serial-JTAG */
    if (s_msc_active_fn && s_msc_active_fn()) return;

    if (!s_usj_init_tried) {
        s_usj_init_tried = true;
        if (!usb_serial_jtag_is_driver_installed()) {
            usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
            cfg.tx_buffer_size = 256;
            cfg.rx_buffer_size = 512;
            (void)usb_serial_jtag_driver_install(&cfg);
        }
    }
    if (!usb_serial_jtag_is_driver_installed()) return;

    while (usj_ring_count() + 1 < sizeof(s_usj_rx_buf)) {
        uint8_t tmp[64];
        const size_t free_sp = sizeof(s_usj_rx_buf) - 1 - usj_ring_count();
        const size_t want = free_sp < sizeof(tmp) ? free_sp : sizeof(tmp);
        const int n = usb_serial_jtag_read_bytes(tmp, (uint32_t)want, 0);
        if (n <= 0) break;
        for (int i = 0; i < n; ++i) {
            s_usj_rx_buf[s_usj_rx_head] = tmp[i];
            s_usj_rx_head = (s_usj_rx_head + 1) % sizeof(s_usj_rx_buf);
        }
    }
}

int CpetSerial::available() {
    if (s_msc_active_fn && s_msc_active_fn()) return 0;
    usj_pump_rx();
    return (int)usj_ring_count();
}

int CpetSerial::read() {
    if (s_msc_active_fn && s_msc_active_fn()) return -1;
    if (usj_ring_count() == 0) usj_pump_rx();
    if (usj_ring_count() == 0) return -1;
    const uint8_t c = s_usj_rx_buf[s_usj_rx_tail];
    s_usj_rx_tail = (s_usj_rx_tail + 1) % sizeof(s_usj_rx_buf);
    return (int)c;
}
#else
int CpetSerial::available() {
    if (s_msc_active_fn && s_msc_active_fn()) return 0;
    size_t n = 0;
    if (uart_get_buffered_data_len(UART_NUM_0, &n) != ESP_OK) return 0;
    return (int)n;
}

int CpetSerial::read() {
    if (s_msc_active_fn && s_msc_active_fn()) return -1;
    uint8_t c = 0;
    if (uart_read_bytes(UART_NUM_0, &c, 1, 0) != 1) return -1;
    return (int)c;
}
#endif
