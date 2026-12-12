#pragma once
/* Host shim for the CST820 touch controller (main/cst820.h).
 *
 * WHY. hal_bridge.cpp polls it in hal_poll_touch() and feeds the gesture classifier.
 * The real controller is an I2C device.
 *
 * ⚠️ RECORDING STUB: returns "no event" by default. A test that needs a touch
 *    injects one through g_stub_touch_ev / g_stub_touch_point and then calls the
 *    bridge. It verifies how the BRIDGE classifies and routes a touch, never that
 *    the panel reports one. */
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  uint16_t x;
  uint16_t y;
  uint8_t  pressure;
} cst820_point_t;

typedef enum {
  CST820_EV_NONE = 0,
  CST820_EV_DOWN,
  CST820_EV_UP,
  CST820_EV_MOVE
} cst820_event_t;

esp_err_t cst820_init(void);
bool      cst820_present(void);
esp_err_t cst820_sleep(void);
esp_err_t cst820_wake(void);
cst820_event_t cst820_read(cst820_point_t* out, uint8_t cap, uint8_t* n_out);

/* ---- recorded by the stub, set by tests ---- */
extern int             g_stub_touch_ev;
extern cst820_point_t  g_stub_touch_point;
extern bool            g_stub_cst820_present;

#ifdef __cplusplus
}
#endif
