/**
 * @file factory_menu.cpp
 * @brief 实机固件内建「到货自检菜单」纯逻辑与渲染实现。
 */
#include "factory_menu.h"
#include <stdio.h>
#include <string.h>

bool factory_should_enter_on_boot(bool key4_pressed, uint32_t held_ms) {
  return key4_pressed && (held_ms >= FACTORY_BOOT_HOLD_MS);
}

void factory_menu_format(const factory_status_t* st, factory_menu_view_t* out) {
  if (!out) return;
  memset(out, 0, sizeof(*out));
  if (!st) return;

  const uint16_t COL_TITLE = UI_RGB565(0x00, 0xE5, 0xFF);
  const uint16_t COL_OK    = UI_RGB565(0x00, 0xE6, 0x76);
  const uint16_t COL_WARN  = UI_RGB565(0xFF, 0xD7, 0x40);
  const uint16_t COL_FAIL  = UI_RGB565(0xFF, 0x52, 0x52);
  const uint16_t COL_INFO  = UI_RGB565(0xE0, 0xE0, 0xE0);

  int r = 0;
  /* Row 0: Title */
  snprintf(out->line[r], sizeof(out->line[r]), "CYBERPET REV-A3 FACTORY TEST");
  out->color[r] = COL_TITLE;
  out->row_y[r] = 36;
  r++;

  /* Row 1: S3 I2C0 4 chips */
  int s3_i2c_cnt = (st->i2c_cst820 ? 1 : 0) + (st->i2c_tca9534 ? 1 : 0) +
                   (st->i2c_tg28 ? 1 : 0) + (st->i2c_es7210 ? 1 : 0);
  snprintf(out->line[r], sizeof(out->line[r]),
           "S3 I2C: %d/4 TP:%d IO:%d PMU:%d MIC:%d",
           s3_i2c_cnt, st->i2c_cst820 ? 1 : 0, st->i2c_tca9534 ? 1 : 0,
           st->i2c_tg28 ? 1 : 0, st->i2c_es7210 ? 1 : 0);
  out->color[r] = (s3_i2c_cnt == 4) ? COL_OK : COL_FAIL;
  out->row_y[r] = 90;
  r++;

  /* Row 2: PICO HSPI & Sensors */
  snprintf(out->line[r], sizeof(out->line[r]),
           "PICO: HSPI=%s SENS=%s",
           st->pico_hspi_ok ? "OK" : "FAIL",
           st->pico_sensors_ok ? "OK" : "WAIT");
  out->color[r] = (st->pico_hspi_ok && st->pico_sensors_ok) ? COL_OK :
                  (st->pico_hspi_ok ? COL_WARN : COL_FAIL);
  out->row_y[r] = 140;
  r++;

  /* Row 3: Storage */
  snprintf(out->line[r], sizeof(out->line[r]),
           "MEM: FL=%uM PS=%uK SD=%uM",
           (unsigned)st->flash_mb, (unsigned)st->psram_kb, (unsigned)st->sdcard_mb);
  out->color[r] = (st->flash_mb >= 32 && st->psram_kb >= 4096) ? COL_OK : COL_FAIL;
  out->row_y[r] = 190;
  r++;

  /* Row 4: PMIC & Power Guard */
  snprintf(out->line[r], sizeof(out->line[r]),
           "PMU: CHG=%u GUARD=%s",
           (unsigned)st->charging_status,
           st->pwroff_disabled ? "SAFE" : "UNSAFE");
  out->color[r] = st->pwroff_disabled ? COL_OK : COL_FAIL;
  out->row_y[r] = 240;
  r++;

  /* Row 5: Touch, Keys & Mic */
  snprintf(out->line[r], sizeof(out->line[r]),
           "HMI: (%3u,%3u) K=0x%X MIC=%u",
           (unsigned)st->touch_x, (unsigned)st->touch_y,
           (unsigned)(st->key_mask & 0x0F), (unsigned)st->mic_peak);
  out->color[r] = COL_INFO;
  out->row_y[r] = 290;
  r++;

  /* Row 6: RF & USB Mux */
  snprintf(out->line[r], sizeof(out->line[r]),
           "RF: WIFI=%u BLE=%u USB=%s",
           (unsigned)st->wifi_state, (unsigned)st->ble_status,
           st->usb_routed_to_pico ? "PICO_CH340" : "S3_NATIVE");
  out->color[r] = st->usb_routed_to_pico ? COL_WARN : COL_INFO;
  out->row_y[r] = 340;
  r++;

  /* Row 7: Action Hints */
  snprintf(out->line[r], sizeof(out->line[r]),
           "K2:USB->PICO  K3:USB->S3  K4:EXIT");
  out->color[r] = COL_TITLE;
  out->row_y[r] = 420;
  r++;

  out->count = r;
}

void factory_menu_render(ui_render_t* r, const factory_menu_view_t* view) {
  if (!r || !view) return;
  ui_render_clear(r, UI_RGB565(0x08, 0x0C, 0x14));
  for (int i = 0; i < view->count && i < FACTORY_MENU_ROWS; ++i) {
    const uint8_t scale = 2;
    int w = ui_render_text_width_scaled(view->line[i], scale);
    int x = (UI_W - w) / 2;
    if (x < 8) x = 8;
    ui_render_text_scaled(r, x, view->row_y[i], view->line[i], view->color[i], scale);
  }
}
