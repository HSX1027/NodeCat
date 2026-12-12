/**
 * @file cpet_boot_anim.h
 * @brief CyberPet OS 2.0 13.6s Cinematic Cold-Boot Animation & 72-Term Fourier Engine
 *
 * Designed for 410x502 AMOLED (CO5300 QSPI, physical corner radius R=112px).
 * Zero dependency on parallel UI modules; relies only on LVGL 8.4 + C99.
 *
 * 5-Act Cinematic Timeline (Total 13,600 ms, wall-clock locked via lv_tick_elaps):
 *   1. [ 0.0s ~  3.6s] Authentic BIOS/Kernel Hardware Terminal (15 non-uniform delay lines)
 *   2. [ 3.6s ~  4.2s] Electronic Glitch Transition (scan-bars + RGB tear + CRT collapse)
 *   3. [ 4.2s ~  8.6s] All 72-Term Fourier Epicycles Ready -> 1-Stroke Unified Logo (3.1s)
 *                      -> Epicycle Fadeout & Starry Deep-Blue Fill + Cyan Glow (1.3s)
 *   4. [ 8.6s ~ 10.4s] Ascent Dynamics Brand Title + Configurable Staff Credits (1.8s)
 *   5. [10.4s ~ 13.6s] Card-C Mochi Sprout Cat Heavy 3-Stage Drag -> Target Page (3.2s)
 */
#ifndef CPET_BOOT_ANIM_H
#define CPET_BOOT_ANIM_H

