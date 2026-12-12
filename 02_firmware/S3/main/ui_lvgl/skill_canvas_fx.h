/**
 * @file skill_canvas_fx.h
 * @brief AMOLED 轻量级相对坐标视觉画布引擎 (LVGL 8.4 · 静态对象池 · 零堆碎片)
 */
#ifndef SKILL_CANVAS_FX_H
#define SKILL_CANVAS_FX_H

#ifdef __cplusplus
extern "C" {
#endif

#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

#define CV_FX_ARC_SLOTS    2
#define CV_FX_BAR_SLOTS    2
#define CV_FX_ORB_SLOTS    2
#define CV_FX_SPARK_SLOTS  1
#define CV_FX_HERO_SLOTS   3
#define CV_FX_SPARK_PTS    24

typedef enum {
    CV_FX_ALIGN_CENTER = 0,
    CV_FX_ALIGN_TOP_LEFT,
    CV_FX_ALIGN_TOP_MID,
    CV_FX_ALIGN_BOTTOM_MID,
} cv_fx_align_t;

typedef enum {
    CV_FX_FONT_BODY = 0,
    CV_FX_FONT_SMALL,
    CV_FX_FONT_TITLE,
    CV_FX_FONT_NUM_MD,
    CV_FX_FONT_NUM_LG,
} cv_fx_font_t;

bool skill_canvas_fx_create(lv_obj_t *parent);
void skill_canvas_fx_set_visible(bool visible);
void skill_canvas_fx_clear(void);
void skill_canvas_fx_destroy(void);

/* val_0_1000 为画布内部千分比精度 (0..1000)；上层 cv_val(0..100%) 由 overlay_skill_stage 按 *10 映射 */
void skill_canvas_fx_set_arc(uint8_t slot, int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                             cv_fx_align_t align, int32_t val_0_1000, uint32_t color_hex,
                             uint8_t stroke_px, uint8_t pulse);
void skill_canvas_fx_set_bar(uint8_t slot, int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                             cv_fx_align_t align, int32_t val_0_1000, uint32_t color_hex);
void skill_canvas_fx_set_orb(uint8_t slot, int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                             cv_fx_align_t align, uint32_t color_hex);
void skill_canvas_fx_set_spark(uint8_t slot, int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                               cv_fx_align_t align, uint32_t color_hex);
void skill_canvas_fx_spark_push(uint8_t slot, int32_t val);
void skill_canvas_fx_set_hero(uint8_t slot, int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                              cv_fx_align_t align, const char *text, uint32_t color_hex,
                              cv_fx_font_t font_tier, bool with_card);

#ifdef __cplusplus
}
#endif

#endif /* SKILL_CANVAS_FX_H */
