/**
 * @file overlay_skill_stage.h
 * @brief 实验性自编程微技能运行舞台与 AI 绘图展示浮层 (LVGL 8.4)
 */
#ifndef OVERLAY_SKILL_STAGE_H
#define OVERLAY_SKILL_STAGE_H

#ifdef __cplusplus
extern "C" {
#endif

#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct cpet_overlay_skill_stage cpet_overlay_skill_stage_t;

#define CPET_STAGE_CV_SLOTS 4

typedef struct {
    bool            active;
    char            skill_name[32];
    char            mood_label[16];
    char            text[256];
    bool            has_image;
    const uint16_t *rgb565_pixels;
    uint16_t        img_w;
    uint16_t        img_h;
    bool            has_canvas;
    bool            cv_text_valid[CPET_STAGE_CV_SLOTS];
    char            cv_texts[CPET_STAGE_CV_SLOTS][64];
    bool            cv_val_valid[CPET_STAGE_CV_SLOTS];
    int32_t         cv_vals[CPET_STAGE_CV_SLOTS];   /* 0..100 百分比 */
    bool            cv_color_valid[CPET_STAGE_CV_SLOTS];
    uint32_t        cv_colors[CPET_STAGE_CV_SLOTS];
} cpet_skill_stage_state_t;

typedef void (*cpet_skill_stage_stop_cb_t)(void *user_data);

cpet_overlay_skill_stage_t *cpet_overlay_skill_stage_create(
    lv_obj_t *parent,
    cpet_skill_stage_stop_cb_t on_stop,
    void *user_data);

void cpet_overlay_skill_stage_update(
    cpet_overlay_skill_stage_t *ov,
    const cpet_skill_stage_state_t *state);

void cpet_overlay_skill_stage_hide(cpet_overlay_skill_stage_t *ov);

#ifdef __cplusplus
}
#endif

#endif /* OVERLAY_SKILL_STAGE_H */
