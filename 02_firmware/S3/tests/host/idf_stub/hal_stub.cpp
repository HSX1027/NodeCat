/*
 * Host implementations for the hal_bridge shims (hal_s3 / cst820 / sd_card / amoled_co5300).
 *
 * WHY THESE ARE RECORDING STUBS. hal_bridge.cpp is 1003 lines of which, measured,
 * 230 are comments and most of the rest is "format a small JSON string and push it
 * over HSPI". What is genuinely worth testing there is the BRIDGE's decisions: the
 * sensor and input dispatch tables, the action limits, the media-fetch security
 * checks, and the HID verbs. Those decisions are observable without hardware, but
 * the bridge calls into the board-support layer while making them, so that layer has
 * to exist.
 *
 * These stubs therefore RECORD rather than ACT. A test can assert that the bridge
 * asked for backlight level 40, and cannot assert that any light came on. That
 * boundary is stated in each header and in the runbook; it is not a gap that more
 * stubbing could close, because the answer lives in the panel.
 */
#include "hal_s3.h"
#include "cst820.h"
#include "sd_card.h"
#include "amoled_co5300.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" {

/* ---- hal_s3 ---- */
int             g_stub_backlight_level = -1;
int             g_stub_vibrate_ms = -1;
int             g_stub_vibrate_pattern = -1;
int             g_stub_vibrate_level = -1;
int             g_stub_deep_sleep_calls = 0;
hal_key_event_fn g_stub_key_hook = nullptr;

void hal_set_key_event_hook(hal_key_event_fn fn) { g_stub_key_hook = fn; }
void hal_poll_keys(void) { /* no edges injected => nothing happens */ }
void hal_poll(uint32_t now_ms) { (void)now_ms; }
esp_err_t hal_backlight(uint8_t level) { g_stub_backlight_level = (int)level; return ESP_OK; }
esp_err_t hal_vibrate(uint32_t ms) { g_stub_vibrate_ms = (int)ms; return ESP_OK; }
esp_err_t hal_vibrate_set_level(uint8_t level) {
  g_stub_vibrate_level = (int)level;
  return ESP_OK;
}
esp_err_t hal_vibrate_pattern(uint8_t pattern, uint8_t level) {
  g_stub_vibrate_pattern = (int)pattern;
  g_stub_vibrate_level = (int)level;
  return ESP_OK;
}
esp_err_t hal_system_action_deep_sleep(void) { ++g_stub_deep_sleep_calls; return ESP_OK; }
esp_err_t hal_flashlight(bool on) { (void)on; return ESP_OK; }
bool hal_panel_sleep(bool on) { (void)on; return true; }
bool hal_sensors_standby(void) { return true; }
bool hal_sensors_active(void) { return true; }
bool hal_audio_standby(bool on) { (void)on; return true; }
void hal_before_poweroff(void) {}
void hal_touch_resume(void) {}
esp_err_t hal_init(void) { return ESP_OK; }

/* Key/power inputs the bridge reads. Recorded so a test can inject them. */
int32_t g_stub_key_values[4] = {0, 0, 0, 0};
uint8_t g_stub_charging = 0;
int32_t hal_input_read(uint8_t key_idx) {
  return (key_idx < 4) ? g_stub_key_values[key_idx] : 0;
}
uint8_t hal_charging_status(void) { return g_stub_charging; }

/* ---- cst820 ---- */
int             g_stub_touch_ev = 0;          /* CST820_EV_NONE */
cst820_point_t  g_stub_touch_point = {0, 0, 0};
bool            g_stub_cst820_present = true;

esp_err_t cst820_init(void) { return ESP_OK; }
bool      cst820_present(void) { return g_stub_cst820_present; }
esp_err_t cst820_sleep(void) { return ESP_OK; }
esp_err_t cst820_wake(void) { return ESP_OK; }
cst820_event_t cst820_read(cst820_point_t* out, uint8_t cap, uint8_t* n_out) {
  if (n_out) *n_out = 0;
  if (g_stub_touch_ev == 0) return CST820_EV_NONE;
  /* One-shot: consume the injected event, so a poll loop does not see it forever.
   * A sticky event would make "touch fed twice" untestable. */
  const cst820_event_t ev = (cst820_event_t)g_stub_touch_ev;
  g_stub_touch_ev = 0;
  if (out && cap > 0) { out[0] = g_stub_touch_point; if (n_out) *n_out = 1; }
  return ev;
}

/* ---- sd_card ---- */
static bool g_stub_sd_via_msc = false;
void      sd_card_set_via_msc(bool on) { g_stub_sd_via_msc = on; }
bool      sd_card_is_via_msc(void) { return g_stub_sd_via_msc; }
esp_err_t sd_card_mount(void) { return ESP_OK; }
esp_err_t sd_card_unmount(void) { return ESP_OK; }
bool      sd_card_mounted(void) { return true; }
bool      sd_card_info(uint64_t* total_kb, uint64_t* free_kb) {
  if (total_kb) *total_kb = 32u * 1024u * 1024u;
  if (free_kb) *free_kb = 16u * 1024u * 1024u;
  return true;
}
esp_err_t sd_card_write_atomic(const char* path, const void* data, size_t len) {
  (void)path; (void)data; (void)len;
  return ESP_OK;
}

/* ---- amoled_co5300 ---- */
size_t g_stub_lcd_pixels = 0;
int    g_stub_lcd_flush_calls = 0;
bool   g_stub_lcd_is_ready = true;

esp_err_t amoled_init(void) { return ESP_OK; }
bool      amoled_ready(void) { return g_stub_lcd_is_ready; }
esp_err_t amoled_power(bool on) { (void)on; return ESP_OK; }
esp_err_t amoled_reset(void) { return ESP_OK; }
esp_err_t amoled_init_sequence(void) { return ESP_OK; }
esp_err_t amoled_sleep(bool sleep) { (void)sleep; return ESP_OK; }
esp_err_t amoled_set_brightness(uint8_t level) { (void)level; return ESP_OK; }
esp_err_t amoled_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
  (void)x0; (void)y0; (void)x1; (void)y1;
  return ESP_OK;
}
esp_err_t amoled_fill(uint16_t rgb565, size_t pixels) {
  (void)rgb565; g_stub_lcd_pixels += pixels; return ESP_OK;
}
esp_err_t amoled_draw_bitmap(const uint16_t* px, size_t n) {
  (void)px; g_stub_lcd_pixels += n; return ESP_OK;
}
esp_err_t amoled_draw_bitmap_strided(const uint16_t* px, size_t stride,
                                  uint16_t x0, uint16_t y0, uint16_t w, uint16_t h) {
  (void)px; (void)stride; (void)x0; (void)y0;
  ++g_stub_lcd_flush_calls;
  g_stub_lcd_pixels += (size_t)w * (size_t)h;
  return ESP_OK;
}

/* ---- FreeRTOS task creation: recorded, never started ---- */
int g_stub_xTaskCreate_calls = 0;
int g_stub_last_task_priority = 0;

int xTaskCreate(TaskFunction_t fn, const char* name, uint32_t stack_depth,
                void* param, uint32_t priority, void* handle) {
  (void)fn; (void)name; (void)stack_depth; (void)param; (void)handle;
  ++g_stub_xTaskCreate_calls;
  g_stub_last_task_priority = (int)priority;
  return pdPASS;
}

int xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, uint32_t stack_depth,
                            void* param, uint32_t priority, void* handle, int core) {
  (void)core;
  return xTaskCreate(fn, name, stack_depth, param, priority, handle);
}

}  /* extern "C" */
