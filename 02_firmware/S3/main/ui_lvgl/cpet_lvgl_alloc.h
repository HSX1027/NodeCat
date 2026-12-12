/**
 * @file cpet_lvgl_alloc.h
 * @brief LVGL 自定义内存分配器（ESP32-S3 优先走 8MB PSRAM，宿主机单测回退标准库）
 */
#pragma once

#include <stddef.h>
#include <stdlib.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"

static inline void *cpet_lv_malloc(size_t sz)
{
    if (sz == 0u) sz = 1u;
    void *p = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(sz);
}

static inline void *cpet_lv_realloc(void *ptr, size_t sz)
{
    if (sz == 0u) sz = 1u;
    void *p = heap_caps_realloc(ptr, sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : realloc(ptr, sz);
}

static inline void cpet_lv_free(void *ptr)
{
    heap_caps_free(ptr);
}
#else
static inline void *cpet_lv_malloc(size_t sz)
{
    return malloc(sz ? sz : 1u);
}

static inline void *cpet_lv_realloc(void *ptr, size_t sz)
{
    return realloc(ptr, sz ? sz : 1u);
}

static inline void cpet_lv_free(void *ptr)
{
    free(ptr);
}
#endif
