/**
 * @file image_png.h
 * @brief 基线 PNG 解码（**不含隔行扫描**）。范围与划界说明在下面。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么在 JPEG 之后又补 PNG
 * ══════════════════════════════════════════════════════════════════════════
 * v0.8.67 我把图片白名单从六种收窄到 `.jpg/.jpeg/.bmp`，理由是
 * "**收下来却永远显示不出来，比不收更糟**"。而 PNG 恰好是**网页表情最常见的格式** ——
 * 所以那个收窄是一次**有代价的**取舍，我当时就写明"PNG 解码器落地时再加回来"。
 *
 * 本文件就是那件事。加回 PNG 之后，白名单是 `.jpg/.jpeg/.png/.bmp`（v0.8.68 已同步）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 与 `image_bmp` / `image_jpeg` 的关系
 * ══════════════════════════════════════════════════════════════════════════
 * 三者**产出同一种东西**（自上而下的 RGB565 行优先），所以下游
 * （`meme_render` / `ui_render` / `set_image`）**一行都不用改** ——
 * 这是当初把解码器拆成独立模块时就定下的约定，本轮兑现了它。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * ⚠️ 明确**不做**的（写出来，而不是留给以后的人去发现）
 * ══════════════════════════════════════════════════════════════════════════
 * · **隔行扫描（Adam7）不支持** —— 逐行解码器要实现 7 遍不同步长的展开，
 *   而表情素材里隔行 PNG 极少。遇到时明确返回 `IMG_PNG_ERR_INTERLACED`，
 *   而不是"解出一张错位的图"。
 * · **16 位/通道不支持** —— 会降采样成 8 位本来也损失精度，
 *   明确拒绝比静默截断好。
 * · **不做动画（APNG）** —— 只解默认帧。
 * · **不校验 CRC** —— 见 `.cpp` 里的说明（有意为之，代价已记账）。
 */
#ifndef IMAGE_PNG_H
#define IMAGE_PNG_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  IMG_PNG_OK = 0,
  IMG_PNG_ERR_NULL,           /**< 参数为空 */
  IMG_PNG_ERR_NOT_PNG,        /**< 开头不是 89 50 4E 47 */
  IMG_PNG_ERR_TRUNCATED,      /**< 字节流不足 */
  IMG_PNG_ERR_CHUNK,          /**< 段结构异常 */
  IMG_PNG_ERR_NO_HEADER,      /**< 没有 IHDR */
  IMG_PNG_ERR_NO_DATA,        /**< 没有 IDAT */
  IMG_PNG_ERR_UNSUPPORTED,    /**< 位深/颜色类型/压缩方式不支持 */
  IMG_PNG_ERR_INTERLACED,     /**< **隔行扫描不支持** */
  IMG_PNG_ERR_DIMENSIONS,     /**< 宽高非法或过大 */
  IMG_PNG_ERR_INFLATE,        /**< IDAT 解压失败（含 Adler-32 校验）*/
  IMG_PNG_ERR_FILTER,         /**< 行过滤器编号非法 */
  IMG_PNG_ERR_OUT_TOO_SMALL   /**< 输出缓冲或 scratch 装不下 */
} img_png_error_t;

/** 解压后扫描线的格式（供诊断与断言）。 */
typedef enum {
  IMG_PNG_COLOR_GRAY = 0,
  IMG_PNG_COLOR_RGB = 2,
  IMG_PNG_COLOR_PALETTE = 3,
  IMG_PNG_COLOR_GRAY_ALPHA = 4,
  IMG_PNG_COLOR_RGBA = 6
} img_png_color_t;

typedef struct {
  int width, height;
  int bit_depth;              /**< 1 / 2 / 4 / 8 */
  img_png_color_t color;      /**< 颜色类型 */
  int interlaced;             /**< 恒为 0（隔行的会在解析阶段被拒）*/
  int palette_entries;        /**< 调色板项数（非调色板图为 0）*/
  int has_trns;               /**< 有 tRNS 段 */
} img_png_info_t;

const char* img_png_error_name(img_png_error_t e);

/**
 * @brief 只解析头部（IHDR + PLTE），**不解压任何像素**。
 *
 * 与 `img_bmp_peek_size()` / `img_jpeg_parse()` 同一用途：
 * 调用方先拿源尺寸，再决定按什么目标尺寸解码。
 */
img_png_error_t img_png_parse(const uint8_t* data, size_t len, img_png_info_t* out);

/**
 * @brief 解一张 PNG 到 **RGB565** 画布（可同时缩放到目的尺寸，最近邻）。
 *
 * @param dst_w,dst_h  目的尺寸（必须 > 0）
 * @param scratch      中间缓冲（放**解压后的原始扫描线**）
 * @param scratch_cap  scratch 的字节容量
 * @param out          输出像素缓冲（RGB565，行优先，**自上而下**）
 * @param out_cap      输出**像素**容量
 * @param info         结论（`width`/`height` 是**源图**尺寸）
 * @return `IMG_PNG_OK` 或具体错误
 *
 * ⚠️ 与 JPEG 不同，PNG **需要 scratch**：`IDAT` 解出来的是**带过滤器的原始扫描线**
 *    （每行前面多一个 filter 字节），必须先把整段解压出来才能逐行反过滤。
 *    所需字节数由 `img_png_scratch_needed()` 给出。
 */
img_png_error_t img_png_decode_scaled(const uint8_t* data, size_t len,
                                       int dst_w, int dst_h,
                                       uint8_t* scratch, size_t scratch_cap,
                                       uint16_t* out, size_t out_cap,
                                       img_png_info_t* info);

/** 解码所需的 scratch 字节数（**上界**）；参数非法或头解析失败返回 0。 */
size_t img_png_scratch_needed(const uint8_t* data, size_t len);

/**
 * @brief 反过滤一行（Paeth 等 5 种）。
 *
 * 单独导出是为了**能被单独断言** —— 与 `jpeg_idct8x8` 同样的理由：
 * 过滤器写错时图像是**渐变的糊**，肉眼很难判断，而它可以逐字节核对。
 *
 * @param ft     过滤器类型 0..4（其它值返回 0）
 * @param cur    当前行（就地反过滤，长度 `len`）
 * @param prev   上一行（第一行传 nullptr）
 * @param bpp    每像素字节数（用于 Sub/Average/Paeth 的左邻居）
 * @return 1 = 成功，0 = 过滤器编号非法
 */
int img_png_unfilter_row(int ft, uint8_t* cur, const uint8_t* prev, size_t len, int bpp);

#ifdef __cplusplus
}
#endif

#endif /* IMAGE_PNG_H */
