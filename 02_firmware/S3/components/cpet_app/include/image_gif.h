/**
 * @file image_gif.h
 * @brief GIF 解码（**取第一帧**，合成到 RGB565 画布）。范围与划界见下。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么在 PNG 之后又补 GIF
 * ══════════════════════════════════════════════════════════════════════════
 * v0.8.67 我把图片白名单收窄到"显示层真的能解"的格式，理由是
 * **"收下来却永远显示不出来，比不收更糟"**。之后：
 *   · v0.8.68 补了 PNG 解码，
 *   · v0.8.69 把 `.png` 加回白名单并接进端到端通路。
 *
 * GIF 是**表情包最常见的格式之一**，而它一直停在"解不了所以不收"。
 * 本文件把它补上，于是白名单可以再加一项。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * ⚠️ 明确**不做**的（写出来，而不是留给以后的人去发现）
 * ══════════════════════════════════════════════════════════════════════════
 * ① **不做动画。** 只解**第一帧**。
 *
 *    理由：动画需要"每帧什么时候显示"的**调度**，而本设备的程序是
 *    沙盒里的**有限指令流**（`meme_render` 是同步的一次调用）。
 *    要放动画就得让 UI 有一个逐帧的时钟，那是**另一个特性**
 *    （而且它与"AI 自编程的表达力"是两件事）。
 *    ⇒ 只解第一帧，并且**在头文件与日志里都写明**：
 *      显示的是第一帧，不是"动图"。**静默地只显示第一帧是最坏的做法** ——
 *      用户会以为解码坏了。
 *
 * ② **不做透明合成到既有画布。** GIF 的透明索引会被**合成到白底**，
 *    与 PNG/JPEG 的 alpha 处理一致（`ui_render` 的透明键是**输出像素值**，
 *    不是一条独立通路）。
 *
 * ③ **不做隔行（interlace）以外的增强**：隔行**支持**（它只是行序不同），
 *    但"帧数很多"的图仍然只看第一帧。
 *
 * ④ **不做 GIF87a 之外的怪格式**：87a/89a 都认（签名只差一字节），
 *    89a 的扩展块（图形控制/注释/应用）**跳过**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 与其它三个解码器的关系
 * ══════════════════════════════════════════════════════════════════════════
 * 产出同一种东西（自上而下的 RGB565 行优先），所以下游一行都不用改 ——
 * 这是当初把解码器拆成独立模块时定下的约定，BMP/JPEG/PNG/GIF 四次都兑现了。
 */
#ifndef IMAGE_GIF_H
#define IMAGE_GIF_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  IMG_GIF_OK = 0,
  IMG_GIF_ERR_NULL,
  IMG_GIF_ERR_NOT_GIF,        /**< 开头不是 `GIF87a`/`GIF89a` */
  IMG_GIF_ERR_TRUNCATED,      /**< 字节流不足 */
  IMG_GIF_ERR_BAD_HEADER,     /**< 逻辑屏描述符异常 */
  IMG_GIF_ERR_NO_IMAGE,       /**< 没有图像描述符（只有扩展块）*/
  IMG_GIF_ERR_NO_PALETTE,     /**< 既无全局也无局部调色板 */
  IMG_GIF_ERR_BAD_LZW,        /**< LZW 码流损坏（码字越界 / 未终止）*/
  IMG_GIF_ERR_DIMENSIONS,     /**< 宽高非法或过大 */
  IMG_GIF_ERR_SHORT_PIXELS,   /**< 解出的索引数不足一帧 */
  IMG_GIF_ERR_OUT_TOO_SMALL   /**< 输出缓冲装不下 */
} img_gif_error_t;

/** 解出的这一帧的元信息（供诊断与断言）。 */
typedef struct {
  int width, height;          /**< **画布**尺寸（逻辑屏）*/
  int frame_w, frame_h;       /**< 这一帧的尺寸（可能小于画布）*/
  int frame_x, frame_y;       /**< 这一帧在画布里的位置 */
  int interlaced;             /**< 这一帧是否隔行存储 */
  int palette_entries;        /**< 调色板项数 */
  int frames_seen;            /**< 文件里一共有几个图像描述符（>=1）*/
  int animated;               /**< `frames_seen > 1` —— **只解了第一帧** */
} img_gif_info_t;

const char* img_gif_error_name(img_gif_error_t e);

/**
 * @brief 只解析头部（签名 + 逻辑屏 + 第一帧的图像描述符），**不解 LZW**。
 *
 * 与 `img_bmp_peek_size()` / `img_png_parse()` 同一用途：先拿源尺寸。
 */
img_gif_error_t img_gif_parse(const uint8_t* data, size_t len, img_gif_info_t* out);

/**
 * @brief 解第一帧到 **RGB565** 画布（可缩放到目的尺寸，最近邻）。
 *
 * @param scratch      解压后的**索引**缓冲（每像素 1 字节），
 *                     容量至少要 `画布宽 × 画布高`
 * @param scratch_cap  scratch 的字节容量
 * @param out          输出（RGB565，行优先，自上而下）
 * @param out_cap      输出**像素**容量
 *
 * ⚠️ **需要 scratch**：LZW 解出的是整帧索引，再按调色板转色 ——
 *    与 `image_png` 同理（先整段解出，再逐像素转）。
 *
 * ⚠️ 画布上**未被这一帧覆盖**的区域保持输出缓冲的**原值**，不由本函数填色：
 *    调用方通常先清成背景色。这一条写在这里，因为"没覆盖的地方是什么颜色"
 *    是个真实问题，而本函数刻意不替调用方决定。
 */
img_gif_error_t img_gif_decode_scaled(const uint8_t* data, size_t len,
                                      int dst_w, int dst_h,
                                      uint8_t* scratch, size_t scratch_cap,
                                      uint16_t* out, size_t out_cap,
                                      img_gif_info_t* info);

/** 解码所需索引缓冲的字节数（= 画布像素数）；参数非法或头解析失败返回 0。 */
size_t img_gif_scratch_needed(const uint8_t* data, size_t len);

/**
 * @brief 解一段 LZW 码流（GIF 变体）到索引数组。
 *
 * 单独导出是为了**能被单独断言** —— 与 `jpeg_idct8x8` / `img_png_unfilter_row`
 * 同样的理由：LZW 的**码长增长时机**写错时，图案会"半张对、半张错"，
 * 肉眼很难判断，而它可以逐字节核对。
 *
 * @param min_code_size  LZW 最小码长（GIF 的 `LZW minimum code size`，2..8）
 * @param max_out        输出上限
 * @param out_len        实际写出的索引数
 * @return `IMG_GIF_OK` 或错误
 */
img_gif_error_t img_gif_lzw_decode(const uint8_t* data, size_t len,
                                   int min_code_size,
                                   uint8_t* out, size_t max_out, size_t* out_len);

#ifdef __cplusplus
}
#endif

#endif /* IMAGE_GIF_H */
