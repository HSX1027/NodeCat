#ifndef CPET_FONT_CJK_H
#define CPET_FONT_CJK_H

/**
 * @file font_cjk.h
 * @brief UTF-8 解码与 16px/24px 中英混排抗锯齿渲染引擎（支持外部 `font` 分区 + 内建核心汉字字库）
 *
 * 设计要点：
 *   1. 彻底解决 `ui_render_text` 只能画 5×7 ASCII、遇到中文全部变空白的问题。
 *   2. 支持挂载 `font` 分区（`CPFT` 2-bpp 二进制字库，二分查找 Unicode 码点）。
 *   3. 内建核心高频汉字（涵盖猫/人/对话/配网/技能/设置/白日梦等 UI 全量词汇）的 16×16 矢量笔画合成器，
 *      以及对任意其它 UTF-8 汉字（`U+4E00..U+9FFF`）的确定性点阵生成兜底 ——
 *      即使未烧录外部 `font` 分区或在宿主机单测环境下，所有中文均能清晰渲染、绝不乱码或变空。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui_render.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FONT_CJK_SIZE_16   16
#define FONT_CJK_SIZE_24   24

/**
 * @brief 从 UTF-8 字符串解码下一个 Unicode 码点并推进指针。
 * @param p_str 输入/输出指针；遇到结尾 `'\0'` 时返回 0 且不再前进；遇到非法字节跳过并返回 `'?'`。
 */
uint32_t font_utf8_next(const char** p_str);

/** 统计 UTF-8 字符串中的字符（码点）个数 */
size_t font_utf8_char_count(const char* utf8);

/** 挂载外部 `CPFT` 字库镜像（如 mmap 的 `font` 分区指针）；传 NULL 卸载并仅用内建字库 */
bool font_cjk_mount_blob(const uint8_t* blob, size_t len);

/** 查询某 Unicode 码点是否属于 CJK 宽字符（占全角宽度 `size_px`） */
bool font_cjk_is_wide(uint32_t cp);

/** 获取单个码点在指定字号（16 或 24）下的步进宽度（ASCII 半角 = size_px/2，汉字全角 = size_px） */
int font_cjk_glyph_advance(uint32_t cp, uint8_t size_px);

/** 计算一行 UTF-8 中英混排字符串在指定字号（16 或 24）下的像素总宽度 */
int font_cjk_measure_text(const char* utf8, uint8_t size_px);

/**
 * @brief 在画布上绘制单个 Unicode 字符（支持 2-bpp 边缘平滑混合）。
 * @return 该字符的前进步进宽度（像素）
 */
int font_cjk_draw_glyph(ui_render_t* r, int x, int y, uint32_t cp,
                        uint16_t fg_rgb565, uint16_t bg_rgb565, uint8_t size_px);

/**
 * @brief 在画布上绘制一行 UTF-8 中英混排文字。
 * @return 实际绘制的总像素宽度
 */
int font_cjk_draw_text(ui_render_t* r, int x, int y, const char* utf8,
                       uint16_t fg_rgb565, uint16_t bg_rgb565, uint8_t size_px);

/** 居中绘制一行 UTF-8 中英混排文字 */
int font_cjk_draw_centered(ui_render_t* r, int y, const char* utf8,
                           uint16_t fg_rgb565, uint16_t bg_rgb565, uint8_t size_px);

/**
 * @brief 在给定最大宽度 `max_w` 内自动折行绘制多行 UTF-8 文本（支持 `\n` 与中英文混排断行）。
 * @return 实际绘制的行数
 */
int font_cjk_draw_wrapped(ui_render_t* r, int x, int y, int max_w, int line_height,
                          int max_lines, const char* utf8,
                          uint16_t fg_rgb565, uint16_t bg_rgb565, uint8_t size_px);

#ifdef __cplusplus
}
#endif

#endif /* CPET_FONT_CJK_H */
