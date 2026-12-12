#pragma once
/* Host shim for the ESP-IDF error-code header.
 *
 * `esp_err_t` and the two codes used by the product are all most host suites need.
 * `esp_err_to_name` is added because hal_bridge.cpp logs it (v0.10.2): without it
 * the bridge cannot be compiled on the host at all, and the bridge is a 1003-line
 * product file whose dispatch tables are worth testing.
 *
 * ⚠️ The returned strings are the IDF spellings for the two codes the product
 *    actually uses; anything else returns "UNKNOWN". That is deliberate: a shim
 *    that invented plausible names for arbitrary codes would let a test assert a
 *    message that the device never prints. */
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1

#ifdef __cplusplus
extern "C" {
#endif

static inline const char* esp_err_to_name(esp_err_t code) {
  switch (code) {
    case ESP_OK:   return "ESP_OK";
    case ESP_FAIL: return "ESP_FAIL";
    default:       return "UNKNOWN";
  }
}

#ifdef __cplusplus
}
#endif
