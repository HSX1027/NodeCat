#pragma once
/* Host shim for the TF-card layer (main/sd_card.h).
 *
 * ⚠️ RECORDING STUB. Note that media_store.cpp does NOT use this layer -- it uses
 *    POSIX directly, which is why T63 can drive it against a real host directory.
 *    This shim exists only so hal_bridge.cpp links. */
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t sd_card_mount(void);
esp_err_t sd_card_unmount(void);
bool      sd_card_mounted(void);
bool      sd_card_info(uint64_t* total_kb, uint64_t* free_kb);
esp_err_t sd_card_write_atomic(const char* path, const void* data, size_t len);

#ifdef __cplusplus
}
#endif
