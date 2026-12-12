/**
 * @file cpet_wallpapers.h
 * @brief CyberPet OS 2.0 内置壁纸与示例 JPG 壁纸 RGB565 资源 (138x168, 3x缩放铺满 410x502)
 */
#ifndef CPET_WALLPAPERS_H
#define CPET_WALLPAPERS_H

#ifdef __cplusplus
extern "C" {
#endif

#include "lvgl.h"

#define CPET_WALLPAPER_ASSET_COUNT 4

extern const lv_img_dsc_t cpet_wp_starry_night;
extern const lv_img_dsc_t cpet_wp_aurora_peaks;
extern const lv_img_dsc_t cpet_wp_deep_space;
extern const lv_img_dsc_t cpet_wp_breathing_aurora;

const lv_img_dsc_t *cpet_wallpaper_get_dsc(uint8_t idx);
const char *cpet_wallpaper_get_title(uint8_t idx);
const char *cpet_wallpaper_get_sub(uint8_t idx);

#ifdef __cplusplus
}
#endif

#endif /* CPET_WALLPAPERS_H */
