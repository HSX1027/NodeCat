/**
 * @file cpet_boot_anim.c
 * @brief CyberPet OS 2.0 13.6s Cinematic Cold-Boot Animation & 72-Term Fourier Engine
 */
#include "cpet_boot_anim.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BOOT_PI         3.14159265f
#define BOOT_TWO_PI     6.28318530f
#define BOOT_DEG2RAD    (BOOT_PI / 180.0f)

/* Cyber-Cute AMOLED Palette */
#define COL_BLACK       0x000000u
#define COL_BG          0x080B12u
#define COL_CARD        0x131A26u
#define COL_BORDER      0x24344Du
#define COL_DEEP_BLUE   0x0E2F66u
#define COL_CYAN        0x38BDF8u
#define COL_SPROUT      0x5EEAD4u
#define COL_CYAN_GLOW   0xBAE6FDu
#define COL_CYAN_RING   0x1E4B6Eu
#define COL_MINT        0x34D399u
#define COL_PURPLE      0xA78BFAu
#define COL_AMBER       0xFBBF24u
#define COL_MAGENTA     0xEC4899u
#define COL_CORAL       0xFB7185u
#define COL_TEXT_PRI    0xF8FAFCu
#define COL_TEXT_SEC    0x94A3B8u
#define COL_CAT_WHITE   0xFFFFFFu

/* 5-Act Cinematic Timeline (ms, wall-clock locked to 13,600ms) */
#define T_TERM_END          3600u   /* Act 1:  0.0s ~  3.6s (3.6s) */
#define T_GLITCH_END        4200u   /* Act 2:  3.6s ~  4.2s (0.6s) */
#define T_FOURIER_DRAW_END  7300u   /* Act 3A: 4.2s ~  7.3s (3.1s 1-stroke) */
#define T_FOURIER_FADE_END  7600u   /* Act 3B: 7.3s ~  7.6s (0.3s epicycle fade) */
#define T_FILL_END          8400u   /* Act 3C: 7.6s ~  8.4s (0.8s starry fill) */
#define T_LOGO_HOLD_END     8600u   /* Act 3 : 8.4s ~  8.6s (0.2s hold, fill+hold=1.3s) */
#define T_CREDITS_END       10400u  /* Act 4:  8.6s ~ 10.4s (1.8s) */
#define T_CAT_PULL_START    10950u  /* Act 5A: 10.4s ~ 10.95s cat leap */
#define T_CAT_PULL_END      12850u  /* Act 5B: 10.95s ~ 12.85s 3-stage pull */
#define T_TOTAL_END         CPET_BOOT_TOTAL_MS /* 13.6s */

#define BOOT_EPICYCLE_SHOW_LIMIT 12u

/* Authentic BIOS / Kernel Cold-Boot Log with non-uniform realistic pauses (80ms~480ms) */
typedef struct {
    const char *text;
    const char *badge;
    uint32_t    badge_col;
} boot_term_row_t;

static const uint16_t s_term_appear_ms[CPET_BOOT_TERM_LINE_COUNT] = {
       0u, /* +90ms:  fast CPU/PSRAM check */
      90u, /* +110ms: I2C0 push-pull init */
     200u, /* +160ms: PMIC BLDO2/ALDO4 write */
     360u, /* +100ms: PMIC DCDC4=off DCDC1=3.3V */
     460u, /* +310ms: CO5300 AMOLED power-on + QSPI */
     770u, /* +90ms:  TCA9534 @0x20 cfg=0x9F */
     860u, /* +170ms: ES7210 Mic codec setup */
    1030u, /* +90ms:  CST820 Touch probe */
    1120u, /* +410ms: SDMMC 4b TF FAT32 mount */
    1530u, /* +480ms: HSPI -> PICO-N8R2 handshake */
    2010u, /* +100ms: QMI8658A 6-Axis IMU WHO_AM_I */
    2110u, /* +390ms: BT/WiFi coproc sync */
    2500u, /* +280ms: VFS/LittleFS mount */
    2780u, /* +470ms: PetAI sandbox + VM ready */
    3250u, /* +350ms cursor pause -> 3600ms glitch */
};

static const boot_term_row_t s_term_rows[CPET_BOOT_TERM_LINE_COUNT] = {
    { "[ 0.004] ESP32-S3R8 PSRAM 8MB",  "[ OK ]", COL_MINT },
    { "[ 0.090] I2C0 push-pull 20ms",     "[ OK ]", COL_MINT },
    { "[ 0.200] PMIC 0x97=1C 0x90|=20",   "[3.3V]", COL_MINT },
    { "[ 0.360] PMIC 0x80=01 0x82=12",    "[3.3V]", COL_MINT },
    { "[ 0.460] CO5300 QSPI 4b 40MHz",    "[OLED]", COL_CYAN },
    { "[ 0.770] TCA9534 @0x20 cfg=0x9F",  "[SAFE]", COL_MINT },
    { "[ 0.860] ES7210 Mic 48k 2ch",      "[ OK ]", COL_MINT },
    { "[ 1.030] CST820 Touch @0x15",      "[ OK ]", COL_MINT },
    { "[ 1.120] SDMMC 4b TF FAT32",       "[ OK ]", COL_MINT },
    { "[ 1.530] HSPI -> PICO-N8R2",       "[LINK]", COL_CYAN },
    { "[ 2.010] QMI8658A 6-Axis IMU",     "[ OK ]", COL_MINT },
    { "[ 2.110] BT/WiFi coproc sync",     "[LINK]", COL_CYAN },
    { "[ 2.500] VFS/LittleFS mount",      "[ OK ]", COL_MINT },
    { "[ 2.780] PetAI sandbox ready",     "[ OK ]", COL_MINT },
    { "[ 3.250] HANDOFF CYBERPET OS 2.0", "[BOOT]", COL_CYAN },
};

typedef struct {
    float x;
    float y;
} boot_vec2_t;

static float clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float lerpf(float a, float b, float t)
{
    return a + (b - a) * t;
}

