/**
 * @file cpet_fonts.h
 * @brief CyberPet LVGL 8.4 4bpp 抗锯齿中文字库声明
 */
#ifndef CPET_FONTS_H
#define CPET_FONTS_H

#ifdef __cplusplus
extern "C" {
#endif

#include "lvgl.h"

#ifdef ESP_PLATFORM
/* S3 真机运行期由 cpet_font_pack_mount() 从 mmap CPFN 分区绑定字形表 */
extern lv_font_t cpet_font_cn_16;
extern lv_font_t cpet_font_cn_20;
extern lv_font_t cpet_font_cn_26;
#else
extern const lv_font_t cpet_font_cn_16;
extern const lv_font_t cpet_font_cn_20;
extern const lv_font_t cpet_font_cn_26;
#endif

#ifdef __cplusplus
}
#endif

#endif /* CPET_FONTS_H */
