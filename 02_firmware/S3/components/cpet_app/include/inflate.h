/**
 * @file inflate.h
 * @brief **自带的 DEFLATE（RFC 1951）解压**，供 PNG 解码使用。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么自己写，而不是用 zlib
 * ══════════════════════════════════════════════════════════════════════════
 * 本组件的 `CMakeLists.txt` 的 `REQUIRES` 里**没有 zlib**（只有 esp_timer /
 * esp_driver_gpio / littlefs / ArduinoJson），`managed_components` 里也没有。
 *
 * 引入 zlib 意味着加一条依赖、加一次链接期风险，而 PNG 需要的只是
 * DEFLATE 的一小部分：**固定/动态 Huffman 块 + 存储块**。
 * ≈200 行可以写完，且**能在宿主上逐项断言**（这是本项目更看重的东西）。
 *
 * ⚠️ 本实现**只做解压**，不做压缩，不追求速度 —— 理由与 IDCT 那次一致：
 *    **一个我无法验证的"快速"实现，省下的算力换不回一个解错的结果。**
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 两个最容易写错的地方（写在这里，因为错了很难看出来）
 * ══════════════════════════════════════════════════════════════════════════
 * ① **位序是 LSB-first**，与 JPEG 的熵编码**恰好相反**。
 *    JPEG 是 MSB-first（`get_bits` 从高位取），DEFLATE 是低位先取。
 *    把两者混起来会得到一个**能跑但全是乱码**的解压器。
 *
 * ② **Huffman 码是"位反转"的**。RFC 1951 规定 Huffman 码以 MSB-first 写，
 *    但打包进位流时按 LSB-first。所以读到一个 n 位的值时，
 *    要与**位反转后**的规范码比较。
 *    漏掉反转 → 所有码都对不上 → 报"非法码字"，而表本身是对的。
 */
#ifndef INFLATE_H
#define INFLATE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  INFLATE_OK = 0,
  INFLATE_ERR_NULL,          /**< 参数为空 */
  INFLATE_ERR_TRUNCATED,     /**< 输入提前结束 */
  INFLATE_ERR_BAD_BLOCK,     /**< BTYPE = 3（保留值）*/
  INFLATE_ERR_BAD_CODE,      /**< 遇到不合法的 Huffman 码字 */
  INFLATE_ERR_BAD_LENGTH,    /**< 长度/距离码越界，或距离超过已产出数据 */
  INFLATE_ERR_OUT_TOO_SMALL, /**< 输出缓冲装不下 */
  INFLATE_ERR_CHECKSUM       /**< Adler-32 校验失败（传了 zlib 头时）*/
} inflate_status_t;

/**
 * @brief 解压一段**原始 DEFLATE 流**（不含 zlib 头）。
 *
 * @param in,in_len   压缩数据
 * @param out         输出缓冲
 * @param out_cap     输出**容量**
 * @param out_len     实际写入的字节数（可传 nullptr）
 * @return `INFLATE_OK` 或具体错误
 *
 * ⚠️ `out_cap` 不足时返回 `INFLATE_ERR_OUT_TOO_SMALL` 而**不部分成功** ——
 *    部分解压出来的图像是"能显示但错位"的，比明确失败糟得多。
 */
inflate_status_t inflate_raw(const uint8_t* in, size_t in_len,
                             uint8_t* out, size_t out_cap, size_t* out_len);

/**
 * @brief 解压一段 **zlib 流**（RFC 1950：2 字节头 + DEFLATE + 4 字节 Adler-32）。
 *
 * PNG 的 `IDAT` 段拼起来就是这种流。
 *
 * ⚠️ **校验和是要验的**，不是可选项：坏掉的 IDAT 若只靠 DEFLATE 自身，
 *    有一定概率**解出一段看似合理的垃圾**，而 Adler-32 能挡住绝大多数。
 *    解出来的图"颜色不对但结构正常"是最难查的一类问题。
 */
inflate_status_t inflate_zlib(const uint8_t* in, size_t in_len,
                              uint8_t* out, size_t out_cap, size_t* out_len);

/** 单独导出以便断言（zlib 的 Adler-32）。 */
uint32_t inflate_adler32(const uint8_t* data, size_t len);

const char* inflate_status_name(inflate_status_t s);

#ifdef __cplusplus
}
#endif

#endif /* INFLATE_H */
