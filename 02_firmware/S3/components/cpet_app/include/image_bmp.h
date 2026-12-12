#ifndef IMAGE_BMP_H
#define IMAGE_BMP_H

/**
 * @file image_bmp.h
 * @brief **BMP 解码**（纯逻辑）：压缩过的像素流 → RGB565 图画布。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么从 BMP 开始，而不是 JPEG/PNG
 * ══════════════════════════════════════════════════════════════════════════
 * `media_download_core` 的图片白名单**现在**是 `.jpg/.jpeg/.png/.bmp`（v0.8.67 收窄到"真能解"的格式，v0.8.68 随 PNG 解码器落地把 `.png` 加回），
 * 所以真机上最该支持的是 JPEG —— **但 JPEG 需要一个解码库**
 * （引库、内存、真机验证），那是"重活"。
 *
 * BMP 是唯一**不需要任何外部依赖**、且能**完全在宿主机构造与断言**的格式：
 *   · 无压缩容器简单，头解析与像素转换都是纯算术；
 *   · 测试可以**手写字节流**，包括故意写坏的头 —— 这正是解码器最容易出错的地方；
 *   · 24 位 BMP 与 RGB565 是直接映射，量纲天然对齐。
 *
 * ⇒ 先把"解码 → RGB565 → 贴图"这条链路在 BMP 上打通，
 *   JPEG/PNG 以后补进来时只需要**产出同一种输出**，下游一行都不用改。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 只支持到哪一步（**明确划界**，不假装支持）
 * ══════════════════════════════════════════════════════════════════════════
 * | 支持 | 说明 |
 * |---|---|
 * | 24 位 BGR | 最常见，直接映射 RGB565 |
 * | 32 位 BGRA | 忽略 alpha（画布本来就是不透明 RGB565） |
 * | 8 位调色板 | 读调色板表，转 RGB565 |
 * | 自下而上 / 自上而下 | 由 `height` 的**符号**决定 |
 * | `BI_RGB`（无压缩） | |
 *
 * | **不支持**（返回明确错误码） | 原因 |
 * |---|---|
 * | RLE4/RLE8 压缩 | 需要状态机，且这些文件极罕见；宁可拒绝也不要解错 |
 * | 1/4/16/24 位以外的位深 | 同上 |
 * | OS/2 头（12 字节） | 与 Windows 头字段布局不同，混着解会读错偏移 |
 *
 * ⚠️ 本模块**不做内存分配**、不碰文件系统：字节流与输出缓冲都由调用方给。
 *    因此它没有"分配失败"这条路径，也就不可能悄悄用错内存。
 */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 解码错误。**细分到"用户能采取行动"的程度** ——
 * 笼统的"解码失败"对排查毫无帮助（本项目为此付过代价）。 */
typedef enum {
  IMG_BMP_OK = 0,
  IMG_BMP_ERR_NULL,           /**< 参数为空 */
  IMG_BMP_ERR_TRUNCATED,      /**< 字节流不足以容纳头/调色板/像素 */
  IMG_BMP_ERR_SIGNATURE,      /**< 不是 "BM" */
  IMG_BMP_ERR_DIB_SIZE,       /**< DIB 头尺寸不认识（含 OS/2 头） */
  IMG_BMP_ERR_BIT_DEPTH,      /**< 位深不支持 */
  IMG_BMP_ERR_COMPRESSION,    /**< 压缩方式不支持（RLE 等） */
  IMG_BMP_ERR_DIMENSIONS,     /**< 宽/高非法（0、过大、或高度为 0） */
  IMG_BMP_ERR_OUT_TOO_SMALL,  /**< 输出缓冲装不下 */
  IMG_BMP_ERR_PALETTE         /**< 8 位却缺调色板 */
} img_bmp_error_t;

/** 解码结果。 */
typedef struct {
  int width;      /**< 像素宽（正） */
  int height;     /**< 像素高（**正数**，与文件里的符号无关） */
  int top_down;   /**< 1 = 文件是自上而下存的行序 */
  int out_pixels; /**< 写入的像素数 = width*height */
} img_bmp_info_t;

const char* img_bmp_error_name(img_bmp_error_t e);

/**
 * @brief 解一张 BMP 到 RGB565 缓冲。
 *
 * @param data      BMB 字节流（含文件头）
 * @param len       字节数
 * @param out       输出像素缓冲（RGB565，行优先，自上而下）
 * @param out_cap   输出**像素**容量
 * @param info      结论（可传 nullptr）
 * @return IMG_BMP_OK 或具体错误
 *
 * ⚠️ 输出**一律自上而下**，与文件里的行序无关 —— 下游（`ui_render_bitmap`）
 *    只认一种行序。把行序差异**收敛在解码器内部**，而不是让每个调用方记得翻转。
 */
img_bmp_error_t img_bmp_decode(const uint8_t* data, size_t len,
                               uint16_t* out, size_t out_cap,
                               img_bmp_info_t* info);

/**
 * @brief 解 BMP 并**同时缩放到目的尺寸**（最近邻取样）。
 *
 * 为什么需要它：`ui_render_bitmap` 能缩放，但那是"先把整图解出来再缩" ——
 * 一张 2000×2000 的图要 8 MB 解码缓冲才轮到缩放，设备侧不现实。
 * 本函数**按目标尺寸直接取样**，于是缓冲只需要 `dst_w * dst_h`。
 *
 * 代价（明确写出来）：缩小时是**最近邻**，不做抗锯齿 ——
 * 与 `ui_render_bitmap` 的取样方式一致，因此整条链路的画质特性可预期。
 *
 * @param dst_w,dst_h 目的尺寸（必须 > 0）
 * @param info        结论；`width`/`height` 是**源图**尺寸，`out_pixels` 是**目的**像素数
 */
img_bmp_error_t img_bmp_decode_scaled(const uint8_t* data, size_t len,
                                      int dst_w, int dst_h,
                                      uint16_t* out, size_t out_cap,
                                      img_bmp_info_t* info);

/** RGB888 → RGB565（量化用**四舍五入**而不是直接右移截断）。导出以便单独断言。 */
uint16_t img_bmp_rgb565(uint8_t r, uint8_t g, uint8_t b);

/** 只取尺寸，**不解一个像素**。
 *
 * 为什么必须有它：调用方要为解码准备缓冲，就得先知道**目的**尺寸，
 * 而目的尺寸由**源**尺寸按比例算出来。若为了"知道源尺寸"先整解一遍，
 * 那张大图**仍然需要按原尺寸的缓冲** —— "按目标尺寸直接解码"就白做了。
 * （这正是我在 `meme_render` 第一版里犯的错：用 `img_bmp_decode()` 探尺寸，
 *   于是 400x200 的图在只有 4096 像素缓冲时直接失败，见 T29。）
 *
 * 只做头部校验，不触碰像素数据：因此对"头正常但数据被截断"的图会返回成功 ——
 * 那是**有意的**，尺寸探测的职责就是读头。
 */
img_bmp_error_t img_bmp_peek_size(const uint8_t* data, size_t len,
                                  int* out_w, int* out_h, int* out_top_down);

#ifdef __cplusplus
}
#endif

#endif /* IMAGE_BMP_H */
