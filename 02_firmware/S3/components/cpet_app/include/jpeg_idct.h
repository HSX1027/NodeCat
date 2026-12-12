#ifndef JPEG_IDCT_H
#define JPEG_IDCT_H

/**
 * @file jpeg_idct.h
 * @brief 8x8 整数反 DCT。**单独成模块，为的是能单独断言**。
 *
 * 为什么不放在 `image_jpeg.cpp` 里当一个 static 函数：反 DCT 是整条 JPEG
 * 链路里最"能跑但不对"的一环，而定标错误只能靠**闭式解**抓 ——
 * 只有把它暴露出来，才能用"只有 DC 系数"这种有精确解的情形单独钉死。
 *
 * 定标约定（**必须写在接口上，否则调用方与实现各按自己的理解**）：
 *   · 输入：**已反量化**的 64 个系数，**自然序** `coef[v*8+u]`；
 *   · 输出：8x8 的 8 位像素，**已加 128 偏置、已饱和到 [0,255]**。
 *
 * ⚠️ 具体定标（"DC 除以 8"）不是实现细节而是**约定**：
 *    JPEG 的 DC 系数等于 `(块均值 - 128) * 8`，所以"只有 DC"时
 *    正确输出是常数 `clamp(dc/8 + 128)`。这条在下面被用例钉住。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 反 DCT 一个 8x8 块。
 * @param coef 64 个已反量化系数（自然序，`coef[v*8+u]`）
 * @param out  64 字节输出（行优先）
 */
void jpeg_idct8x8(const int* coef, uint8_t* out);

#ifdef __cplusplus
}
#endif

#endif /* JPEG_IDCT_H */