static float smoothstep01(float t)
{
    t = clampf(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static float ease_out_cubic(float t)
{
    float u = 1.0f - clampf(t, 0.0f, 1.0f);
    return 1.0f - u * u * u;
}

static lv_opa_t opa_from_f(float a)
{
    int v = (int)lroundf(clampf(a, 0.0f, 1.0f) * 255.0f);
    return (lv_opa_t)v;
}

static boot_vec2_t vec_rot(boot_vec2_t p, boot_vec2_t piv, float deg)
{
    float r = deg * BOOT_DEG2RAD;
    float c = cosf(r);
    float s = sinf(r);
    float dx = p.x - piv.x;
    float dy = p.y - piv.y;
    boot_vec2_t out = { piv.x + dx * c - dy * s, piv.y + dx * s + dy * c };
    return out;
}

static void set_obj_hidden(lv_obj_t *obj, bool hidden)
{
    if (!obj) return;
    const bool is_hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (is_hidden == hidden) return;
    if (hidden) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static void make_plain_container(lv_obj_t *obj)
{
    lv_obj_remove_style_all(obj);
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

void cpet_boot_staff_cfg_default(cpet_boot_staff_cfg_t *cfg)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->brand_title = "ASCENT DYNAMICS";
    cfg->subtitle    = "CyberPet OS 2.0";
    cfg->line_count  = 4u;
    cfg->lines[0]    = "Core Architecture | Embedded Systems";
    cfg->lines[1]    = "Firmware & Hardware | [Staff Slot 01]";
    cfg->lines[2]    = "UI/UX & PetAI Engine | [Staff Slot 02]";
    cfg->lines[3]    = "Visual & Acoustics | [Staff Slot 03]";
}

void cpet_boot_eval_fourier_k(float theta, float cx, float cy, float scale,
                              uint8_t active_terms, float newest_gain,
                              float *out_x, float *out_y,
                              lv_point_t *out_arm_pts,
                              float *out_ring_cx, float *out_ring_cy,
                              float *out_ring_r, uint8_t ring_count)
{
    if (active_terms < 1u) active_terms = 1u;
    if (active_terms > CPET_LOGO_FOURIER_TERMS) active_terms = CPET_LOGO_FOURIER_TERMS;

    float x = cx;
    float y = cy;
    uint8_t rings = (ring_count > CPET_BOOT_EPICYCLE_DRAW_MAX)
                        ? CPET_BOOT_EPICYCLE_DRAW_MAX
                        : ring_count;
    if (rings > active_terms) rings = active_terms;

    if (out_arm_pts) {
        out_arm_pts[0].x = (lv_coord_t)lroundf(x);
        out_arm_pts[0].y = (lv_coord_t)lroundf(y);
    }

    for (uint8_t i = 0; i < active_terms; i++) {
        float freq  = (float)g_cpet_logo_fourier[i].freq;
        float gain  = (i + 1u == active_terms) ? clampf(newest_gain, 0.0f, 1.0f) : 1.0f;
        float amp   = g_cpet_logo_fourier[i].amp * scale * gain;
        float phase = g_cpet_logo_fourier[i].phase;
        float ang   = freq * theta + phase;

        if (i < rings) {
            if (out_ring_cx) out_ring_cx[i] = x;
            if (out_ring_cy) out_ring_cy[i] = y;
            if (out_ring_r)  out_ring_r[i]  = amp;
        }

        x += amp * cosf(ang);
        y += amp * sinf(ang);

        if (out_arm_pts && i < rings) {
            out_arm_pts[i + 1u].x = (lv_coord_t)lroundf(x);
            out_arm_pts[i + 1u].y = (lv_coord_t)lroundf(y);
        }
    }

    if (out_x) *out_x = x;
    if (out_y) *out_y = y;
}

static void on_pref_card_click(lv_event_t *e)
{
    cpet_boot_anim_t *anim = (cpet_boot_anim_t *)lv_event_get_user_data(e);
    if (!anim) return;
    anim->pref = (anim->pref == CPET_BOOT_PREF_FIRST_ONLY)
                     ? CPET_BOOT_PREF_ALWAYS_ANIM
                     : CPET_BOOT_PREF_FIRST_ONLY;
    if (anim->pref_pill_lbl) {
        lv_label_set_text(anim->pref_pill_lbl,
                          (anim->pref == CPET_BOOT_PREF_FIRST_ONLY) ? "First Only" : "Always Anim");
    }
    if (anim->cbs.on_pref_changed) {
        anim->cbs.on_pref_changed(anim->pref, anim->cbs.user_data);
    }
}

static void on_start_btn_click(lv_event_t *e)
{
    cpet_boot_anim_t *anim = (cpet_boot_anim_t *)lv_event_get_user_data(e);
    if (!anim) return;
    anim->finished = true;
    anim->phase = CPET_BOOT_PHASE_DONE;
    if (anim->timer) {
        lv_timer_del(anim->timer);
        anim->timer = NULL;
    }
    if (anim->cbs.on_complete) {
        anim->cbs.on_complete(anim->mode, anim->pref, anim->cbs.user_data);
    }
}

static void build_act1_terminal(cpet_boot_anim_t *anim)
{
    /* Compact 15-line kernel log strictly inside R=112px safe box: x=44..366, y=70..426 */
    anim->term_box = lv_obj_create(anim->root);
    make_plain_container(anim->term_box);
    lv_obj_set_pos(anim->term_box, 44, 70);
    lv_obj_set_size(anim->term_box, 322, 356);

    for (uint8_t i = 0; i < CPET_BOOT_TERM_LINE_COUNT; i++) {
        lv_coord_t y = (lv_coord_t)(6 + i * 22);

        lv_obj_t *lbl = lv_label_create(anim->term_box);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex((i == 14u) ? COL_TEXT_PRI : COL_CYAN), 0);
        lv_label_set_text(lbl, s_term_rows[i].text);
        lv_obj_set_pos(lbl, 0, y);
        set_obj_hidden(lbl, true);
        anim->term_lines[i] = lbl;

        lv_obj_t *bdg = lv_label_create(anim->term_box);
        lv_obj_set_style_text_font(bdg, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(bdg, lv_color_hex(s_term_rows[i].badge_col), 0);
        lv_label_set_text(bdg, s_term_rows[i].badge);
        lv_obj_set_pos(bdg, 266, y);
        set_obj_hidden(bdg, true);
        anim->term_badges[i] = bdg;
    }

    anim->term_cursor = lv_obj_create(anim->term_box);
    lv_obj_remove_style_all(anim->term_cursor);
    lv_obj_set_size(anim->term_cursor, 9, 3);
    lv_obj_set_style_bg_color(anim->term_cursor, lv_color_hex(COL_MINT), 0);
    lv_obj_set_style_bg_opa(anim->term_cursor, LV_OPA_COVER, 0);
    lv_obj_set_pos(anim->term_cursor, 2, 22);
}

static void build_act2_glitch(cpet_boot_anim_t *anim)
{
    for (uint8_t i = 0; i < CPET_BOOT_GLITCH_BARS; i++) {
        lv_obj_t *bar = lv_obj_create(anim->root);
        lv_obj_remove_style_all(bar);
        lv_obj_set_size(bar, 240, 8);
        lv_obj_set_style_bg_color(bar, lv_color_hex((i % 2u == 0u) ? COL_CYAN : COL_MAGENTA), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_70, 0);
        set_obj_hidden(bar, true);
        anim->glitch_bars[i] = bar;
    }
}

typedef struct {
    float   x;
    float   y;
    float   phase;
    uint8_t size;
} boot_star_t;

static const boot_star_t s_logo_stars[14] = {
    { -0.45f, -0.05f, 0.2f, 2u },
    { -0.25f, -0.42f, 1.1f, 2u },
    { -0.11f, -0.58f, 2.3f, 1u },
    { -0.72f, +0.44f, 0.8f, 2u },
    { -0.84f, +0.62f, 1.9f, 1u },
    { -0.30f, +0.18f, 2.8f, 1u },
    { +0.12f, -0.08f, 0.5f, 2u },
    { +0.42f, -0.28f, 1.7f, 2u },
    { +0.68f, -0.49f, 2.6f, 2u },
    { +0.89f, -0.68f, 0.9f, 2u },
    { +0.36f, +0.36f, 1.4f, 2u },
    { +0.52f, +0.60f, 2.2f, 1u },
    { +0.64f, +0.64f, 0.4f, 2u },
    { +0.16f, +0.58f, 1.8f, 2u },
};

static bool point_in_logo_polys(float px, float py, float cx, float cy, float sc)
{
    for (uint8_t p = 0; p < CPET_LOGO_FILL_PARTS; p++) {
        const cpet_logo_pt_t *poly = g_cpet_logo_fill_polys[p];
        uint16_t cnt = g_cpet_logo_fill_counts[p];
        bool inside = false;
        for (uint16_t i = 0, j = (uint16_t)(cnt - 1u); i < cnt; j = i++) {
            float xi = cx + poly[i].x * sc;
            float yi = cy + poly[i].y * sc;
            float xj = cx + poly[j].x * sc;
            float yj = cy + poly[j].y * sc;
            if (((yi > py) != (yj > py)) &&
                (px < (xj - xi) * (py - yi) / (yj - yi) + xi)) {
                inside = !inside;
            }
        }
        if (inside) return true;
    }
    return false;
}

static void fill_overlay_draw_cb(lv_event_t *e)
{
    cpet_boot_anim_t *anim = (cpet_boot_anim_t *)lv_event_get_user_data(e);
    if (!anim || anim->fill_opa <= 4 || anim->fill_p <= 0.005f) return;

    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!draw_ctx) return;

    const float cx = anim->fill_cx;
    const float cy = anim->fill_cy;
    const float sc = anim->fill_sc;

    float vx[CPET_LOGO_FILL_PARTS][CPET_LOGO_FILL_MAX_VERTS];
    float vy[CPET_LOGO_FILL_PARTS][CPET_LOGO_FILL_MAX_VERTS];
    float y_min_f = 1e6f;
    float y_max_f = -1e6f;

    for (uint8_t p = 0; p < CPET_LOGO_FILL_PARTS; p++) {
        const cpet_logo_pt_t *poly = g_cpet_logo_fill_polys[p];
        uint16_t cnt = g_cpet_logo_fill_counts[p];
        for (uint16_t i = 0; i < cnt; i++) {
            float sx = cx + poly[i].x * sc;
            float sy = cy + poly[i].y * sc;
            vx[p][i] = sx;
            vy[p][i] = sy;
            if (sy < y_min_f) y_min_f = sy;
            if (sy > y_max_f) y_max_f = sy;
        }
    }

    float span_h = y_max_f - y_min_f;
    if (span_h < 2.0f) return;
    float y_cut = y_max_f - span_h * clampf(anim->fill_p, 0.0f, 1.0f);

    int32_t y_start = (int32_t)ceilf(y_cut);
    int32_t y_end   = (int32_t)floorf(y_max_f);
    if (y_start < draw_ctx->clip_area->y1) y_start = draw_ctx->clip_area->y1;
    if (y_end > draw_ctx->clip_area->y2)   y_end   = draw_ctx->clip_area->y2;

    lv_draw_rect_dsc_t span_dsc;
    lv_draw_rect_dsc_init(&span_dsc);
    span_dsc.radius = 0;
    span_dsc.border_width = 0;
    span_dsc.bg_opa = anim->fill_opa;

    for (int32_t y = y_start; y <= y_end; y++) {
        float sy = (float)y + 0.5f;
        float t = clampf((y_max_f - sy) / span_h, 0.0f, 1.0f);
        uint8_t cr = (uint8_t)lroundf(lerpf(6.0f, 22.0f, t));
        uint8_t cg = (uint8_t)lroundf(lerpf(20.0f, 72.0f, t));
        uint8_t cb = (uint8_t)lroundf(lerpf(48.0f, 148.0f, t));
        span_dsc.bg_color = lv_color_make(cr, cg, cb);

        float x_hits[CPET_LOGO_FILL_PARTS * CPET_LOGO_FILL_MAX_VERTS];
        uint16_t n_hits = 0u;
        for (uint8_t p = 0; p < CPET_LOGO_FILL_PARTS; p++) {
            uint16_t cnt = g_cpet_logo_fill_counts[p];
            for (uint16_t i = 0, j = (uint16_t)(cnt - 1u); i < cnt; j = i++) {
                float yi = vy[p][i];
                float yj = vy[p][j];
                if ((yi <= sy && yj > sy) || (yj <= sy && yi > sy)) {
                    float ix = vx[p][i] + (sy - yi) * (vx[p][j] - vx[p][i]) / (yj - yi);
                    if (n_hits < (uint16_t)(sizeof(x_hits) / sizeof(x_hits[0]))) {
                        x_hits[n_hits++] = ix;
                    }
                }
            }
        }
        for (uint16_t a = 1u; a < n_hits; a++) {
            float key = x_hits[a];
            int32_t b = (int32_t)a - 1;
            while (b >= 0 && x_hits[b] > key) {
                x_hits[b + 1] = x_hits[b];
                b--;
            }
            x_hits[b + 1] = key;
        }
        for (uint16_t k = 0; (uint16_t)(k + 1u) < n_hits; k += 2u) {
            lv_coord_t x0 = (lv_coord_t)lroundf(x_hits[k]);
            lv_coord_t x1 = (lv_coord_t)lroundf(x_hits[k + 1u]);
            if (x1 >= x0) {
                lv_area_t area = { x0, (lv_coord_t)y, x1, (lv_coord_t)y };
                lv_draw_rect(draw_ctx, &span_dsc, &area);
            }
        }
    }

    /* Micro-stars twinkling inside filled starry deep-blue logo */
    lv_draw_rect_dsc_t star_dsc;
    lv_draw_rect_dsc_init(&star_dsc);
    star_dsc.radius = LV_RADIUS_CIRCLE;
    star_dsc.border_width = 0;
    for (uint8_t s = 0; s < (uint8_t)(sizeof(s_logo_stars) / sizeof(s_logo_stars[0])); s++) {
        float sx = cx + s_logo_stars[s].x * sc;
        float sy = cy + s_logo_stars[s].y * sc;
        if (sy < y_cut + 2.0f) continue;
        if (!point_in_logo_polys(sx, sy, cx, cy, sc)) continue;
        float tw = 0.55f + 0.45f * sinf(anim->star_phase + s_logo_stars[s].phase);
        star_dsc.bg_color = lv_color_hex((s % 3u == 0u) ? 0xE0F2FEu : 0x7DD3FCu);
        star_dsc.bg_opa = (lv_opa_t)(((uint32_t)anim->fill_opa * (uint32_t)opa_from_f(tw)) / 255u);
        lv_coord_t ix = (lv_coord_t)lroundf(sx);
        lv_coord_t iy = (lv_coord_t)lroundf(sy);
        lv_coord_t sz = (lv_coord_t)(s_logo_stars[s].size - 1u);
        lv_area_t sa = { ix, iy, (lv_coord_t)(ix + sz), (lv_coord_t)(iy + sz) };
        lv_draw_rect(draw_ctx, &star_dsc, &sa);
    }

    /* Ice-cyan glowing outline around the unified logo polygons */
    float glow_alpha = smoothstep01(anim->fill_p * 1.35f);
    lv_opa_t glow_opa = (lv_opa_t)(((uint32_t)anim->fill_opa * (uint32_t)opa_from_f(glow_alpha)) / 255u);
    if (glow_opa > 6) {
        lv_draw_line_dsc_t glow_dsc;
        lv_draw_line_dsc_init(&glow_dsc);
        glow_dsc.color = lv_color_hex(COL_CYAN);
        glow_dsc.width = 4;
        glow_dsc.opa = (lv_opa_t)((glow_opa * 105u) / 255u);
        glow_dsc.round_start = 1;
        glow_dsc.round_end = 1;

        lv_draw_line_dsc_t rim_dsc;
        lv_draw_line_dsc_init(&rim_dsc);
        rim_dsc.color = lv_color_hex(COL_CYAN_GLOW);
        rim_dsc.width = 2;
        rim_dsc.opa = glow_opa;
        rim_dsc.round_start = 1;
        rim_dsc.round_end = 1;

        for (uint8_t p = 0; p < CPET_LOGO_FILL_PARTS; p++) {
            uint16_t cnt = g_cpet_logo_fill_counts[p];
            for (uint16_t i = 0; i < cnt; i++) {
                uint16_t j = (uint16_t)((i + 1u) % cnt);
                lv_point_t p0 = { (lv_coord_t)lroundf(vx[p][i]), (lv_coord_t)lroundf(vy[p][i]) };
                lv_point_t p1 = { (lv_coord_t)lroundf(vx[p][j]), (lv_coord_t)lroundf(vy[p][j]) };
                lv_draw_line(draw_ctx, &glow_dsc, &p0, &p1);
                lv_draw_line(draw_ctx, &rim_dsc, &p0, &p1);
            }
        }
    }
}

static void build_act3_fourier(cpet_boot_anim_t *anim)
{
    lv_style_init(&anim->style_logo);
    lv_style_set_line_color(&anim->style_logo, lv_color_hex(COL_CYAN));
    lv_style_set_line_width(&anim->style_logo, 3);
    lv_style_set_line_rounded(&anim->style_logo, true);
    lv_style_set_line_opa(&anim->style_logo, LV_OPA_COVER);

    lv_style_init(&anim->style_arm);
    lv_style_set_line_color(&anim->style_arm, lv_color_hex(0x7DD3FC));
    lv_style_set_line_width(&anim->style_arm, 1);
    lv_style_set_line_opa(&anim->style_arm, LV_OPA_70);

    for (uint8_t i = 0; i < CPET_BOOT_EPICYCLE_DRAW_MAX; i++) {
        lv_obj_t *ring = lv_obj_create(anim->root);
        lv_obj_remove_style_all(ring);
        lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(ring, 1, 0);
        lv_obj_set_style_border_color(ring, lv_color_hex(COL_CYAN_RING), 0);
        lv_obj_set_style_border_opa(ring, LV_OPA_60, 0);
        lv_obj_clear_flag(ring, LV_OBJ_FLAG_SCROLLABLE);
        set_obj_hidden(ring, true);
        anim->epicycle_rings[i] = ring;
    }

    anim->epicycle_arm = lv_line_create(anim->root);
    lv_obj_add_style(anim->epicycle_arm, &anim->style_arm, 0);
    set_obj_hidden(anim->epicycle_arm, true);

    anim->fill_overlay = lv_obj_create(anim->root);
    lv_obj_remove_style_all(anim->fill_overlay);
    lv_obj_set_size(anim->fill_overlay, CPET_BOOT_SCREEN_W, CPET_BOOT_SCREEN_H);
    lv_obj_set_pos(anim->fill_overlay, 0, 0);
    lv_obj_set_style_bg_opa(anim->fill_overlay, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(anim->fill_overlay, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(anim->fill_overlay, fill_overlay_draw_cb, LV_EVENT_DRAW_MAIN, anim);
    set_obj_hidden(anim->fill_overlay, true);

    anim->logo_trail = lv_line_create(anim->root);
    lv_obj_add_style(anim->logo_trail, &anim->style_logo, 0);
    set_obj_hidden(anim->logo_trail, true);

    anim->harmonic_lbl = lv_label_create(anim->root);
    lv_obj_set_style_text_font(anim->harmonic_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(anim->harmonic_lbl, lv_color_hex(COL_MINT), 0);
    lv_label_set_text(anim->harmonic_lbl, "DFT EPICYCLES: 72 / 72");
    lv_obj_align(anim->harmonic_lbl, LV_ALIGN_TOP_MID, 0, 52);
    set_obj_hidden(anim->harmonic_lbl, true);

    anim->pen_halo = lv_obj_create(anim->root);
    lv_obj_remove_style_all(anim->pen_halo);
    lv_obj_set_size(anim->pen_halo, 14, 14);
    lv_obj_set_style_radius(anim->pen_halo, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(anim->pen_halo, lv_color_hex(COL_CYAN), 0);
    lv_obj_set_style_bg_opa(anim->pen_halo, LV_OPA_50, 0);
    set_obj_hidden(anim->pen_halo, true);

    anim->pen_core = lv_obj_create(anim->root);
    lv_obj_remove_style_all(anim->pen_core);
    lv_obj_set_size(anim->pen_core, 6, 6);
    lv_obj_set_style_radius(anim->pen_core, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(anim->pen_core, lv_color_hex(COL_CYAN_GLOW), 0);
    lv_obj_set_style_bg_opa(anim->pen_core, LV_OPA_COVER, 0);
    set_obj_hidden(anim->pen_core, true);
}

static void build_act4_credits(cpet_boot_anim_t *anim)
{
    anim->brand_lbl = lv_label_create(anim->root);
    lv_obj_set_style_text_font(anim->brand_lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(anim->brand_lbl, lv_color_hex(COL_TEXT_PRI), 0);
    lv_obj_set_style_text_letter_space(anim->brand_lbl, 3, 0);
    lv_label_set_text(anim->brand_lbl, anim->staff.brand_title ? anim->staff.brand_title : "ASCENT DYNAMICS");
    lv_obj_align(anim->brand_lbl, LV_ALIGN_TOP_MID, 0, 294);
    set_obj_hidden(anim->brand_lbl, true);

    anim->brand_div = lv_obj_create(anim->root);
    lv_obj_remove_style_all(anim->brand_div);
    lv_obj_set_size(anim->brand_div, 180, 2);
    lv_obj_set_style_bg_color(anim->brand_div, lv_color_hex(COL_CYAN), 0);
    lv_obj_set_style_bg_opa(anim->brand_div, LV_OPA_80, 0);
    lv_obj_align(anim->brand_div, LV_ALIGN_TOP_MID, 0, 326);
    set_obj_hidden(anim->brand_div, true);

    uint8_t n = anim->staff.line_count;
    if (n > CPET_BOOT_STAFF_MAX_LINES) n = CPET_BOOT_STAFF_MAX_LINES;
    for (uint8_t i = 0; i < n; i++) {
        lv_obj_t *lbl = lv_label_create(anim->root);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex((i == 0u) ? COL_CYAN : COL_TEXT_SEC), 0);
        lv_label_set_text(lbl, anim->staff.lines[i] ? anim->staff.lines[i] : "");
        lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, (lv_coord_t)(340 + i * 21));
        set_obj_hidden(lbl, true);
        anim->staff_lbls[i] = lbl;
    }
}

static lv_obj_t *create_setup_card(lv_obj_t *parent, lv_coord_t y, uint32_t accent,
                                   const char *title, const char *sub,
                                   lv_obj_t **out_pill_lbl)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_remove_style_all(card);
    lv_obj_set_pos(card, 26, y);
    lv_obj_set_size(card, 358, 72);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(COL_BORDER), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *dot = lv_obj_create(card);
    lv_obj_remove_style_all(dot);
    lv_obj_set_pos(dot, 14, 18);
    lv_obj_set_size(dot, 36, 36);
    lv_obj_set_style_radius(dot, 12, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(accent), 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_20, 0);
    lv_obj_set_style_border_color(dot, lv_color_hex(accent), 0);
    lv_obj_set_style_border_width(dot, 1, 0);

    lv_obj_t *lt = lv_label_create(card);
    lv_obj_set_style_text_font(lt, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lt, lv_color_hex(COL_TEXT_PRI), 0);
    lv_label_set_text(lt, title);
    lv_obj_set_pos(lt, 62, 13);

    lv_obj_t *ls = lv_label_create(card);
    lv_obj_set_style_text_font(ls, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(ls, lv_color_hex(COL_TEXT_SEC), 0);
    lv_label_set_text(ls, sub);
    lv_obj_set_pos(ls, 62, 39);

    if (out_pill_lbl) {
        lv_obj_t *pill = lv_obj_create(card);
        lv_obj_remove_style_all(pill);
        lv_obj_set_pos(pill, 248, 22);
        lv_obj_set_size(pill, 96, 28);
        lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(pill, lv_color_hex(accent), 0);
        lv_obj_set_style_bg_opa(pill, LV_OPA_20, 0);
        lv_obj_set_style_border_color(pill, lv_color_hex(accent), 0);
        lv_obj_set_style_border_width(pill, 1, 0);

        lv_obj_t *pl = lv_label_create(pill);
        lv_obj_set_style_text_font(pl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(pl, lv_color_hex(accent), 0);
        lv_obj_center(pl);
        *out_pill_lbl = pl;
    }
    return card;
}

static void build_act5_target_and_mochi_cat(cpet_boot_anim_t *anim)
{
    anim->target_panel = lv_obj_create(anim->root);
    make_plain_container(anim->target_panel);
    lv_obj_set_size(anim->target_panel, CPET_BOOT_SCREEN_W, CPET_BOOT_SCREEN_H);
    lv_obj_set_pos(anim->target_panel, CPET_BOOT_SCREEN_W, 0);
    lv_obj_set_style_bg_color(anim->target_panel, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(anim->target_panel, LV_OPA_COVER, 0);
    set_obj_hidden(anim->target_panel, true);

    if (anim->mode == CPET_BOOT_MODE_FIRST_SETUP) {
        lv_obj_t *hdr = lv_label_create(anim->target_panel);
        lv_obj_set_style_text_font(hdr, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(hdr, lv_color_hex(COL_TEXT_PRI), 0);
        lv_label_set_text(hdr, "CyberPet First Setup");
        lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 26);

        lv_obj_t *sub = lv_label_create(anim->target_panel);
        lv_obj_set_style_text_font(sub, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(sub, lv_color_hex(COL_CYAN), 0);
        lv_label_set_text(sub, "Quick Onboarding | 4 Steps");
        lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 52);

        create_setup_card(anim->target_panel, 82,  COL_CYAN,
                          "1. Wi-Fi Provisioning", "AP: CyberPet-Setup", NULL);
        create_setup_card(anim->target_panel, 162, COL_PURPLE,
                          "2. AI API Key", "Portal -> S3 HSPI Sync", NULL);
        create_setup_card(anim->target_panel, 242, COL_MINT,
                          "3. Bluetooth Headset", "PICO A2DP Audio Link", NULL);

        lv_obj_t *c4 = create_setup_card(anim->target_panel, 322, COL_AMBER,
                                         "4. Boot Animation", "Replay on power-up",
                                         &anim->pref_pill_lbl);
        lv_obj_add_flag(c4, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(c4, on_pref_card_click, LV_EVENT_CLICKED, anim);
        if (anim->pref_pill_lbl) {
            lv_label_set_text(anim->pref_pill_lbl,
                              (anim->pref == CPET_BOOT_PREF_FIRST_ONLY) ? "First Only" : "Always Anim");
        }

        lv_obj_t *btn = lv_obj_create(anim->target_panel);
        lv_obj_remove_style_all(btn);
        lv_obj_set_pos(btn, 85, 416);
        lv_obj_set_size(btn, 240, 48);
        lv_obj_set_style_radius(btn, 16, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(COL_CYAN), 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(btn, on_start_btn_click, LV_EVENT_CLICKED, anim);

        lv_obj_t *bl = lv_label_create(btn);
        lv_obj_set_style_text_font(bl, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(bl, lv_color_hex(COL_BLACK), 0);
        lv_label_set_text(bl, "Enter CyberPet OS");
        lv_obj_center(bl);
    } else {
        lv_obj_t *tm = lv_label_create(anim->target_panel);
        lv_obj_set_style_text_font(tm, &lv_font_montserrat_48, 0);
        lv_obj_set_style_text_color(tm, lv_color_hex(COL_TEXT_PRI), 0);
        lv_label_set_text(tm, "17:30");
        lv_obj_align(tm, LV_ALIGN_CENTER, 0, -76);

        lv_obj_t *dt = lv_label_create(anim->target_panel);
        lv_obj_set_style_text_font(dt, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(dt, lv_color_hex(COL_TEXT_SEC), 0);
        lv_label_set_text(dt, "Dec 06 | Sunday");
        lv_obj_align(dt, LV_ALIGN_CENTER, 0, -24);

        lv_obj_t *hint = lv_label_create(anim->target_panel);
        lv_obj_set_style_text_font(hint, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(hint, lv_color_hex(COL_CYAN), 0);
        lv_label_set_text(hint, "Swipe Up or Press Key to Unlock");
        lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -56);
    }

    /* Card-C Mochi Sprout Cat (Midnight-Black Line-Art Edition) */
    lv_style_init(&anim->style_cat_white);
    lv_style_set_line_color(&anim->style_cat_white, lv_color_hex(COL_CAT_WHITE));
    lv_style_set_line_width(&anim->style_cat_white, 3);
    lv_style_set_line_rounded(&anim->style_cat_white, true);

    lv_style_init(&anim->style_cat_cyan);
    lv_style_set_line_color(&anim->style_cat_cyan, lv_color_hex(COL_SPROUT));
    lv_style_set_line_width(&anim->style_cat_cyan, 2);
    lv_style_set_line_rounded(&anim->style_cat_cyan, true);

    anim->cat_layer = lv_obj_create(anim->root);
    make_plain_container(anim->cat_layer);
    lv_obj_set_size(anim->cat_layer, CPET_BOOT_SCREEN_W, CPET_BOOT_SCREEN_H);
    set_obj_hidden(anim->cat_layer, true);

    anim->cat_line_body     = lv_line_create(anim->cat_layer);
    anim->cat_line_ear_l    = lv_line_create(anim->cat_layer);
    anim->cat_line_ear_r    = lv_line_create(anim->cat_layer);
    anim->cat_line_paw_l    = lv_line_create(anim->cat_layer);
    anim->cat_line_paw_r    = lv_line_create(anim->cat_layer);
    anim->cat_line_eye_l    = lv_line_create(anim->cat_layer);
    anim->cat_line_eye_r    = lv_line_create(anim->cat_layer);
    anim->cat_line_mouth    = lv_line_create(anim->cat_layer);

    lv_obj_add_style(anim->cat_line_body,     &anim->style_cat_white, 0);
    lv_obj_add_style(anim->cat_line_ear_l,    &anim->style_cat_cyan, 0);
    lv_obj_add_style(anim->cat_line_ear_r,    &anim->style_cat_cyan, 0);
    lv_obj_add_style(anim->cat_line_paw_l,    &anim->style_cat_white, 0);
    lv_obj_add_style(anim->cat_line_paw_r,    &anim->style_cat_white, 0);
    lv_obj_add_style(anim->cat_line_eye_l,    &anim->style_cat_white, 0);
    lv_obj_add_style(anim->cat_line_eye_r,    &anim->style_cat_white, 0);
    lv_obj_add_style(anim->cat_line_mouth,    &anim->style_cat_white, 0);

    anim->cat_blush_l = lv_obj_create(anim->cat_layer);
    lv_obj_remove_style_all(anim->cat_blush_l);
    lv_obj_set_style_radius(anim->cat_blush_l, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(anim->cat_blush_l, lv_color_hex(COL_CORAL), 0);
    lv_obj_set_style_bg_opa(anim->cat_blush_l, LV_OPA_90, 0);

    anim->cat_blush_r = lv_obj_create(anim->cat_layer);
    lv_obj_remove_style_all(anim->cat_blush_r);
    lv_obj_set_style_radius(anim->cat_blush_r, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(anim->cat_blush_r, lv_color_hex(COL_CORAL), 0);
    lv_obj_set_style_bg_opa(anim->cat_blush_r, LV_OPA_90, 0);

    anim->cat_sweat = lv_obj_create(anim->cat_layer);
    lv_obj_remove_style_all(anim->cat_sweat);
    lv_obj_set_style_radius(anim->cat_sweat, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(anim->cat_sweat, lv_color_hex(COL_CYAN), 0);
    lv_obj_set_style_bg_opa(anim->cat_sweat, LV_OPA_COVER, 0);
}

static lv_point_t cat_pt(float cx, float cy, float sc, boot_vec2_t v)
{
    lv_point_t p = {
        (lv_coord_t)lroundf(cx + v.x * sc),
        (lv_coord_t)lroundf(cy + v.y * sc)
    };
    return p;
}

static void update_mochi_cat(cpet_boot_anim_t *anim, float cx, float cy, float sc,
                             float tilt_deg, float sprout_bend_deg,
                             float paw_reach, bool straining, bool happy_eyes)
{
    const boot_vec2_t piv = { 0.0f, 16.0f };
    /* Symmetric wide mochi loaf cat centered at x=0 + left loaf tail */
    static const boot_vec2_t body_raw[34] = {
        {-44, 24}, {-48, 10}, {-44, -4}, {-40, -16},
        {-41, -34}, {-35, -45}, {-22, -37}, {-11, -32},
        {0, -33}, {11, -32}, {22, -37}, {35, -45},
        {41, -34}, {40, -16}, {44, -4}, {48, 10},
        {44, 24}, {32, 28}, {14, 28}, {0, 28},
        {-14, 28}, {-32, 28}, {-44, 24}, {-56, 20},
        {-61, 11}, {-55, 3}, {-46, 8}, {-44, 18},
        {-44, 24}, {-44, 24}, {-44, 24}, {-44, 24}, {-44, 24}, {-44, 24}
    };
    for (int i = 0; i < 29; i++) {
        anim->cat_pts_body[i] = cat_pt(cx, cy, sc, vec_rot(body_raw[i], piv, tilt_deg));
    }
    lv_line_set_points(anim->cat_line_body, anim->cat_pts_body, 29);

    /* Symmetric ice-cyan inner ears */
    static const boot_vec2_t ear_l[4] = { {-35, -19}, {-34, -38}, {-23, -31}, {-35, -19} };
    static const boot_vec2_t ear_r[4] = { { 23, -31}, { 34, -38}, { 35, -19}, { 23, -31} };
    for (int i = 0; i < 4; i++) {
        anim->cat_pts_ear_l[i] = cat_pt(cx, cy, sc, vec_rot(ear_l[i], piv, tilt_deg));
        anim->cat_pts_ear_r[i] = cat_pt(cx, cy, sc, vec_rot(ear_r[i], piv, tilt_deg));
    }
    lv_line_set_points(anim->cat_line_ear_l, anim->cat_pts_ear_l, 4);
    lv_line_set_points(anim->cat_line_ear_r, anim->cat_pts_ear_r, 4);
    (void)sprout_bend_deg; /* 头顶保持干干净净圆润团子轮廓，不再绘制双叶小草芽 */

    /* Paws: right paw reaches backward (+x) to grip the heavy incoming UI card */
    boot_vec2_t lp = vec_rot((boot_vec2_t){ -10.0f, 22.0f }, piv, tilt_deg);
    anim->cat_pts_paw_l[0] = cat_pt(cx, cy, sc, (boot_vec2_t){ lp.x - 6.0f, lp.y });
    anim->cat_pts_paw_l[1] = cat_pt(cx, cy, sc, (boot_vec2_t){ lp.x - 8.0f, lp.y + 8.0f });
    anim->cat_pts_paw_l[2] = cat_pt(cx, cy, sc, (boot_vec2_t){ lp.x + 4.0f, lp.y + 8.0f });
    anim->cat_pts_paw_l[3] = cat_pt(cx, cy, sc, (boot_vec2_t){ lp.x + 6.0f, lp.y });
    lv_line_set_points(anim->cat_line_paw_l, anim->cat_pts_paw_l, 4);

    boot_vec2_t rp_sh = vec_rot((boot_vec2_t){ 36.0f, 10.0f }, piv, tilt_deg);
    boot_vec2_t rp_tp = { rp_sh.x + lerpf(6.0f, 34.0f, paw_reach), rp_sh.y - lerpf(0.0f, 6.0f, paw_reach) };
    anim->cat_pts_paw_r[0] = cat_pt(cx, cy, sc, (boot_vec2_t){ rp_sh.x, rp_sh.y - 4.0f });
    anim->cat_pts_paw_r[1] = cat_pt(cx, cy, sc, (boot_vec2_t){ rp_tp.x, rp_tp.y - 4.0f });
    anim->cat_pts_paw_r[2] = cat_pt(cx, cy, sc, (boot_vec2_t){ rp_tp.x + 5.0f, rp_tp.y });
    anim->cat_pts_paw_r[3] = cat_pt(cx, cy, sc, (boot_vec2_t){ rp_tp.x, rp_tp.y + 4.0f });
    anim->cat_pts_paw_r[4] = cat_pt(cx, cy, sc, (boot_vec2_t){ rp_sh.x, rp_sh.y + 4.0f });
    lv_line_set_points(anim->cat_line_paw_r, anim->cat_pts_paw_r, 5);

    /* Symmetric Eyes: > < straining, ^ ^ happy, or cute dot */
    if (straining) {
        static const boot_vec2_t el[3] = { {-20, -14}, {-12, -10}, {-20, -6} };
        static const boot_vec2_t er[3] = { { 20, -14}, { 12, -10}, { 20, -6} };
        for (int i = 0; i < 3; i++) {
            anim->cat_pts_eye_l[i] = cat_pt(cx, cy, sc, vec_rot(el[i], piv, tilt_deg));
            anim->cat_pts_eye_r[i] = cat_pt(cx, cy, sc, vec_rot(er[i], piv, tilt_deg));
        }
        lv_line_set_points(anim->cat_line_eye_l, anim->cat_pts_eye_l, 3);
        lv_line_set_points(anim->cat_line_eye_r, anim->cat_pts_eye_r, 3);
    } else if (happy_eyes) {
        static const boot_vec2_t el[3] = { {-21, -8}, {-16, -13}, {-11, -8} };
        static const boot_vec2_t er[3] = { { 11, -8}, { 16, -13}, { 21, -8} };
        for (int i = 0; i < 3; i++) {
            anim->cat_pts_eye_l[i] = cat_pt(cx, cy, sc, vec_rot(el[i], piv, tilt_deg));
            anim->cat_pts_eye_r[i] = cat_pt(cx, cy, sc, vec_rot(er[i], piv, tilt_deg));
        }
        lv_line_set_points(anim->cat_line_eye_l, anim->cat_pts_eye_l, 3);
        lv_line_set_points(anim->cat_line_eye_r, anim->cat_pts_eye_r, 3);
    } else {
        anim->cat_pts_eye_l[0] = cat_pt(cx, cy, sc, vec_rot((boot_vec2_t){-17, -10}, piv, tilt_deg));
        anim->cat_pts_eye_l[1] = cat_pt(cx, cy, sc, vec_rot((boot_vec2_t){-15, -10}, piv, tilt_deg));
        anim->cat_pts_eye_r[0] = cat_pt(cx, cy, sc, vec_rot((boot_vec2_t){ 15, -10}, piv, tilt_deg));
        anim->cat_pts_eye_r[1] = cat_pt(cx, cy, sc, vec_rot((boot_vec2_t){ 17, -10}, piv, tilt_deg));
        lv_line_set_points(anim->cat_line_eye_l, anim->cat_pts_eye_l, 2);
        lv_line_set_points(anim->cat_line_eye_r, anim->cat_pts_eye_r, 2);
    }

    /* Symmetric cute w mouth centered at x=0 */
    for (int i = 0; i < 9; i++) {
        float t = (float)i / 8.0f;
        float u = (t <= 0.5f) ? (t * 2.0f) : ((t - 0.5f) * 2.0f);
        float mx = -7.0f + 14.0f * t;
        float my = -5.0f + 3.8f * sinf(BOOT_PI * u);
        anim->cat_pts_mouth[i] = cat_pt(cx, cy, sc, vec_rot((boot_vec2_t){ mx, my }, piv, tilt_deg));
    }
    lv_line_set_points(anim->cat_line_mouth, anim->cat_pts_mouth, 9);

    /* Symmetric coral cheek blushes + forehead sweat drop */
    lv_coord_t bw = (lv_coord_t)lroundf(12.0f * sc);
    lv_coord_t bh = (lv_coord_t)lroundf(7.0f * sc);
    lv_point_t bl = cat_pt(cx, cy, sc, vec_rot((boot_vec2_t){ -24, -1 }, piv, tilt_deg));
    lv_point_t br = cat_pt(cx, cy, sc, vec_rot((boot_vec2_t){  24, -1 }, piv, tilt_deg));
    if (bw != anim->cat_last_blush_w || bh != anim->cat_last_blush_h) {
        lv_obj_set_size(anim->cat_blush_l, bw, bh);
        lv_obj_set_size(anim->cat_blush_r, bw, bh);
        anim->cat_last_blush_w = bw;
        anim->cat_last_blush_h = bh;
    }
    lv_obj_set_pos(anim->cat_blush_l, bl.x - bw / 2, bl.y - bh / 2);
    lv_obj_set_pos(anim->cat_blush_r, br.x - bw / 2, br.y - bh / 2);

    set_obj_hidden(anim->cat_sweat, !straining);
    if (straining) {
        lv_point_t sw = cat_pt(cx, cy, sc, vec_rot((boot_vec2_t){ -30, -22 }, piv, tilt_deg));
        lv_coord_t sd = (lv_coord_t)lroundf(7.0f * sc);
        if (sd != anim->cat_last_sweat_d) {
            lv_obj_set_size(anim->cat_sweat, sd, sd + 2);
            anim->cat_last_sweat_d = sd;
        }
        lv_obj_set_pos(anim->cat_sweat, sw.x, sw.y);
    }
}

static void hide_all_acts(cpet_boot_anim_t *anim)
{
    set_obj_hidden(anim->term_box, true);
    for (uint8_t i = 0; i < CPET_BOOT_GLITCH_BARS; i++) set_obj_hidden(anim->glitch_bars[i], true);
    for (uint8_t i = 0; i < CPET_BOOT_EPICYCLE_DRAW_MAX; i++) set_obj_hidden(anim->epicycle_rings[i], true);
    set_obj_hidden(anim->epicycle_arm, true);
    set_obj_hidden(anim->fill_overlay, true);
    set_obj_hidden(anim->logo_trail, true);
    set_obj_hidden(anim->harmonic_lbl, true);
    set_obj_hidden(anim->pen_halo, true);
    set_obj_hidden(anim->pen_core, true);
    set_obj_hidden(anim->brand_lbl, true);
    set_obj_hidden(anim->brand_div, true);
    for (uint8_t i = 0; i < CPET_BOOT_STAFF_MAX_LINES; i++) set_obj_hidden(anim->staff_lbls[i], true);
    set_obj_hidden(anim->target_panel, true);
    set_obj_hidden(anim->cat_layer, true);
}

static void switch_act_group(cpet_boot_anim_t *anim, int8_t new_group)
{
    if (anim->last_act_group == new_group) {
        return;
    }
    if (anim->last_act_group < 0 || new_group < anim->last_act_group) {
        hide_all_acts(anim);
    } else {
        switch (anim->last_act_group) {
            case 1: /* Leaving Act 1 Terminal */
                set_obj_hidden(anim->term_box, true);
                break;
            case 2: /* Leaving Act 2 Glitch */
                set_obj_hidden(anim->term_box, true);
                for (uint8_t i = 0; i < CPET_BOOT_GLITCH_BARS; i++) {
                    set_obj_hidden(anim->glitch_bars[i], true);
                }
                break;
            case 3: /* Leaving Act 3A/3B Fourier Epicycles (keep logo_trail for crossfade) */
                for (uint8_t i = 0; i < CPET_BOOT_EPICYCLE_DRAW_MAX; i++) {
                    set_obj_hidden(anim->epicycle_rings[i], true);
                }
                set_obj_hidden(anim->epicycle_arm, true);
                set_obj_hidden(anim->pen_halo, true);
                set_obj_hidden(anim->pen_core, true);
                set_obj_hidden(anim->harmonic_lbl, true);
                break;
            case 4: /* Leaving Act 3C Fill / Act 4 Credits */
                set_obj_hidden(anim->logo_trail, true);
                break;
            default:
                break;
        }
    }
    anim->last_act_group = new_group;
}

static bool opa_changed(lv_opa_t prev, lv_opa_t next)
{
    if (prev == next) return false;
    if (next == LV_OPA_TRANSP || next == LV_OPA_COVER) return true;
    int diff = (int)next - (int)prev;
    if (diff < 0) diff = -diff;
    return diff >= 4;
}

static void ensure_fourier_trace(cpet_boot_anim_t *anim,
                                 float cx, float cy, float sc,
                                 uint8_t active_k, uint16_t n_pts, bool closed)
{
    const bool same_geom = anim->trace_cache_valid &&
                           fabsf(cx - anim->trace_cached_cx) < 0.01f &&
                           fabsf(cy - anim->trace_cached_cy) < 0.01f &&
                           fabsf(sc - anim->trace_cached_sc) < 0.01f;
    if (!same_geom) {
        anim->trace_cached_n    = 0u;
        anim->trail_drawn_n     = 0u;
        anim->trace_cached_cx   = cx;
        anim->trace_cached_cy   = cy;
        anim->trace_cached_sc   = sc;
        anim->trace_cache_valid = true;
    }

    if (n_pts > anim->trace_cached_n) {
        const float denom = (float)(CPET_BOOT_TRAIL_MAX_PTS - 2u);
        for (uint16_t k = anim->trace_cached_n; k < n_pts; k++) {
            float th = BOOT_TWO_PI * ((float)k / denom);
            float px, py;
            cpet_boot_eval_fourier_k(th, cx, cy, sc, active_k, 1.0f,
                                     &px, &py, NULL, NULL, NULL, NULL, 0u);
            anim->trace_pts[k].x = (lv_coord_t)lroundf(px);
            anim->trace_pts[k].y = (lv_coord_t)lroundf(py);
        }
        anim->trace_cached_n = n_pts;
    }

    uint16_t draw_n = n_pts;
    if (closed) {
        anim->trace_pts[draw_n] = anim->trace_pts[0];
        draw_n++;
    }

    if (draw_n != anim->trail_drawn_n || !same_geom) {
        lv_line_set_points(anim->logo_trail, anim->trace_pts, draw_n);
        anim->trail_drawn_n = draw_n;
    }
}

/* Compute heavy 3-stage pull curve for Act 5 (T_CAT_PULL_START ~ T_CAT_PULL_END) */
static void compute_heavy_pull(uint32_t ms, float *out_panel_x, float *out_tilt,
                               float *out_sprout_bend, bool *out_straining)
{
    float u = clampf((float)(ms - T_CAT_PULL_START) / (float)(T_CAT_PULL_END - T_CAT_PULL_START), 0.0f, 1.0f);
    float px;
    float tilt = -6.0f;
    float sp_bend = -8.0f;
    bool strain = true;

    if (u < 0.34f) {
        /* Pull 1 + exhausted micro-rebound */
        float s = u / 0.34f;
        if (s < 0.72f) {
            float p = ease_out_cubic(s / 0.72f);
            px = lerpf(392.0f, 252.0f, p);
            tilt = lerpf(-4.0f, -15.0f, p);
            sp_bend = -14.0f * sinf(p * BOOT_PI);
        } else {
            float r = smoothstep01((s - 0.72f) / 0.28f);
            px = lerpf(252.0f, 268.0f, r);
            tilt = lerpf(-15.0f, -5.0f, r);
            sp_bend = 6.0f * r;
            strain = false;
        }
    } else if (u < 0.68f) {
        /* Pull 2 + micro-rebound */
        float s = (u - 0.34f) / 0.34f;
        if (s < 0.74f) {
            float p = ease_out_cubic(s / 0.74f);
            px = lerpf(268.0f, 120.0f, p);
            tilt = lerpf(-5.0f, -17.0f, p);
            sp_bend = -16.0f * sinf(p * BOOT_PI);
        } else {
            float r = smoothstep01((s - 0.74f) / 0.26f);
            px = lerpf(120.0f, 134.0f, r);
            tilt = lerpf(-17.0f, -6.0f, r);
            sp_bend = 7.0f * r;
            strain = false;
        }
    } else {
        /* Pull 3: final mighty yank to 0 */
        float s = (u - 0.68f) / 0.32f;
        float p = ease_out_cubic(s);
        px = lerpf(134.0f, 0.0f, p);
        tilt = lerpf(-6.0f, -18.0f, sinf(s * BOOT_PI));
        sp_bend = -18.0f * sinf(s * BOOT_PI);
    }

    *out_panel_x = px;
    *out_tilt = tilt;
    *out_sprout_bend = sp_bend;
    *out_straining = strain;
}

static void render_at_ms(cpet_boot_anim_t *anim, uint32_t ms)
{
    if (ms > T_TOTAL_END) ms = T_TOTAL_END;
    anim->elapsed_ms = ms;

    /* ── Act 1: Authentic BIOS/Kernel Cold-Boot Terminal (0.0s ~ 3.6s, non-uniform delays) ── */
    if (ms < T_TERM_END) {
        const bool entered = (anim->last_act_group != 1);
        switch_act_group(anim, 1);
        anim->phase = CPET_BOOT_PHASE_TERMINAL;
        set_obj_hidden(anim->term_box, false);
        if (entered) {
            lv_obj_set_pos(anim->term_box, 44, 70);
        }

        uint8_t vis = 1u;
        for (uint8_t i = 0; i < CPET_BOOT_TERM_LINE_COUNT; i++) {
            if (ms >= s_term_appear_ms[i]) {
                vis = (uint8_t)(i + 1u);
            }
        }
        const bool vis_changed = entered || (vis != anim->term_visible_lines);
        anim->term_visible_lines = vis;

        if (vis_changed) {
            for (uint8_t i = 0; i < CPET_BOOT_TERM_LINE_COUNT; i++) {
                bool show = (i < vis);
                set_obj_hidden(anim->term_lines[i], !show);
                set_obj_hidden(anim->term_badges[i], !show);
            }
        }

        const bool blink_on = ((ms / 260u) % 2u) == 0u;
        if (vis_changed || blink_on != anim->last_blink_on) {
            anim->last_blink_on = blink_on;
            set_obj_hidden(anim->term_cursor, !blink_on);
            lv_coord_t cy = (lv_coord_t)(6 + (vis < CPET_BOOT_TERM_LINE_COUNT ? vis : (CPET_BOOT_TERM_LINE_COUNT - 1u)) * 22 + 16);
            lv_obj_set_pos(anim->term_cursor, 2, cy);
        }
        return;
    }

    /* ── Act 2: Electronic Glitch Transition (3.6s ~ 4.2s) ── */
    if (ms < T_GLITCH_END) {
        switch_act_group(anim, 2);
        anim->phase = CPET_BOOT_PHASE_GLITCH;
        float u = (float)(ms - T_TERM_END) / (float)(T_GLITCH_END - T_TERM_END);

        if (u < 0.74f) {
            set_obj_hidden(anim->term_box, false);
            int jitter_x = ((ms / 40u) % 2u == 0u) ? 14 : -16;
            lv_obj_set_pos(anim->term_box, 44 + jitter_x, 70);
            for (uint8_t i = 0; i < CPET_BOOT_TERM_LINE_COUNT; i++) {
                set_obj_hidden(anim->term_lines[i], false);
                set_obj_hidden(anim->term_badges[i], (i % 3u == (ms / 45u) % 3u));
            }
            set_obj_hidden(anim->term_cursor, true);

            for (uint8_t b = 0; b < CPET_BOOT_GLITCH_BARS; b++) {
                set_obj_hidden(anim->glitch_bars[b], false);
                lv_coord_t bx = (lv_coord_t)(30 + ((b * 73u + ms / 3u) % 140u));
                lv_coord_t by = (lv_coord_t)(72 + ((b * 53u + ms / 5u) % 340u));
                lv_coord_t bw = (lv_coord_t)(90 + ((b * 41u) % 180u));
                lv_obj_set_pos(anim->glitch_bars[b], bx, by);
                lv_obj_set_size(anim->glitch_bars[b], bw, (b % 2u == 0u) ? 5 : 9);
            }
        } else {
            set_obj_hidden(anim->term_box, true);
            for (uint8_t b = 1; b < CPET_BOOT_GLITCH_BARS; b++) {
                set_obj_hidden(anim->glitch_bars[b], true);
            }
            float cu = (u - 0.74f) / 0.26f;
            set_obj_hidden(anim->glitch_bars[0], false);
            lv_coord_t w = (lv_coord_t)lroundf(lerpf(320.0f, 0.0f, cu));
            if (w < 2) w = 2;
            lv_obj_set_size(anim->glitch_bars[0], w, 3);
            lv_obj_set_pos(anim->glitch_bars[0], (CPET_BOOT_SCREEN_W - w) / 2, 250);
        }
        return;
    }

    if (ms >= T_CREDITS_END) {
        uint8_t act5_sub = 4u;
        if (ms < T_CAT_PULL_START)      act5_sub = 1u;
        else if (ms < T_CAT_PULL_END)   act5_sub = 2u;
        else if (ms < T_TOTAL_END)      act5_sub = 3u;

        /* 第五幕全屏拖拽 + 小猫图层同步节流至 ~30fps (>=32ms)，与 TE 满屏推屏节奏对齐，
         * 避免 16ms 连续整屏标脏导致 QSPI 过载与小猫图层撕裂。 */
        if (anim->last_act5_substage == act5_sub &&
            ms >= anim->last_act5_ms &&
            (ms - anim->last_act5_ms) < 32u) {
            return;
        }
        anim->last_act5_ms       = ms;
        anim->last_act5_substage = act5_sub;
    }

    /* ── Act 3, 4, 5 Logo Coordinates ── */
    float logo_cx = 205.0f;
    float logo_cy = 215.0f;
    float logo_sc = 112.0f;
    lv_opa_t logo_opa = LV_OPA_COVER;

    if (ms >= T_LOGO_HOLD_END && ms < T_CREDITS_END) {
        float glide = smoothstep01((float)(ms - T_LOGO_HOLD_END) / 450.0f);
        logo_cy = lerpf(215.0f, 172.0f, glide);
        logo_sc = lerpf(112.0f, 90.0f, glide);
    } else if (ms >= T_CREDITS_END) {
        float ex = smoothstep01((float)(ms - T_CREDITS_END) / 450.0f);
        logo_cx = lerpf(205.0f, 108.0f, ex);
        logo_cy = 172.0f;
        logo_sc = 90.0f;
        logo_opa = opa_from_f(1.0f - ex);
    }

    /* ── Act 3A: All 72-Term Epicycles Ready Immediately -> 1-Stroke Trace (4.2s ~ 7.3s) ── */
    const uint8_t active_k = CPET_LOGO_FOURIER_TERMS;
    float draw_p = 1.0f;
    float theta_pen = BOOT_TWO_PI;
    if (ms < T_FOURIER_DRAW_END) {
        float u = (float)(ms - T_GLITCH_END) / (float)(T_FOURIER_DRAW_END - T_GLITCH_END);
        draw_p = clampf(u, 0.008f, 1.0f);
        theta_pen = BOOT_TWO_PI * draw_p;
    }
    anim->active_harmonics = active_k;

    uint16_t n_pts = (uint16_t)lroundf(draw_p * (float)(CPET_BOOT_TRAIL_MAX_PTS - 2u));
    if (n_pts < 2u) n_pts = 2u;
    if (n_pts > CPET_BOOT_TRAIL_MAX_PTS - 2u) n_pts = CPET_BOOT_TRAIL_MAX_PTS - 2u;
    const bool trace_closed = (draw_p >= 0.999f);

    /* Smoothly hand off from Fourier trail to razor-sharp unified fill + ice-cyan glow */
    lv_opa_t trail_opa = logo_opa;
    if (ms >= T_FOURIER_FADE_END) {
        float fade_out = 1.0f - smoothstep01((float)(ms - T_FOURIER_FADE_END) / 450.0f);
        trail_opa = (lv_opa_t)(((uint32_t)logo_opa * (uint32_t)opa_from_f(fade_out)) / 255u);
    }

    if (trail_opa > 8) {
        ensure_fourier_trace(anim, logo_cx, logo_cy, logo_sc, active_k, n_pts, trace_closed);
        set_obj_hidden(anim->logo_trail, false);
        if (opa_changed(anim->trail_last_opa, trail_opa)) {
            lv_obj_set_style_line_opa(anim->logo_trail, trail_opa, 0);
            anim->trail_last_opa = trail_opa;
        }
    } else {
        set_obj_hidden(anim->logo_trail, true);
    }

    /* Act 3B Epicycles + Harmonics HUD (4.2s ~ 7.6s, all 72 terms ready at entry) */
    if (ms < T_FOURIER_FADE_END) {
        const bool entered = (anim->last_act_group != 3);
        switch_act_group(anim, 3);
        anim->phase = CPET_BOOT_PHASE_FOURIER;

        float ring_cx[CPET_BOOT_EPICYCLE_DRAW_MAX];
        float ring_cy[CPET_BOOT_EPICYCLE_DRAW_MAX];
        float ring_r[CPET_BOOT_EPICYCLE_DRAW_MAX];
        float pen_x = logo_cx, pen_y = logo_cy;

        cpet_boot_eval_fourier_k(theta_pen, logo_cx, logo_cy, logo_sc, active_k, 1.0f,
                                 &pen_x, &pen_y, anim->arm_pts,
                                 ring_cx, ring_cy, ring_r, CPET_BOOT_EPICYCLE_DRAW_MAX);

        lv_opa_t epi_opa = LV_OPA_COVER;
        if (ms < T_GLITCH_END + 160u) {
            float fin = (float)(ms - T_GLITCH_END) / 160.0f;
            epi_opa = opa_from_f(smoothstep01(fin));
        } else if (ms >= T_FOURIER_DRAW_END) {
            float fade = 1.0f - (float)(ms - T_FOURIER_DRAW_END) / (float)(T_FOURIER_FADE_END - T_FOURIER_DRAW_END);
            epi_opa = opa_from_f(fade);
        }

        if (epi_opa > 8) {
            const uint8_t show_rings = (BOOT_EPICYCLE_SHOW_LIMIT < CPET_BOOT_EPICYCLE_DRAW_MAX)
                                           ? BOOT_EPICYCLE_SHOW_LIMIT
                                           : CPET_BOOT_EPICYCLE_DRAW_MAX;
            const lv_opa_t ring_opa = (lv_opa_t)((epi_opa * 145u) / 255u);
            for (uint8_t r = 0; r < show_rings; r++) {
                lv_coord_t rad = (lv_coord_t)lroundf(ring_r[r]);
                if (rad < 3) {
                    set_obj_hidden(anim->epicycle_rings[r], true);
                    continue;
                }
                lv_coord_t rx = (lv_coord_t)lroundf(ring_cx[r]) - rad;
                lv_coord_t ry = (lv_coord_t)lroundf(ring_cy[r]) - rad;
                set_obj_hidden(anim->epicycle_rings[r], false);
                if (entered || rad != anim->ring_last_r[r]) {
                    lv_obj_set_size(anim->epicycle_rings[r], rad * 2, rad * 2);
                    anim->ring_last_r[r] = rad;
                }
                if (entered || rx != anim->ring_last_x[r] || ry != anim->ring_last_y[r]) {
                    lv_obj_set_pos(anim->epicycle_rings[r], rx, ry);
                    anim->ring_last_x[r] = rx;
                    anim->ring_last_y[r] = ry;
                }
                if (entered || opa_changed(anim->ring_last_opa[r], ring_opa)) {
                    lv_obj_set_style_border_opa(anim->epicycle_rings[r], ring_opa, 0);
                    anim->ring_last_opa[r] = ring_opa;
                }
            }
            for (uint8_t r = show_rings; r < CPET_BOOT_EPICYCLE_DRAW_MAX; r++) {
                set_obj_hidden(anim->epicycle_rings[r], true);
            }

            const lv_opa_t arm_opa = (lv_opa_t)((epi_opa * 195u) / 255u);
            set_obj_hidden(anim->epicycle_arm, false);
            if (entered || opa_changed(anim->arm_last_opa, arm_opa)) {
                lv_obj_set_style_line_opa(anim->epicycle_arm, arm_opa, 0);
                anim->arm_last_opa = arm_opa;
            }
            lv_line_set_points(anim->epicycle_arm, anim->arm_pts, (uint16_t)(CPET_BOOT_EPICYCLE_DRAW_MAX + 1u));

            set_obj_hidden(anim->pen_halo, false);
            set_obj_hidden(anim->pen_core, false);
            lv_obj_set_pos(anim->pen_halo, (lv_coord_t)lroundf(pen_x) - 7, (lv_coord_t)lroundf(pen_y) - 7);
            lv_obj_set_pos(anim->pen_core, (lv_coord_t)lroundf(pen_x) - 3, (lv_coord_t)lroundf(pen_y) - 3);
            if (entered || opa_changed(anim->epi_lbl_last_opa, epi_opa)) {
                lv_obj_set_style_bg_opa(anim->pen_halo, (lv_opa_t)((epi_opa * 140u) / 255u), 0);
                lv_obj_set_style_bg_opa(anim->pen_core, epi_opa, 0);
                set_obj_hidden(anim->harmonic_lbl, false);
                lv_obj_set_style_text_opa(anim->harmonic_lbl, epi_opa, 0);
                anim->epi_lbl_last_opa = epi_opa;
            }
        }
        return;
    }

    if (ms < T_CREDITS_END) {
        switch_act_group(anim, 4);
    } else {
        switch_act_group(anim, 5);
    }

    /* ── Act 3C: Unified Bottom-Up Starry Deep-Blue Gradient Fill + Micro-Stars + Ice-Cyan Glow (7.6s ~ 8.6s) ── */
    if (ms >= T_FOURIER_FADE_END && logo_opa > 8) {
        float fill_p = (ms < T_FILL_END)
                           ? smoothstep01((float)(ms - T_FOURIER_FADE_END) / (float)(T_FILL_END - T_FOURIER_FADE_END))
                           : 1.0f;
        const bool geom_changed = fabsf(anim->fill_cx - logo_cx) > 0.25f ||
                                  fabsf(anim->fill_cy - logo_cy) > 0.25f ||
                                  fabsf(anim->fill_sc - logo_sc) > 0.25f ||
                                  opa_changed(anim->fill_opa, logo_opa) ||
                                  fabsf(anim->fill_p - fill_p) > 0.005f;
        anim->fill_cx = logo_cx;
        anim->fill_cy = logo_cy;
        anim->fill_sc = logo_sc;
        anim->fill_p = fill_p;
        anim->fill_opa = logo_opa;
        anim->star_phase = (float)(ms - T_FOURIER_FADE_END) * 0.007f;

        /* Restrict dirty region of fill_overlay strictly to logo bbox (reduces SPI flush by ~73%) */
        lv_coord_t bx = (lv_coord_t)floorf(logo_cx - logo_sc) - 8;
        lv_coord_t by = (lv_coord_t)floorf(logo_cy - logo_sc) - 8;
        lv_coord_t bw = (lv_coord_t)ceilf(logo_sc * 2.0f) + 16;
        lv_coord_t bh = bw;
        if (bx < 0) { bw += bx; bx = 0; }
        if (by < 0) { bh += by; by = 0; }
        if (bx + bw > CPET_BOOT_SCREEN_W) bw = (lv_coord_t)(CPET_BOOT_SCREEN_W - bx);
        if (by + bh > CPET_BOOT_SCREEN_H) bh = (lv_coord_t)(CPET_BOOT_SCREEN_H - by);

        const bool was_hidden = lv_obj_has_flag(anim->fill_overlay, LV_OBJ_FLAG_HIDDEN);
        set_obj_hidden(anim->fill_overlay, false);
        if (was_hidden || geom_changed) {
            lv_obj_set_pos(anim->fill_overlay, bx, by);
            lv_obj_set_size(anim->fill_overlay, bw, bh);
            lv_obj_invalidate(anim->fill_overlay);
            anim->last_star_inv_ms = ms;
        } else if (ms - anim->last_star_inv_ms >= 64u) {
            lv_obj_invalidate(anim->fill_overlay);
            anim->last_star_inv_ms = ms;
        }
    } else {
        set_obj_hidden(anim->fill_overlay, true);
    }

    if (ms < T_LOGO_HOLD_END) {
        anim->phase = CPET_BOOT_PHASE_FOURIER;
        return;
    }

    /* ── Act 4: Ascent Dynamics + Configurable Staff (8.6s ~ 10.4s, fading in Act 5) ── */
    float cred_alpha = (ms < T_CREDITS_END)
                           ? smoothstep01((float)(ms - T_LOGO_HOLD_END - 80u) / 420.0f)
                           : (1.0f - smoothstep01((float)(ms - T_CREDITS_END) / 380.0f));
    if (cred_alpha > 0.03f) {
        lv_opa_t b_opa = opa_from_f(cred_alpha);
        set_obj_hidden(anim->brand_lbl, false);
        lv_obj_set_style_text_opa(anim->brand_lbl, b_opa, 0);

        float div_p = (ms < T_CREDITS_END)
                          ? smoothstep01((float)(ms - T_LOGO_HOLD_END - 160u) / 420.0f)
                          : 1.0f;
        lv_coord_t div_w = (lv_coord_t)lroundf(180.0f * div_p);
        if (div_w >= 4) {
            set_obj_hidden(anim->brand_div, false);
            lv_obj_set_size(anim->brand_div, div_w, 2);
            lv_obj_align(anim->brand_div, LV_ALIGN_TOP_MID, 0, 326);
            lv_obj_set_style_bg_opa(anim->brand_div, (lv_opa_t)((b_opa * 200u) / 255u), 0);
        }

        uint8_t n = anim->staff.line_count;
        if (n > CPET_BOOT_STAFF_MAX_LINES) n = CPET_BOOT_STAFF_MAX_LINES;
        for (uint8_t i = 0; i < n; i++) {
            float st_delay = 280.0f + (float)i * 110.0f;
            float st_a = (ms < T_CREDITS_END)
                             ? smoothstep01(((float)(ms - T_LOGO_HOLD_END) - st_delay) / 280.0f)
                             : cred_alpha;
            if (st_a > 0.03f && anim->staff_lbls[i]) {
                set_obj_hidden(anim->staff_lbls[i], false);
                lv_obj_set_style_text_opa(anim->staff_lbls[i], opa_from_f(st_a), 0);
            }
        }
    } else if (ms >= T_CREDITS_END) {
        set_obj_hidden(anim->brand_lbl, true);
        set_obj_hidden(anim->brand_div, true);
        for (uint8_t i = 0; i < CPET_BOOT_STAFF_MAX_LINES; i++) {
            set_obj_hidden(anim->staff_lbls[i], true);
        }
    }

    if (ms < T_CREDITS_END) {
        anim->phase = CPET_BOOT_PHASE_CREDITS;
        return;
    }

    /* ── Act 5: Mochi Sprout Cat Heavy 3-Stage Drag (10.4s ~ 13.6s) ── */
    anim->phase = (ms >= T_TOTAL_END) ? CPET_BOOT_PHASE_DONE : CPET_BOOT_PHASE_CAT_DRAG;

    if (ms < T_CAT_PULL_START) {
        /* 10.4s ~ 10.95s: Mochi cat leaps in & latches onto panel edge */
        float u = (float)(ms - T_CREDITS_END) / (float)(T_CAT_PULL_START - T_CREDITS_END);
        float e = smoothstep01(u);
        float arc = sinf(BOOT_PI * clampf(u, 0.0f, 1.0f)) * 42.0f;
        float cx = lerpf(445.0f, 342.0f, e);
        float cy = 414.0f - arc;
        set_obj_hidden(anim->cat_layer, false);
        update_mochi_cat(anim, cx, cy, 0.72f, lerpf(-8.0f, 4.0f, e), -6.0f * e, e, false, false);
    } else if (ms < T_CAT_PULL_END) {
        /* 10.95s ~ 12.85s: 3-stage heavy struggle pull（横向步进偶对齐，减少 CO5300 偶对齐抖动） */
        float panel_x, tilt, sp_bend;
        bool strain;
        compute_heavy_pull(ms, &panel_x, &tilt, &sp_bend, &strain);

        lv_coord_t px_i = (lv_coord_t)lroundf(panel_x);
        if (px_i > 0) px_i &= ~1;
        set_obj_hidden(anim->target_panel, false);
        if (px_i != anim->last_panel_x) {
            lv_obj_set_pos(anim->target_panel, px_i, 0);
            anim->last_panel_x = px_i;
        }

        set_obj_hidden(anim->cat_layer, false);
        float cat_x = (panel_x - 52.0f < 72.0f) ? 72.0f : (panel_x - 52.0f);
        update_mochi_cat(anim, cat_x, 408.0f, 0.80f, tilt, sp_bend, 1.0f, strain, false);
    } else {
        /* 12.85s ~ 13.6s: Page securely settled; cat gives happy ^ ^ & hops off */
        set_obj_hidden(anim->target_panel, false);
        if (anim->last_panel_x != 0) {
            lv_obj_set_pos(anim->target_panel, 0, 0);
            anim->last_panel_x = 0;
        }

        float u = clampf((float)(ms - T_CAT_PULL_END) / (float)(T_TOTAL_END - T_CAT_PULL_END), 0.0f, 1.0f);
        if (u < 0.85f) {
            float hop_u = u / 0.85f;
            float cx = lerpf(72.0f, -120.0f, smoothstep01(hop_u));
            float arc = sinf(BOOT_PI * hop_u) * 32.0f;
            set_obj_hidden(anim->cat_layer, false);
            update_mochi_cat(anim, cx, 408.0f - arc, 0.80f, 6.0f, 8.0f, 0.2f, false, true);
        } else {
            set_obj_hidden(anim->cat_layer, true);
        }
    }

    if (ms >= T_TOTAL_END && !anim->finished) {
        anim->finished = true;
        if (anim->timer) {
            lv_timer_del(anim->timer);
            anim->timer = NULL;
        }
        if (anim->cbs.on_complete) {
            anim->cbs.on_complete(anim->mode, anim->pref, anim->cbs.user_data);
        }
    }
}

static void on_anim_timer(lv_timer_t *t)
{
    cpet_boot_anim_t *anim = (cpet_boot_anim_t *)t->user_data;
    if (!anim || anim->finished) return;
    const uint32_t now_tick = lv_tick_get();
    const uint32_t elaps    = lv_tick_elaps(anim->last_tick_ms);
    anim->last_tick_ms      = now_tick;
    if (elaps == 0u) return;
    cpet_boot_anim_tick(anim, elaps);
}

void cpet_boot_anim_init(cpet_boot_anim_t *anim,
                         lv_obj_t *parent,
                         cpet_boot_mode_t mode,
                         cpet_boot_pref_t initial_pref,
                         const cpet_boot_staff_cfg_t *staff_cfg,
                         const cpet_boot_callbacks_t *callbacks,
                         bool auto_timer)
{
    if (!anim) return;
    memset(anim, 0, sizeof(*anim));
    anim->mode           = mode;
    anim->pref           = initial_pref;
    anim->last_act_group = -1;
    anim->last_panel_x   = -32768;
    if (staff_cfg) {
        anim->staff = *staff_cfg;
    } else {
        cpet_boot_staff_cfg_default(&anim->staff);
    }
    if (callbacks) {
        anim->cbs = *callbacks;
    }

    lv_obj_t *host = parent ? parent : lv_scr_act();
    anim->root = lv_obj_create(host);
    lv_obj_remove_style_all(anim->root);
    lv_obj_set_size(anim->root, CPET_BOOT_SCREEN_W, CPET_BOOT_SCREEN_H);
    lv_obj_set_style_bg_color(anim->root, lv_color_hex(COL_BLACK), 0);
    lv_obj_set_style_bg_opa(anim->root, LV_OPA_COVER, 0);
    lv_obj_clear_flag(anim->root, LV_OBJ_FLAG_SCROLLABLE);

    build_act1_terminal(anim);
    build_act2_glitch(anim);
    build_act3_fourier(anim);
    build_act4_credits(anim);
    build_act5_target_and_mochi_cat(anim);

    render_at_ms(anim, 0u);
    anim->last_tick_ms = lv_tick_get();

    if (auto_timer) {
        anim->timer = lv_timer_create(on_anim_timer, 16u, anim);
    }
}

void cpet_boot_anim_tick(cpet_boot_anim_t *anim, uint32_t delta_ms)
{
    if (!anim || anim->finished) return;
    uint32_t next = anim->elapsed_ms + delta_ms;
    if (next > T_TOTAL_END) next = T_TOTAL_END;
    render_at_ms(anim, next);
}

void cpet_boot_anim_set_time_ms(cpet_boot_anim_t *anim, uint32_t time_ms)
{
    if (!anim) return;
    anim->finished           = false;
    anim->last_act5_ms       = 0u;
    anim->last_act5_substage = 0u;
    anim->last_tick_ms       = lv_tick_get();
    render_at_ms(anim, time_ms);
}

cpet_boot_phase_t cpet_boot_anim_get_phase(const cpet_boot_anim_t *anim)
{
    return anim ? anim->phase : CPET_BOOT_PHASE_TERMINAL;
}

uint8_t cpet_boot_anim_get_harmonics(const cpet_boot_anim_t *anim)
{
    return anim ? anim->active_harmonics : 0u;
}

cpet_boot_pref_t cpet_boot_anim_get_pref(const cpet_boot_anim_t *anim)
{
    return anim ? anim->pref : CPET_BOOT_PREF_FIRST_ONLY;
}

void cpet_boot_anim_destroy(cpet_boot_anim_t *anim)
{
    if (!anim) return;
    if (anim->timer) {
        lv_timer_del(anim->timer);
        anim->timer = NULL;
    }
    if (anim->root) {
        lv_obj_del(anim->root);
        anim->root = NULL;
    }
}
