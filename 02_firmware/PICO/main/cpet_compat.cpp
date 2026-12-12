/**
 * @file cpet_compat.cpp
 * @brief Arduino → ESP-IDF 兼容垫层的实体定义
 */
#include "cpet_compat.h"
#include <stdarg.h>

extern "C" {
#include "driver/uart.h"
}

/* 全局 Serial 实例（业务代码里的 Serial.printf 都落到这里）*/
CpetSerial Serial;

/* ══════════════════════════════════════════════════════════════════════════
 * 串口读（REPL 用，非阻塞）
 *
 * ⚠️ v29 硬件注意：**U0RXD(GPIO44) 已复用为屏触摸中断 TP_INT**，
 *    所以 UART0 只剩 TX。REPL 的"输入"需要：
 *      · 调试期：外接 USB-UART 的 TX 接到本板某个空闲 RX 焊盘（若已留），或
 *      · 直接走 **S3 原生 USB**（GPIO19/20，见 CPET_USB_*）——推荐
 *    当前实现按 UART0 RX 读取，接上调试焊盘即可用；
 *    若未接，`available()` 恒返回 0，REPL 静默不响应（不影响其他功能）。
 * ══════════════════════════════════════════════════════════════════════════ */
int CpetSerial::available() {
    size_t n = 0;
    if (uart_get_buffered_data_len(UART_NUM_0, &n) != ESP_OK) return 0;
    return (int)n;
}

int CpetSerial::read() {
    uint8_t c = 0;
    if (uart_read_bytes(UART_NUM_0, &c, 1, 0) != 1) return -1;
    return (int)c;
}
