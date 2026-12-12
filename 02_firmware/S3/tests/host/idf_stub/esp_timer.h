#pragma once
#include <stdint.h>
/* Time comes from the test: see test_life_system.cpp host_get_millis(). */
#ifdef __cplusplus
extern "C" {
#endif
uint32_t host_get_millis(void);
int64_t  esp_timer_get_time(void);
#ifdef __cplusplus
}
#endif