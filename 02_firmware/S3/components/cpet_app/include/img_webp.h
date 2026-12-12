/**
 * @file img_webp.h
 * @brief WebP（RIFF/`WEBP`）容器探测 —— **识别与报尺寸，不还原像素**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 本模块做什么、**不**做什么（这条边界是刻意的）
 * ══════════════════════════════════════════════════════════════════════════
 * ✅ 做：判断它**是不是** WebP、是**哪个变体**、**画布多大**。
 * ❌ 不做：**不还原像素**。
 *
 * 🔴 为什么这样切：WebP 有两个**完全独立**的编解码器 ——
 *    · 有损是 **VP8**（帧内 DCT + 布尔算术编码 + 环路滤波），体量与一个 JPEG 解码器相当；
 *    · 无损是 **VP8L**（LZ77 反向引用 + 多棵 Huffman 树 + 颜色缓存 + 变换），
 *      体量与一个 PNG 解码器相当。
 *    两个都要写，等于把 JPEG 与 PNG 那两轮**各再做一遍**。
 *
 * ⚠️ 而"识别 + 报尺寸"**本身就有用**，不是占位：
 *    · 它让失败**说得清楚** —— "这是 WebP(VP8L)，本固件不解码 WebP"，
 *      而不是像现在这样落进 `MEME_FMT_UNKNOWN` ⇒ 用户/AI 只看到"解不开"，
 *      以为是自己下载错了或者文件坏了；
 *    · 尺寸是**画布规划**需要的信息（即使不显示，也能报"素材是 640x480"）；
 *    · 它是将来真做解码时的**入口与分发**（三个变体走三条路）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 三个变体读尺寸的方法**各不相同** —— 这是最容易写错的地方
 * ══════════════════════════════════════════════════════════════════════════
 * | 变体 | fourcc | 尺寸在哪 | 怎么读 |
 * |---|---|---|---|
 * | 有损 | `VP8 ` | 帧头偏移 6 | **14 位宽 + 14 位高**（小端）|
 * | 无损 | `VP8L` | 载荷偏移 1 | **32 位小端**：`(w-1)` 占低 14 位、`(h-1)` 占接着 14 位 |
 * | 扩展 | `VP8X` | 载荷偏移 4 | **24 位小端、存的是 `值 - 1`** |
 *
 * ⚠️ 三处的**共同陷阱**：头里存的都是 **`尺寸 - 1`**（或 14 位截断），
 *    忘了 `+1` 会得到**恰好小 1 像素**的图 —— 它不会报错，
 *    只会让画面**右/下边缘少一行**，而没人会怀疑是这里错了。
 *
 * ⚠️ 第二个陷阱：`VP8 ` 的尺寸在**帧头里**，而帧头前面还有
 *    3 字节的帧标签 + 3 字节的起始码（`9D 01 2A`）。
 *    直接从载荷开头读会读到**帧标签**，得到荒谬的尺寸而**不报错**。
 */
#ifndef IMG_WEBP_H
#define IMG_WEBP_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  IMG_WEBP_OK = 0,
  IMG_WEBP_ERR_NULL,        /**< 参数为空 */
  IMG_WEBP_ERR_SHORT,       /**< 连 RIFF 头都不够 */
  IMG_WEBP_ERR_NOT_RIFF,    /**< 开头不是 `RIFF` */
  IMG_WEBP_ERR_NOT_WEBP,    /**< RIFF 之后不是 `WEBP`（例如 WAV）*/
  IMG_WEBP_ERR_NO_CHUNK,    /**< 没有可识别的 VP8/VP8L/VP8X 块 */
  IMG_WEBP_ERR_BAD_CHUNK,   /**< 块头/块体越界 */
  IMG_WEBP_ERR_BAD_SIZE     /**< 尺寸字段解出 0 或荒谬值 */
} img_webp_status_t;

const char* img_webp_status_name(img_webp_status_t s);

typedef enum {
  IMG_WEBP_VARIANT_NONE = 0,
  IMG_WEBP_VARIANT_VP8,     /**< 有损（帧内 DCT）*/
  IMG_WEBP_VARIANT_VP8L,    /**< 无损 */
  IMG_WEBP_VARIANT_VP8X     /**< 扩展（动画/透明/ICC 的容器）*/
} img_webp_variant_t;

const char* img_webp_variant_name(img_webp_variant_t v);

typedef struct {
  img_webp_variant_t variant;
  int      width;           /**< 画布宽（1 ~ 16384）*/
  int      height;          /**< 画布高 */
  uint32_t chunk_bytes;     /**< 该变体块的载荷字节数（诊断用）*/
  int      has_alpha_hint;  /**< VP8L 的 alpha_is_used 位 / VP8X 的 Alpha 标志 */
  int      is_animation;    /**< **仅 VP8X** 有意义：ANIM 标志 */
} img_webp_info_t;

/**
 * @brief 探测 WebP 容器。
 *
 * @param d   文件开头若干字节（**不需要整个文件**，覆盖到变体块的头部即可）
 * @param n   `d` 的字节数
 * @param out 结果
 *
 * ⚠️ **不校验像素数据**：本函数只读容器与几个头字段。
 *    所以 `IMG_WEBP_OK` 的含义是"**这是一个结构可辨认的 WebP，尺寸是这么多**"，
 *    **不是**"这个文件能正确解码"。这两件事不能混。
 */
img_webp_status_t img_webp_probe(const uint8_t* d, size_t n, img_webp_info_t* out);

/** 本固件目前**没有** WebP 像素解码器。恒返回 0（= 不能显示）。 */
int img_webp_decoder_available(void);

#ifdef __cplusplus
}
#endif

#endif /* IMG_WEBP_H */
