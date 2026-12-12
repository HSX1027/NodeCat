/**
 * @file ui_lvgl_port.c
 * @brief LVGL 8.4 显示/触摸移植层（CO5300 偶数对齐 + 整帧双缓冲 2 × 411,640 B PSRAM）
 */
#include "ui_lvgl_port.h"

#include "amoled_co5300.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "lvgl.h"

static const char *TAG = "LVGL_PORT";

#define LVGL_PORT_BUF_LINES AMOLED_H
#define LVGL_PORT_BUF_PX    ((size_t)AMOLED_W * LVGL_PORT_BUF_LINES)
#define LVGL_PORT_BUF_BYTES (LVGL_PORT_BUF_PX * sizeof(lv_color_t)) /* 410 * 502 * 2 = 411,640 B */

static bool               s_inited        = false;
static lv_color_t        *s_draw_buf1_mem = NULL;
static lv_color_t        *s_draw_buf2_mem = NULL;
static lv_disp_draw_buf_t s_draw_buf;
static lv_disp_drv_t      s_disp_drv;
static lv_indev_drv_t     s_indev_drv;

static portMUX_TYPE s_tp_mux            = portMUX_INITIALIZER_UNLOCKED;
static bool         s_tp_pressed        = false;
static bool         s_tp_pending_press  = false;
static int16_t      s_tp_x              = 0;
static int16_t      s_tp_y              = 0;
static int16_t      s_tp_press_x        = 0;
static int16_t      s_tp_press_y        = 0;
static uint32_t     s_tp_last_active_ms = 0;
static bool         s_frame_flush_started = false;

