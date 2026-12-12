/* stub esp_err.h —— 只为宿主机渲染 harness，不是产品代码 */
#pragma once
typedef int esp_err_t;
#define ESP_OK   0
#define ESP_FAIL (-1)
static inline const char *esp_err_to_name(int e) {
    return (e == 0) ? "ESP_OK" : "ESP_FAIL";
}
