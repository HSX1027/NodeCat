#pragma once
/* Host shim for the S3 board-support layer (main/hal_s3.h).
 *
 * WHY. hal_bridge.cpp CALLS into this layer; it does not implement it. To compile
 * and test the bridge on the host we need the called symbols to exist, but their
 * real bodies (TCA9534 key polling, the panel backlight PWM, hibernation) are
 * hardware and cannot run here.
 *
 * ⚠️ THE HONEST LIMIT, and it is the important part. These are RECORDING stubs:
 *    they return success and remember what they were asked to do, so a test can
 *    assert THAT the bridge called them, with WHAT arguments. They do NOT
 *    implement any hardware behaviour, so no assertion here can tell you the
 *    backlight actually lit up. The point is to test the BRIDGE's decisions
 *    (dispatch tables, argument mapping, limits), not the driver.
 *
 * See 00_charter/真机首次上电runbook.md for what only hardware can answer. */
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Key-edge hook: hal_poll_keys() reports edges through this. */
typedef void (*hal_key_event_fn)(uint8_t key_index, uint8_t pressed);
void hal_set_key_event_hook(hal_key_event_fn fn);

void hal_poll_keys(void);
void hal_poll(uint32_t now_ms);
esp_err_t hal_backlight(uint8_t level);
esp_err_t hal_vibrate(uint32_t ms);
esp_err_t hal_vibrate_set_level(uint8_t level);
esp_err_t hal_vibrate_pattern(uint8_t pattern, uint8_t level);
esp_err_t hal_system_action_deep_sleep(void);
esp_err_t hal_flashlight(bool on);
bool hal_panel_sleep(bool on);
bool hal_sensors_standby(void);
bool hal_sensors_active(void);
bool hal_audio_standby(bool on);
void hal_before_poweroff(void);
void hal_touch_resume(void);
esp_err_t hal_init(void);
int32_t   hal_input_read(uint8_t key_idx);
uint8_t   hal_charging_status(void);

/* ---- recorded by the stub, read by tests ---- */
extern int      g_stub_backlight_level;
extern int      g_stub_vibrate_ms;
extern int      g_stub_vibrate_pattern;
extern int      g_stub_vibrate_level;
extern int      g_stub_deep_sleep_calls;
extern hal_key_event_fn g_stub_key_hook;
extern int32_t  g_stub_key_values[4];
extern uint8_t  g_stub_charging;

#ifdef __cplusplus
}
#endif
