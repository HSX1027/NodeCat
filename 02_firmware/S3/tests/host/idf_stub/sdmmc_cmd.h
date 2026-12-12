#pragma once
/* Minimal host stub for ESP-IDF sdmmc_cmd.h so main/sd_card.h compiles on host. */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sdmmc_card_s {
    uint32_t dummy;
} sdmmc_card_t;

#ifdef __cplusplus
}
#endif