#ifdef __cplusplus
extern "C" {
#endif

#include "lvgl.h"
#include "cpet_boot_logo_fourier.h"
#include <stdbool.h>
#include <stdint.h>

#define CPET_BOOT_SCREEN_W          410
#define CPET_BOOT_SCREEN_H          502
#define CPET_BOOT_CORNER_R          112

#define CPET_BOOT_TOTAL_MS          13600u
#define CPET_BOOT_TERM_LINE_COUNT   15u
#define CPET_BOOT_EPICYCLE_DRAW_MAX 18u
#define CPET_BOOT_TRAIL_MAX_PTS     362u
#define CPET_BOOT_GLITCH_BARS       7u
#define CPET_BOOT_STAFF_MAX_LINES   6u

/** Boot target mode selected after the 13.6s sequence */
typedef enum {
    CPET_BOOT_MODE_FIRST_SETUP = 0, /* Drag in First-Time Setup Wizard */
    CPET_BOOT_MODE_NORMAL_LOCK = 1, /* Drag in Lock Screen (Always-Anim pref) */
} cpet_boot_mode_t;

/** Boot animation persistence preference */
typedef enum {
    CPET_BOOT_PREF_FIRST_ONLY  = 0, /* Subsequent boots skip directly to lock */
    CPET_BOOT_PREF_ALWAYS_ANIM = 1, /* Subsequent boots play 13.6s anim -> lock */
} cpet_boot_pref_t;

/** 5-Act state enum */
typedef enum {
    CPET_BOOT_PHASE_TERMINAL = 0, /*  0.0s ~  3.6s */
    CPET_BOOT_PHASE_GLITCH   = 1, /*  3.6s ~  4.2s */
    CPET_BOOT_PHASE_FOURIER  = 2, /*  4.2s ~  8.6s */
    CPET_BOOT_PHASE_CREDITS  = 3, /*  8.6s ~ 10.4s */
    CPET_BOOT_PHASE_CAT_DRAG = 4, /* 10.4s ~ 13.6s */
    CPET_BOOT_PHASE_DONE     = 5, /* >= 13.6s */
} cpet_boot_phase_t;

/** Configurable Staff / Credits block for Act 4 (21.5s ~ 25.0s) */
typedef struct {
    const char *brand_title;
    const char *subtitle;
    uint8_t     line_count;
    const char *lines[CPET_BOOT_STAFF_MAX_LINES];
} cpet_boot_staff_cfg_t;

/** Boot animation event callbacks */
typedef struct {
    void (*on_complete)(cpet_boot_mode_t mode, cpet_boot_pref_t pref, void *user_data);
    void (*on_pref_changed)(cpet_boot_pref_t pref, void *user_data);
    void *user_data;
} cpet_boot_callbacks_t;

/** Boot animation instance (compact static/struct footprint < 3.2 KB) */
typedef struct {
    lv_obj_t *root;
    lv_timer_t *timer;

    cpet_boot_mode_t      mode;
    cpet_boot_pref_t      pref;
    cpet_boot_phase_t     phase;
    cpet_boot_staff_cfg_t staff;
    cpet_boot_callbacks_t cbs;

    uint32_t elapsed_ms;
    uint32_t last_tick_ms;
    uint8_t  term_visible_lines;
    uint8_t  active_harmonics;
    int8_t   last_act_group;
    bool     last_blink_on;
    bool     finished;

    /* Shared compact styles */
    lv_style_t style_logo;
    lv_style_t style_arm;
    lv_style_t style_cat_white;
    lv_style_t style_cat_cyan;

    /* Act 1: Compact Kernel Terminal */
    lv_obj_t *term_box;
    lv_obj_t *term_lines[CPET_BOOT_TERM_LINE_COUNT];
    lv_obj_t *term_badges[CPET_BOOT_TERM_LINE_COUNT];
    lv_obj_t *term_cursor;

    /* Act 2: Glitch scan-bars */
    lv_obj_t *glitch_bars[CPET_BOOT_GLITCH_BARS];

    /* Act 3: All-at-once 72-Term Fourier Epicycles + Unified Starry Fill */
    lv_obj_t *epicycle_rings[CPET_BOOT_EPICYCLE_DRAW_MAX];
    lv_obj_t *epicycle_arm;
    lv_obj_t *logo_trail;
    lv_obj_t *harmonic_lbl;
    lv_obj_t *pen_halo;
    lv_obj_t *pen_core;
    lv_obj_t *fill_overlay;
    float     fill_cx;
    float     fill_cy;
    float     fill_sc;
    float     fill_p;
    lv_opa_t  fill_opa;
    float     star_phase;

    /* Act 4: Brand & Staff */
    lv_obj_t *brand_lbl;
    lv_obj_t *brand_div;
    lv_obj_t *staff_lbls[CPET_BOOT_STAFF_MAX_LINES];

    /* Act 5: Mochi Sprout Cat + Dragged Target Panel */
    lv_obj_t *target_panel;
    lv_obj_t *pref_pill_lbl;
    lv_obj_t *cat_layer;
    lv_obj_t *cat_line_body;
    lv_obj_t *cat_line_sprout_l;
    lv_obj_t *cat_line_sprout_r;
    lv_obj_t *cat_line_ear_l;
    lv_obj_t *cat_line_ear_r;
    lv_obj_t *cat_line_paw_l;
    lv_obj_t *cat_line_paw_r;
    lv_obj_t *cat_line_eye_l;
    lv_obj_t *cat_line_eye_r;
    lv_obj_t *cat_line_mouth;
    lv_obj_t *cat_blush_l;
    lv_obj_t *cat_blush_r;
    lv_obj_t *cat_sweat;

    /* Incremental Fourier trace cache & epicycle/fill dirty tracking */
    lv_point_t trace_pts[CPET_BOOT_TRAIL_MAX_PTS];
    uint16_t   trace_cached_n;
    uint16_t   trail_drawn_n;
    lv_opa_t   trail_last_opa;
    float      trace_cached_cx;
    float      trace_cached_cy;
    float      trace_cached_sc;
    bool       trace_cache_valid;
    lv_coord_t ring_last_x[CPET_BOOT_EPICYCLE_DRAW_MAX];
    lv_coord_t ring_last_y[CPET_BOOT_EPICYCLE_DRAW_MAX];
    lv_coord_t ring_last_r[CPET_BOOT_EPICYCLE_DRAW_MAX];
    lv_opa_t   ring_last_opa[CPET_BOOT_EPICYCLE_DRAW_MAX];
    lv_opa_t   arm_last_opa;
    lv_opa_t   epi_lbl_last_opa;
    uint32_t   last_star_inv_ms;
    lv_coord_t last_panel_x;
    uint32_t   last_act5_ms;
    uint8_t    last_act5_substage;
    lv_coord_t cat_last_blush_w;
    lv_coord_t cat_last_blush_h;
    lv_coord_t cat_last_sweat_d;

    /* Point buffers (kept strictly <= ~3.8 KB total) */
    lv_point_t trail_pts[CPET_BOOT_TRAIL_MAX_PTS];
    lv_point_t arm_pts[CPET_BOOT_EPICYCLE_DRAW_MAX + 1u];
    lv_point_t cat_pts_body[36];
    lv_point_t cat_pts_sprout_l[10];
    lv_point_t cat_pts_sprout_r[10];
    lv_point_t cat_pts_ear_l[4];
    lv_point_t cat_pts_ear_r[4];
    lv_point_t cat_pts_paw_l[6];
    lv_point_t cat_pts_paw_r[6];
    lv_point_t cat_pts_eye_l[5];
    lv_point_t cat_pts_eye_r[5];
    lv_point_t cat_pts_mouth[9];
} cpet_boot_anim_t;

/** Fill default Ascent Dynamics staff placeholder configuration */
void cpet_boot_staff_cfg_default(cpet_boot_staff_cfg_t *cfg);

/**
 * Initialize and mount the 13.6s boot animation inside `parent` (NULL -> lv_scr_act()).
 * If `auto_timer` is true, starts a 16ms (~60Hz) LVGL timer automatically.
 * Otherwise caller drives frames deterministically via `cpet_boot_anim_set_time_ms()`.
 */
void cpet_boot_anim_init(cpet_boot_anim_t *anim,
                         lv_obj_t *parent,
                         cpet_boot_mode_t mode,
                         cpet_boot_pref_t initial_pref,
                         const cpet_boot_staff_cfg_t *staff_cfg,
                         const cpet_boot_callbacks_t *callbacks,
                         bool auto_timer);

/** Advance animation by delta_ms (useful in manual/loop mode) */
void cpet_boot_anim_tick(cpet_boot_anim_t *anim, uint32_t delta_ms);

/** Seek animation deterministically to an exact timestamp in [0, 13600] ms */
void cpet_boot_anim_set_time_ms(cpet_boot_anim_t *anim, uint32_t time_ms);

/** Query current act/phase */
cpet_boot_phase_t cpet_boot_anim_get_phase(const cpet_boot_anim_t *anim);

/** Query current harmonic count active in Act 3 */
uint8_t cpet_boot_anim_get_harmonics(const cpet_boot_anim_t *anim);

/** Query current user preference (First-Only vs Always-Anim) */
cpet_boot_pref_t cpet_boot_anim_get_pref(const cpet_boot_anim_t *anim);

/** Stop timer and destroy LVGL root container cleanly */
void cpet_boot_anim_destroy(cpet_boot_anim_t *anim);

/**
 * Evaluate K-term Fourier logo curve (`1 <= active_terms <= 72`) at theta in [0, 2*PI]
 * centered at (cx, cy). Supports smooth harmonic growth (`newest_gain` in [0, 1]).
 */
void cpet_boot_eval_fourier_k(float theta, float cx, float cy, float scale,
                              uint8_t active_terms, float newest_gain,
                              float *out_x, float *out_y,
                              lv_point_t *out_arm_pts,
                              float *out_ring_cx, float *out_ring_cy,
                              float *out_ring_r, uint8_t ring_count);

#ifdef __cplusplus
}
#endif

#endif /* CPET_BOOT_ANIM_H */
