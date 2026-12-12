#pragma once
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
/* T62-only shim. See idf_stub/README.md.
 *
 * `media_store.cpp` includes this for the FAT mount helpers. Nothing in the
 * currently-registered suites drives that module yet; the declarations exist so
 * that the stub translation unit, which includes this header, still compiles.
 *
 * The capacity query is implemented for real against the host filesystem rather
 * than stubbed to always succeed, because a stub returning ESP_OK
 * unconditionally would make any future reachability probe meaningless in
 * exactly the tests that need it to fail. */
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  const char* base_path;
  const char* partition_label;
  int max_files;
  int format_if_mount_failed;
} esp_vfs_fat_sdmmc_mount_config_t;

esp_err_t esp_vfs_fat_info(const char* base_path, uint64_t* out_total, uint64_t* out_free);

int esp_vfs_fat_sdspi_mount(const char* base,
                            void* host,
                            void* slot,
                            const esp_vfs_fat_sdmmc_mount_config_t* cfg,
                            void** out_card);

#ifdef __cplusplus
}
#endif
