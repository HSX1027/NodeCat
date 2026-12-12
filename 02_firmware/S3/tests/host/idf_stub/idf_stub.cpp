/* T62-only shim implementations. See idf_stub/README.md. */
#include <stdint.h>
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_err.h"
#include "esp_vfs_fat.h"
/* For GetDiskFreeSpaceExA / ULARGE_INTEGER in the capacity query below. Kept
 * because `esp_vfs_fat_info` is implemented for real rather than stubbed to
 * always succeed -- see esp_vfs_fat.h. */
#include <windows.h>
#include "cpet_host_platform.h"

/* The single source of time is the TEST's host_get_millis(). Deliberately not a
 * per-call increment: that would make elapsed time depend on how many times it
 * was called rather than on how far the test advanced it, so "decays every 10
 * seconds" would really be counting calls. */
/* The clock lives HERE, in the shared stub, so that every suite using this
 * stub links -- and so that a suite which does not care about time still gets a
 * working one. Stub-owned rather than test-owned because `life_system.cpp`
 * calls `millis()`, which the product compat header rewrites to `cpet_millis()`,
 * so a test-side definition is unreachable (see idf_stub/README.md).
 *
 * A suite that needs precise time sets `cpet_host_now_ms`. */
uint32_t cpet_host_now_ms = 1000;
extern "C" uint32_t millis(void) { return cpet_host_now_ms; }

extern "C" int64_t esp_timer_get_time(void) {
  return (int64_t)millis() * 1000LL;
}
extern "C" void esp_rom_delay_us(uint32_t us) { (void)us; }
extern "C" {
void gpio_set_level(gpio_num_t pin, uint32_t level) { (void)pin; (void)level; }
int  gpio_get_level(gpio_num_t pin) { (void)pin; return 0; }
void gpio_set_direction(gpio_num_t pin, gpio_mode_t mode) { (void)pin; (void)mode; }
int  gpio_config(const gpio_config_t* cfg) { (void)cfg; return 0; }
void vTaskDelay(uint32_t ticks) { (void)ticks; }
}
/* Real capacity numbers from the volume holding base_path, rather than a stub
 * that always reports plenty. media_store_init uses this as its reachability
 * probe, so returning ESP_OK unconditionally would make that probe meaningless
 * in exactly the tests that exercise failure paths.
 *
 * ⚠️ Win32 rather than `statvfs`: MinGW here has no `sys/statvfs.h`
 * (measured: "No such file or directory"). */
extern "C" esp_err_t esp_vfs_fat_info(const char* base_path, uint64_t* out_total,
                                      uint64_t* out_free) {
  if (!base_path) return ESP_FAIL;
  ULARGE_INTEGER free_avail, total, total_free;
  if (!GetDiskFreeSpaceExA(base_path, &free_avail, &total, &total_free)) return ESP_FAIL;
  if (out_total) *out_total = (uint64_t)total.QuadPart;
  if (out_free)  *out_free  = (uint64_t)free_avail.QuadPart;
  return ESP_OK;
}
