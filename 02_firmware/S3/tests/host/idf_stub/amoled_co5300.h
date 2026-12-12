#pragma once
/* Host shim for the CO5300 panel (main/amoled_co5300.h).
 *
 * WHY. hal_ui_flush() pushes the UI's dirty rectangles through
 * amoled_draw_bitmap_strided(). The panel is QSPI hardware.
 *
 * ⚠️ RECORDING STUB: remembers the total pixels pushed and the window/stride of the
 *    last call, so a test can assert THAT the bridge flushed and HOW MUCH. It
 *    cannot tell you the pixels reached the glass. */
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t amoled_init(void);
bool      amoled_ready(void);
esp_err_t amoled_power(bool on);
esp_err_t amoled_reset(void);
esp_err_t amoled_init_sequence(void);
esp_err_t amoled_sleep(bool sleep);
esp_err_t amoled_set_brightness(uint8_t level);
esp_err_t amoled_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);
esp_err_t amoled_fill(uint16_t rgb565, size_t pixels);
esp_err_t amoled_draw_bitmap(const uint16_t* px, size_t n);
esp_err_t amoled_draw_bitmap_strided(const uint16_t* px, size_t stride,
                                  uint16_t x0, uint16_t y0, uint16_t w, uint16_t h);

/* ---- recorded by the stub, read by tests ---- */
extern size_t g_stub_lcd_pixels;
extern int    g_stub_lcd_flush_calls;
extern bool   g_stub_lcd_is_ready;

#ifdef __cplusplus
}
#endif
