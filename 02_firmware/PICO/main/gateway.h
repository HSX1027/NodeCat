#ifndef GATEWAY_H
#define GATEWAY_H

/**
 * @file gateway.h
 * @brief PICO 网关业务层：传感器 / WS2812 / 网络代理，实现 GatewayHooks。
 *
 * ⚠️ ESP-IDF 版注意：本头被 **C 文件（main.c）** 与 **C++ 文件（gateway.cpp）**
 *    同时包含 ⇒ 必须加 `extern "C"` 守卫，否则链接期符号名不匹配
 *    （C++ 会做 name mangling，报 undefined reference）。
 */

#include "hspi_slave.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

void     gateway_setup(void);
void     gateway_loop(void);
uint32_t gateway_loop_wait_ms(void);
void     gateway_set_loop_task(TaskHandle_t task);
void     gateway_wake_loop(void);
void     gateway_net_task(void* arg);
void     gateway_hooks(GatewayHooks* out);

#ifdef __cplusplus
}
#endif

#endif /* GATEWAY_H */
