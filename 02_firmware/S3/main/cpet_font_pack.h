#ifndef CPET_FONT_PACK_H
#define CPET_FONT_PACK_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 将 mmap 后的 CPFN 字库镜像零拷贝挂载至 LVGL 三套字体
 *        (`cpet_font_cn_16` / `cpet_font_cn_20` / `cpet_font_cn_26`)。
 * @note  `blob` 在系统运行期内不得 unmap；失败时保持 Montserrat 兜底不变。
 */
bool cpet_font_pack_mount(const void *blob, size_t len);

/** @brief 获取 CPFN 内嵌的 `font16.cpft` 视图（供自绘引擎复用） */
bool cpet_font_pack_get_cpft(const void **out_ptr, size_t *out_len);

bool cpet_font_pack_is_mounted(void);

#ifdef __cplusplus
}
#endif

#endif /* CPET_FONT_PACK_H */
