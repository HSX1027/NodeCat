#ifndef CPET_WALLPAPER_IMAGE_H
#define CPET_WALLPAPER_IMAGE_H

/**
 * @file wallpaper_image.h
 * @brief JPG / BMP 自定义壁纸解码与锁屏/桌面双目标配置
 *
 * 内存红线：
 *   - 零内部 DRAM 大静态数组；
 *   - 解码输出 RGB565_LE 缓冲由调用方提供（设备侧放 PSRAM，如 410*502*2 = 411,640 B）；
 *   - 解码按魔数（0xFF 0xD8 = JPEG，'B''M' = BMP）自动嗅探，不依赖文件名后缀；
 *   - 统一执行 aspect-fill（等比铺满 + 居中裁切）到目标宽高（默认 410x502）。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "wallpaper.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WP_CUSTOM_PATH_MAX   96u
#define WP_IMG_DEFAULT_W     UI_W
#define WP_IMG_DEFAULT_H     UI_H
#define WP_IMG_MAX_SRC_DIM   4096

/** 壁纸应用目标 */
typedef enum {
    WP_TARGET_LOCK    = 1,  /**< 仅锁屏壁纸 */
    WP_TARGET_DESKTOP = 2,  /**< 仅桌面壁纸 */
    WP_TARGET_BOTH    = 3   /**< 同时应用到锁屏与桌面 */
} wallpaper_target_t;

/** 锁屏 / 桌面双目标壁纸配置 */
typedef struct {
    uint8_t lock_builtin_id;
    char    lock_custom_path[WP_CUSTOM_PATH_MAX];
    uint8_t desktop_builtin_id;
    char    desktop_custom_path[WP_CUSTOM_PATH_MAX];
} wallpaper_prefs_t;

/** 识别到的图片容器格式 */
typedef enum {
    WP_IMG_FMT_UNKNOWN = 0,
    WP_IMG_FMT_BMP     = 1,
    WP_IMG_FMT_JPEG    = 2
} wallpaper_img_fmt_t;

/** 解码元信息（供日志/测试断言） */
typedef struct {
    wallpaper_img_fmt_t fmt;
    int                 src_w;
    int                 src_h;
    int                 dst_w;
    int                 dst_h;
    int                 crop_x;
    int                 crop_y;
    int                 crop_w;
    int                 crop_h;
} wallpaper_img_info_t;

/**
 * @brief 初始化双目标壁纸配置为出厂默认值（均为 WP_STARFIELD，自定义路径清空）。
 */
void wallpaper_prefs_init_default(wallpaper_prefs_t* prefs);

/**
 * @brief 将壁纸选择应用到锁屏、桌面或双目标。
 *
 * @param prefs       配置结构体
 * @param target      WP_TARGET_LOCK / WP_TARGET_DESKTOP / WP_TARGET_BOTH
 * @param builtin_id  内置壁纸 ID（0..WP_COUNT-1；越界时回退到 WP_STARFIELD）
 * @param custom_path 自定义图片路径（传入 NULL 或空串时清空对应自定义路径）
 * @return true 成功；false 参数非法（prefs 为空或 target 非法）
 */
bool wallpaper_prefs_apply(wallpaper_prefs_t* prefs,
                           wallpaper_target_t target,
                           uint8_t builtin_id,
                           const char* custom_path);

/**
 * @brief 根据文件魔数识别图片格式（"BM" -> BMP，0xFF 0xD8 -> JPEG），不依赖扩展名。
 */
wallpaper_img_fmt_t wallpaper_image_detect_format(const uint8_t* data, size_t len);

/**
 * @brief 计算 aspect-fill（等比铺满 + 居中裁切）在源图上的裁切区域。
 *
 * @return true 参数合法且计算完成；false 尺寸非法
 */
bool wallpaper_image_calc_aspect_fill_crop(int src_w, int src_h,
                                           int dst_w, int dst_h,
                                           int* out_crop_x, int* out_crop_y,
                                           int* out_crop_w, int* out_crop_h);

/**
 * @brief 解码内存中的 JPG / BMP 字节流，aspect-fill 居中裁切缩放到 dst_w x dst_h RGB565_LE。
 *
 * @param data           图片字节流
 * @param len            字节长度
 * @param dst_w, dst_h   目标宽高（如 410, 502）
 * @param dst_rgb565     调用方提供的输出缓冲（设备侧放 PSRAM）
 * @param dst_cap_pixels dst_rgb565 的像素容量（必须 >= dst_w * dst_h）
 * @param info           可选输出解码信息（可为 NULL）
 * @return true 解码并写入成功；false 格式不支持、数据损坏或缓冲不足
 */
bool wallpaper_image_decode_mem(const uint8_t* data, size_t len,
                                int dst_w, int dst_h,
                                uint16_t* dst_rgb565, size_t dst_cap_pixels,
                                wallpaper_img_info_t* info);

/**
 * @brief 从文件路径流式读取并解码 JPG / BMP 到 dst_w x dst_h RGB565_LE（不整图读入 DRAM）。
 *
 * @param path           图片文件路径（如 /sdcard/wallpapers/bg.jpg）
 * @param dst_w, dst_h   目标宽高（如 410, 502）
 * @param dst_rgb565     调用方提供的输出缓冲（设备侧放 PSRAM）
 * @param dst_cap_pixels dst_rgb565 的像素容量
 * @param info           可选输出解码信息（可为 NULL）
 * @return true 成功；false 文件不存在、格式不支持、数据损坏或缓冲不足
 */
bool wallpaper_image_decode_file(const char* path,
                                 int dst_w, int dst_h,
                                 uint16_t* dst_rgb565, size_t dst_cap_pixels,
                                 wallpaper_img_info_t* info);

#ifdef __cplusplus
}
#endif

#endif /* CPET_WALLPAPER_IMAGE_H */