static int16_t clamp_i16(int16_t v, int16_t lo, int16_t hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void port_rounder_cb(lv_disp_drv_t *disp_drv, lv_area_t *area)
{
    (void)disp_drv;
    area->x1 &= ~1;
    area->y1 &= ~1;
    area->x2 |= 1;
    area->y2 |= 1;

    if (area->x1 < 0) area->x1 = 0;
    if (area->y1 < 0) area->y1 = 0;
    if (area->x2 >= AMOLED_W) area->x2 = AMOLED_W - 1;
    if (area->y2 >= AMOLED_H) area->y2 = AMOLED_H - 1;
}

static void port_flush_cb(lv_disp_drv_t *disp_drv, const lv_area_t *area, lv_color_t *color_p)
{
    if (amoled_ready() && area && color_p) {
        const int32_t w_i = (int32_t)area->x2 - (int32_t)area->x1 + 1;
        const int32_t h_i = (int32_t)area->y2 - (int32_t)area->y1 + 1;
        if (w_i > 0 && h_i > 0) {
            if (!s_frame_flush_started) {
                s_frame_flush_started = true;
                /* 等上一帧尾段 DMA 彻底落盘后，再在首块等待 TE 上升沿，避免跨帧重叠撕裂 */
                amoled_flush_wait();
                (void)amoled_wait_te(25u);
            }
            /* 已拷贝入内部 DMA 乒乓缓冲即返回，LVGL 可立即切到第二块整帧缓冲渲染下一帧 */
            (void)amoled_draw_bitmap_strided_async((const uint16_t *)color_p, (size_t)w_i,
                                                    (uint16_t)area->x1, (uint16_t)area->y1,
                                                    (uint16_t)w_i, (uint16_t)h_i);
        }
    }
    if (disp_drv && lv_disp_flush_is_last(disp_drv)) {
        s_frame_flush_started = false;
    }
    lv_disp_flush_ready(disp_drv);
}

static void port_indev_read_cb(lv_indev_drv_t *indev_drv, lv_indev_data_t *data)
{
    (void)indev_drv;
    bool pressed = false;
    int16_t x = 0;
    int16_t y = 0;

    portENTER_CRITICAL(&s_tp_mux);
    if (s_tp_pressed) {
        pressed = true;
        x = s_tp_x;
        y = s_tp_y;
        s_tp_pending_press = false;
    } else if (s_tp_pending_press) {
        /* 极短点按若在两次 read_cb 之间已完成抬起，先上报本次 PRESSED，下轮上报 RELEASED */
        pressed = true;
        x = s_tp_press_x;
        y = s_tp_press_y;
        s_tp_pending_press = false;
    } else {
        pressed = false;
        x = s_tp_x;
        y = s_tp_y;
    }
    portEXIT_CRITICAL(&s_tp_mux);

    data->point.x = (lv_coord_t)clamp_i16(x, 0, AMOLED_W - 1);
    data->point.y = (lv_coord_t)clamp_i16(y, 0, AMOLED_H - 1);
    data->state   = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

bool ui_lvgl_port_init(void)
{
    if (s_inited) {
        return true;
    }

    s_draw_buf1_mem = (lv_color_t *)heap_caps_malloc(LVGL_PORT_BUF_BYTES,
                                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_draw_buf1_mem) {
        ESP_LOGE(TAG, "PSRAM LVGL 绘制缓冲1分配失败 (%u B)", (unsigned)LVGL_PORT_BUF_BYTES);
        return false;
    }
    s_draw_buf2_mem = (lv_color_t *)heap_caps_malloc(LVGL_PORT_BUF_BYTES,
                                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_draw_buf2_mem) {
        ESP_LOGW(TAG, "PSRAM LVGL 绘制缓冲2分配失败，降级单缓冲 (%u B)", (unsigned)LVGL_PORT_BUF_BYTES);
    }

    lv_init();
    lv_disp_draw_buf_init(&s_draw_buf, s_draw_buf1_mem, s_draw_buf2_mem, LVGL_PORT_BUF_PX);

    lv_disp_drv_init(&s_disp_drv);
    s_disp_drv.hor_res    = AMOLED_W;
    s_disp_drv.ver_res    = AMOLED_H;
    s_disp_drv.draw_buf   = &s_draw_buf;
    s_disp_drv.rounder_cb = port_rounder_cb;
    s_disp_drv.flush_cb   = port_flush_cb;
    (void)lv_disp_drv_register(&s_disp_drv);

    lv_indev_drv_init(&s_indev_drv);
    s_indev_drv.type    = LV_INDEV_TYPE_POINTER;
    s_indev_drv.read_cb = port_indev_read_cb;
    (void)lv_indev_drv_register(&s_indev_drv);

    s_inited = true;
    ESP_LOGI(TAG, "LVGL 8.4 就绪 (%ux%u, PSRAM %s缓冲 %ux%u B)",
             (unsigned)AMOLED_W, (unsigned)AMOLED_H,
             s_draw_buf2_mem ? "双" : "单",
             s_draw_buf2_mem ? 2u : 1u,
             (unsigned)LVGL_PORT_BUF_BYTES);
    return true;
}

void ui_lvgl_port_feed_touch(bool pressed, int16_t x, int16_t y)
{
    const int16_t cx = clamp_i16(x, 0, AMOLED_W - 1);
    const int16_t cy = clamp_i16(y, 0, AMOLED_H - 1);
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);

    portENTER_CRITICAL(&s_tp_mux);
    if (pressed && !s_tp_pressed) {
        s_tp_pending_press = true;
        s_tp_press_x       = cx;
        s_tp_press_y       = cy;
    }
    if (pressed || s_tp_pressed) {
        s_tp_last_active_ms = now_ms ? now_ms : 1u;
    }
    s_tp_pressed = pressed;
    s_tp_x       = cx;
    s_tp_y       = cy;
    portEXIT_CRITICAL(&s_tp_mux);
}

bool ui_lvgl_port_is_touch_pressed(void)
{
    bool pressed = false;
    portENTER_CRITICAL(&s_tp_mux);
    pressed = s_tp_pressed;
    portEXIT_CRITICAL(&s_tp_mux);
    return pressed;
}

bool ui_lvgl_port_is_touch_active(uint32_t window_ms)
{
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    bool active = false;
    portENTER_CRITICAL(&s_tp_mux);
    if (s_tp_pressed) {
        active = true;
    } else if (s_tp_last_active_ms != 0u && (now_ms - s_tp_last_active_ms) <= window_ms) {
        active = true;
    }
    portEXIT_CRITICAL(&s_tp_mux);
    return active;
}

void ui_lvgl_port_tick(uint32_t dt_ms)
{
    if (!s_inited) {
        return;
    }
    if (dt_ms > 0) {
        lv_tick_inc(dt_ms);
    }
    (void)lv_timer_handler();
}
