/**
 * @file cpet_line_cat.c
 * @brief CyberPet 糯米团子线稿小猫组件实现（LVGL 8.4 纯矢量程序化绘制 · 二阶弹簧物理 · 涂装）
 */
#include "cpet_line_cat.h"
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CPET_CAT_PI      3.14159265f
#define CPET_CAT_DEG2RAD (CPET_CAT_PI / 180.0f)

/* 特效常量色（在深浅涂装下均保持清晰明快） */
#define CAT_COL_CYAN     0x38BDF8u
#define CAT_COL_AMBER    0xFBBF24u
#define CAT_COL_MUTED    0x94A3B8u

/* ── 内置 5 套涂装方案表 ── */

static const cpet_cat_palette_t s_palettes[CPET_CAT_PAL_COUNT - 1] = {
    /* CPET_CAT_PAL_MIDNIGHT: 极夜黑猫 */
    { 0x05070Bu, 0xEEF4FFu, 0x38BDF8u, 0xFB7185u, 0x1E293Bu, false, false },
    /* CPET_CAT_PAL_CREAM:    奶油白猫 */
    { 0xF5F0E6u, 0x1E293Bu, 0xFB7185u, 0xFB7185u, 0xCBD5E1u, false, false },
    /* CPET_CAT_PAL_ORANGE:   芝士橘猫 */
    { 0xF5B971u, 0x3B2314u, 0xFFF1D6u, 0xF45B69u, 0x9A4E1Cu, true,  false },
    /* CPET_CAT_PAL_MIST:     雾霾蓝灰 */
    { 0x64748Bu, 0xE2E8F0u, 0x38BDF8u, 0xFDA4AFu, 0x334155u, false, false },
    /* CPET_CAT_PAL_NEON:     赛博霓虹 */
    { 0x05070Bu, 0x38BDF8u, 0xC084FCu, 0xF472B6u, 0x7E22CEu, false, true  },
};

/* ── 轻量数学与几何工具 ── */

static float cat_clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float cat_lerpf(float a, float b, float t)
{
    return a + (b - a) * t;
}

static bool cat_streq_ci(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static uint32_t cat_color_luma(uint32_t hex)
{
    uint32_t r = (hex >> 16) & 0xFFu;
    uint32_t g = (hex >> 8) & 0xFFu;
    uint32_t b = hex & 0xFFu;
    return (r * 299u + g * 587u + b * 114u) / 1000u;
}

static cpet_cat_fpt_t cat_rot_around(cpet_cat_fpt_t p, cpet_cat_fpt_t pivot, float deg)
{
    if (fabsf(deg) < 0.01f) return p;
    float rad = deg * CPET_CAT_DEG2RAD;
    float c = cosf(rad);
    float s = sinf(rad);
    float dx = p.x - pivot.x;
    float dy = p.y - pivot.y;
    cpet_cat_fpt_t out = {
        pivot.x + dx * c - dy * s,
        pivot.y + dx * s + dy * c
    };
    return out;
}

static cpet_cat_fpt_t cat_cubic(cpet_cat_fpt_t p0, cpet_cat_fpt_t p1,
                                cpet_cat_fpt_t p2, cpet_cat_fpt_t p3, float t)
{
    float u = 1.0f - t;
    float uu = u * u;
    float tt = t * t;
    float uuu = uu * u;
    float ttt = tt * t;
    float uut = 3.0f * uu * t;
    float utt = 3.0f * u * tt;
    cpet_cat_fpt_t out = {
        uuu * p0.x + uut * p1.x + utt * p2.x + ttt * p3.x,
        uuu * p0.y + uut * p1.y + utt * p2.y + ttt * p3.y
    };
    return out;
}

static cpet_cat_fpt_t cat_to_local_f(const cpet_line_cat_t *cat, cpet_cat_fpt_t v)
{
    cpet_cat_fpt_t out = {
        cat->cx + v.x * cat->scale,
        cat->cy + v.y * cat->scale
    };
    return out;
}

static lv_point_t cat_fpt_to_screen(cpet_cat_fpt_t f, lv_coord_t ox, lv_coord_t oy)
{
    lv_point_t pt = {
        (lv_coord_t)(lroundf(f.x) + ox),
        (lv_coord_t)(lroundf(f.y) + oy)
    };
    return pt;
}

static lv_point_t cat_vec_to_screen(const cpet_line_cat_t *cat, cpet_cat_fpt_t v,
                                    lv_coord_t ox, lv_coord_t oy)
{
    return cat_fpt_to_screen(cat_to_local_f(cat, v), ox, oy);
}

static void cat_push_fpt(cpet_cat_fpt_t *arr, uint16_t *idx, uint16_t cap,
                         const cpet_line_cat_t *cat, cpet_cat_fpt_t v)
{
    if (*idx < cap) {
        arr[*idx] = cat_to_local_f(cat, v);
        (*idx)++;
    }
}

/* ── 二阶弹簧阻尼物理引擎 ── */

static void cat_spring_init(cpet_cat_spring_t *s, float val, float stiffness, float damping)
{
    s->pos = val;
    s->vel = 0.0f;
    s->target = val;
    s->stiffness = stiffness;
    s->damping = damping;
}

static void cat_spring_step(cpet_cat_spring_t *s, float dt)
{
    /* 子步长积分保证在任意帧率下绝不发散 */
    float rem = dt;
    while (rem > 0.0001f) {
        float h = (rem > 0.008f) ? 0.008f : rem;
        float acc = s->stiffness * (s->target - s->pos) - s->damping * s->vel;
        s->vel += acc * h;
        s->pos += s->vel * h;
        rem -= h;
    }
}

/* ── 10 组预设动作配置表 ── */

static void cat_pose_for_state(cpet_cat_state_t state, cpet_cat_pose_t *out, bool keep_ahoge)
{
    typedef struct {
        int8_t  tilt;
        int8_t  off_y;
        uint8_t breath10;
        int8_t  ear_l;
        int8_t  ear_r;
        uint8_t eye;
        uint8_t eye_open10;
        int8_t  gx10;
        int8_t  gy10;
        uint8_t mouth;
        uint8_t tail_lift10;
        uint8_t tail_amp10;
        uint8_t tail_freq10;
        uint8_t paw_r_lift20;
        uint8_t paw_r_wave10;
        uint8_t paw_l_lift20;
        uint8_t fx;
        uint8_t sx20;
        uint8_t sy20;
    } cat_preset_row_t;

    static const cat_preset_row_t tbl[CPET_CAT_STATE_COUNT] = {
        /* 0 IDLE_LOAF */ {  0,  2, 20,   0,   0, CPET_CAT_EYE_NORMAL,  10,  0,  0, CPET_CAT_MOUTH_W,     5,  45, 20,  0,  0,  0, CPET_CAT_FX_NONE,       21, 19 },
        /* 1 HAPPY     */ { -3, -1, 28,   5,  -5, CPET_CAT_EYE_HAPPY,   10,  0,  0, CPET_CAT_MOUTH_SMILE, 10, 100, 50,  8,  0,  8, CPET_CAT_FX_SPARKLE,    19, 21 },
        /* 2 LISTEN    */ { -9, -1, 21,  12, -12, CPET_CAT_EYE_NORMAL,  10,  7, -2, CPET_CAT_MOUTH_W,     7,  30, 18,  0,  0,  0, CPET_CAT_FX_WAVE,       20, 20 },
        /* 3 THINK     */ {  8,  1, 17,  -4,  -6, CPET_CAT_EYE_CURIOUS, 10,  8, -7, CPET_CAT_MOUTH_W,     5,  38, 14, 13,  0,  0, CPET_CAT_FX_THINK_RING, 20, 20 },
        /* 4 SLEEP     */ { -4,  9, 13, -12,  12, CPET_CAT_EYE_CLOSED,   0,  0,  0, CPET_CAT_MOUTH_POUT,  0,  14,  9,  0,  0,  0, CPET_CAT_FX_ZZZ,        24, 16 },
        /* 5 WAVE      */ { -7, -1, 22,   6,  -3, CPET_CAT_EYE_HAPPY,   10,  0,  0, CPET_CAT_MOUTH_SMILE, 8,  72, 36, 20, 10,  0, CPET_CAT_FX_NONE,       20, 20 },
        /* 6 MUSIC     */ {  0, -1, 26,   3,  -3, CPET_CAT_EYE_HAPPY,   10,  0,  0, CPET_CAT_MOUTH_SMILE, 7,  82, 38,  0,  0,  0, CPET_CAT_FX_NOTE,       20, 20 },
        /* 7 POKE      */ {  7,  6, 30, -34,  34, CPET_CAT_EYE_SHY,     10,  0,  0, CPET_CAT_MOUTH_POUT,  4,  25, 58,  0,  0,  0, CPET_CAT_FX_BLUSH,      23, 17 },
        /* 8 SHY       */ { -6,  4, 24, -14,  14, CPET_CAT_EYE_SHY,     10,  0,  0, CPET_CAT_MOUTH_W,     3,  35, 22, 16,  0, 16, CPET_CAT_FX_BLUSH,      21, 19 },
        /* 9 CHEER     */ {  2, -3, 30,   8,  -8, CPET_CAT_EYE_HAPPY,   10,  0,  0, CPET_CAT_MOUTH_TALK,  10, 110, 56, 19,  4, 19, CPET_CAT_FX_CHEER,      19, 22 },
    };

    int idx = ((int)state >= 0 && state < CPET_CAT_STATE_COUNT) ? (int)state : 0;
    const cat_preset_row_t *r = &tbl[idx];
    out->mask          = CPET_POSE_ALL;
    out->head_tilt_deg = (float)r->tilt;
    out->body_offset_y = (float)r->off_y;
    out->breath_rate   = (float)r->breath10 * 0.1f;
    out->ear_l_deg     = (float)r->ear_l;
    out->ear_r_deg     = (float)r->ear_r;
    out->eye_shape     = (cpet_cat_eye_t)r->eye;
    out->eye_open      = (float)r->eye_open10 * 0.1f;
    out->gaze_x        = (float)r->gx10 * 0.1f;
    out->gaze_y        = (float)r->gy10 * 0.1f;
    out->mouth_shape   = (cpet_cat_mouth_t)r->mouth;
    out->tail_lift     = (float)r->tail_lift10 * 0.1f;
    out->tail_wag_amp  = (float)r->tail_amp10 * 0.1f;
    out->tail_wag_freq = (float)r->tail_freq10 * 0.1f;
    out->paw_r_lift    = (float)r->paw_r_lift20 * 0.05f;
    out->paw_r_wave    = (float)r->paw_r_wave10 * 0.1f;
    out->paw_l_lift    = (float)r->paw_l_lift20 * 0.05f;
    out->fx_type       = (cpet_cat_fx_t)r->fx;
    out->squash_x      = (float)r->sx20 * 0.05f;
    out->squash_y      = (float)r->sy20 * 0.05f;
    out->ahoge_enabled = keep_ahoge;
}

static void cat_sync_pose_to_render(cpet_line_cat_t *cat)
{
    const cpet_cat_pose_t *src = &cat->target_pose;
    cpet_cat_state_t state = cat->state;
    cpet_cat_render_t *dst = &cat->target;

    float off_y = cat_clampf(src->body_offset_y, -14.0f, 14.0f);

    dst->head_dx      = (state == CPET_CAT_WAVE) ? -2.0f : ((state == CPET_CAT_THINK) ? -1.5f : 0.0f);
    dst->head_dy      = off_y * 0.35f;
    dst->ear_l_deg    = cat_clampf(src->ear_l_deg, -45.0f, 25.0f);
    dst->ear_r_deg    = cat_clampf(src->ear_r_deg, -25.0f, 45.0f);
    dst->breath_rate  = cat_clampf(src->breath_rate, 0.5f, 6.0f);
    dst->tail_lift    = cat_clampf(src->tail_lift, 0.0f, 1.0f);
    dst->tail_amp     = cat_clampf(src->tail_wag_amp, 0.0f, 15.0f);
    dst->tail_freq    = cat_clampf(src->tail_wag_freq, 0.2f, 12.0f);

    float open = cat_clampf(src->eye_open, 0.0f, 1.0f);
    dst->eye_open_l   = open;
    dst->eye_open_r   = open;
    dst->eye_scale_l  = 1.0f;
    dst->eye_scale_r  = 1.0f;
    dst->eye_crescent = 0.0f;
    dst->eye_shy      = 0.0f;

    switch (src->eye_shape) {
    case CPET_CAT_EYE_HAPPY:
        dst->eye_crescent = 1.0f;
        break;
    case CPET_CAT_EYE_HALF:
        dst->eye_open_l = open * 0.52f;
        dst->eye_open_r = open * 0.52f;
        break;
    case CPET_CAT_EYE_FOCUS:
        dst->eye_open_l = open * 0.72f;
        dst->eye_open_r = open * 0.72f;
        break;
    case CPET_CAT_EYE_CURIOUS:
        dst->eye_scale_l = 1.18f;
        dst->eye_scale_r = 0.84f;
        dst->eye_open_r  = open * 0.82f;
        break;
    case CPET_CAT_EYE_CLOSED:
        dst->eye_crescent = -1.0f;
        dst->eye_open_l   = 0.0f;
        dst->eye_open_r   = 0.0f;
        break;
    case CPET_CAT_EYE_SHY:
        dst->eye_shy      = 1.0f;
        dst->eye_open_l   = 0.0f;
        dst->eye_open_r   = 0.0f;
        break;
    case CPET_CAT_EYE_NORMAL:
    default:
        if (state == CPET_CAT_LISTEN) {
            dst->eye_scale_l = 1.10f;
            dst->eye_scale_r = 1.10f;
        }
        break;
    }

    dst->look_x = cat_clampf(src->gaze_x, -1.0f, 1.0f) * 2.8f;
    dst->look_y = cat_clampf(src->gaze_y, -1.0f, 1.0f) * 2.2f;

    switch (src->mouth_shape) {
    case CPET_CAT_MOUTH_SMILE: dst->mouth_smile = 1.0f;  dst->mouth_open = 0.0f;  break;
    case CPET_CAT_MOUTH_TALK:  dst->mouth_smile = 0.45f; dst->mouth_open = 0.68f; break;
    case CPET_CAT_MOUTH_POUT:  dst->mouth_smile = -0.6f; dst->mouth_open = 0.0f;  break;
    case CPET_CAT_MOUTH_YAWN:  dst->mouth_smile = 0.0f;  dst->mouth_open = 1.0f;  break;
    case CPET_CAT_MOUTH_W:
    default:                   dst->mouth_smile = 0.30f; dst->mouth_open = 0.0f;  break;
    }

    dst->paw_r_lift = cat_clampf(src->paw_r_lift, 0.0f, 1.0f);
    dst->paw_r_wave = cat_clampf(src->paw_r_wave, 0.0f, 1.0f);
    dst->paw_l_lift = cat_clampf(src->paw_l_lift, 0.0f, 1.0f);
    dst->paw_shy    = (state == CPET_CAT_SHY) ? 1.0f : 0.0f;
    dst->loaf_t     = (state == CPET_CAT_IDLE_LOAF || state == CPET_CAT_SLEEP ||
                       state == CPET_CAT_LISTEN    || state == CPET_CAT_THINK ||
                       state == CPET_CAT_POKE) ? 1.0f : 0.0f;

    if (src->fx_type == CPET_CAT_FX_BLUSH || state == CPET_CAT_POKE || state == CPET_CAT_SHY) {
        dst->blush_opa = 1.0f;
    } else if (state == CPET_CAT_IDLE_LOAF || state == CPET_CAT_WAVE) {
        dst->blush_opa = 0.65f;
    } else if (state == CPET_CAT_HAPPY || state == CPET_CAT_CHEER) {
        dst->blush_opa = 0.45f;
    } else {
        dst->blush_opa = 0.0f;
    }

    dst->ahoge_spin = (state == CPET_CAT_THINK) ? 1.0f : 0.0f;
    cat->ahoge_enabled = src->ahoge_enabled;

    /* 同步弹簧目标 */
    cat->sp_squash_x.target  = cat_clampf(src->squash_x, 0.65f, 1.45f);
    cat->sp_squash_y.target  = cat_clampf(src->squash_y, 0.65f, 1.45f);
    cat->sp_bounce_y.target  = (off_y < 0.0f) ? off_y : 0.0f;
    cat->sp_head_tilt.target = cat_clampf(src->head_tilt_deg, -28.0f, 28.0f);
    cat->sp_sway_x.target    = (state == CPET_CAT_WAVE) ? -2.0f : 0.0f;
}

/* ── 软糯团子 Q 弹变形变换 ── */

static cpet_cat_fpt_t cat_xform_body(cpet_cat_fpt_t pt, float sx, float sy,
                                     float bounce_y, float sway_x)
{
    const float floor_y = 66.0f;
    float h_ratio = cat_clampf((floor_y - pt.y) / 56.0f, 0.0f, 1.0f);
    cpet_cat_fpt_t out = {
        pt.x * sx + sway_x * h_ratio,
        floor_y - (floor_y - pt.y) * sy + bounce_y
    };
    return out;
}

static cpet_cat_fpt_t cat_xform_head(cpet_cat_fpt_t pt, float head_tilt,
                                     float head_dx, float head_dy,
                                     float sx, float sy, float bounce_y, float sway_x)
{
    const float floor_y = 66.0f;
    float hx = cat_lerpf(1.0f, sx, 0.65f);
    float hy = cat_lerpf(1.0f, sy, 0.65f);
    cpet_cat_fpt_t pivot = { 0.0f, 12.0f };
    cpet_cat_fpt_t r = cat_rot_around(pt, pivot, head_tilt);
    r.x = r.x * hx + head_dx + sway_x;
    r.y = floor_y - (floor_y - r.y) * sy * (hy / sy) + (1.0f - sy) * 32.0f + head_dy + bounce_y;
    return r;
}

/* ── 几何轮廓预计算（存入紧凑缓存） ── */

static void cat_get_eff_motion(const cpet_line_cat_t *cat,
                               float *out_sx, float *out_sy,
                               float *out_by, float *out_sway, float *out_tilt)
{
    const cpet_cat_render_t *p = &cat->cur;
    float breath = sinf(cat->time_sec * p->breath_rate) * 0.025f;
    float sx = cat_clampf(cat->sp_squash_x.pos + breath, 0.65f, 1.48f);
    float sy = cat_clampf(cat->sp_squash_y.pos - breath * 0.7f, 0.62f, 1.45f);
    float by = cat->sp_bounce_y.pos;
    float sway = cat->sp_sway_x.pos;
    float tilt = cat->sp_head_tilt.pos;

    if (cat->state == CPET_CAT_MUSIC) {
        sway += sinf(cat->time_sec * 3.8f) * 5.0f;
        tilt += sinf(cat->time_sec * 3.8f) * 7.5f;
    }

    *out_sx   = sx;
    *out_sy   = sy;
    *out_by   = by;
    *out_sway = sway;
    *out_tilt = tilt;
}

static void cat_rebuild_contours(cpet_line_cat_t *cat)
{
    const cpet_cat_render_t *p = &cat->cur;
    float sx, sy, by, sway, tilt;
    cat_get_eff_motion(cat, &sx, &sy, &by, &sway, &tilt);
    float loaf = cat_clampf(p->loaf_t, 0.0f, 1.0f);

    /* 1. 软糯扁团子身体轮廓（宽肩圆肚子，消除生硬细腰，支持揣手<->Q弹站立无缝插值） */
    cpet_cat_fpt_t b_tl = { -34.0f, 11.0f };
    cpet_cat_fpt_t b_c1 = { cat_lerpf(-53.0f, -61.0f, loaf), cat_lerpf(25.0f, 22.0f, loaf) };
    cpet_cat_fpt_t b_c2 = { cat_lerpf(-55.0f, -63.0f, loaf), cat_lerpf(52.0f, 54.0f, loaf) };
    cpet_cat_fpt_t b_bl = { cat_lerpf(-35.0f, -44.0f, loaf), 65.0f };
    cpet_cat_fpt_t b_br = { cat_lerpf( 35.0f,  43.0f, loaf), 65.0f };
    cpet_cat_fpt_t b_c3 = { cat_lerpf( 55.0f,  55.0f, loaf), cat_lerpf(52.0f, 54.0f, loaf) };
    cpet_cat_fpt_t b_c4 = { cat_lerpf( 53.0f,  52.0f, loaf), cat_lerpf(25.0f, 22.0f, loaf) };
    cpet_cat_fpt_t b_tr = {  34.0f, 11.0f };

    uint16_t bidx = 0;
    for (int i = 0; i <= 8; i++) {
        cpet_cat_fpt_t c = cat_cubic(b_tl, b_c1, b_c2, b_bl, (float)i / 8.0f);
        cat_push_fpt(cat->poly_body, &bidx, 28, cat, cat_xform_body(c, sx, sy, by, sway));
    }
    for (int i = 1; i <= 7; i++) {
        cpet_cat_fpt_t c = cat_cubic(b_bl, (cpet_cat_fpt_t){ -14.0f, 68.0f },
                                     (cpet_cat_fpt_t){ 14.0f, 68.0f }, b_br, (float)i / 7.0f);
        cat_push_fpt(cat->poly_body, &bidx, 28, cat, cat_xform_body(c, sx, sy, by, sway));
    }
    for (int i = 1; i <= 8; i++) {
        cpet_cat_fpt_t c = cat_cubic(b_br, b_c3, b_c4, b_tr, (float)i / 8.0f);
        cat_push_fpt(cat->poly_body, &bidx, 28, cat, cat_xform_body(c, sx, sy, by, sway));
    }
    /* 填充闭合顶部隐形桥接点（仅用于扫描线填充深度搭接头部，避免1px缝隙；描边只画前25点） */
    cat_push_fpt(cat->poly_body, &bidx, 28, cat,
                 cat_xform_body((cpet_cat_fpt_t){ 0.0f, -12.0f }, sx, sy, by, sway));
    cat->poly_body_cnt = bidx;

    /* 2. 日系软糯鼓腮猫头 + 矮圆萌耳轮廓 */
    const cpet_cat_fpt_t piv_l = { -28.0f, -30.0f };
    const cpet_cat_fpt_t piv_r = {  28.0f, -30.0f };
    float ear_l_ang = p->ear_l_deg + cat->ear_twitch_amt * -9.0f - cat->sp_bounce_y.vel * 0.08f;
    float ear_r_ang = p->ear_r_deg + cat->sp_bounce_y.vel * 0.08f;

    static const cpet_cat_fpt_t ear_l_raw[7] = {
        { -42.0f, -15.0f }, { -42.5f, -27.5f }, { -38.5f, -40.5f },
        { -34.0f, -47.0f }, { -28.0f, -47.5f }, { -21.5f, -41.0f }, { -15.0f, -32.0f }
    };
    static const cpet_cat_fpt_t ear_r_raw[7] = {
        {  15.0f, -32.0f }, {  21.5f, -41.0f }, {  28.0f, -47.5f },
        {  34.0f, -47.0f }, {  38.5f, -40.5f }, {  42.5f, -27.5f }, {  42.0f, -15.0f }
    };

    cpet_cat_fpt_t l_out = cat_rot_around(ear_l_raw[0], piv_l, ear_l_ang);
    cpet_cat_fpt_t l_in  = cat_rot_around(ear_l_raw[6], piv_l, ear_l_ang);
    cpet_cat_fpt_t r_in  = cat_rot_around(ear_r_raw[0], piv_r, ear_r_ang);
    cpet_cat_fpt_t r_out = cat_rot_around(ear_r_raw[6], piv_r, ear_r_ang);

    uint16_t hidx = 0;
    cpet_cat_fpt_t lc0 = { -28.0f, 16.0f };
    cpet_cat_fpt_t rc3 = {  28.0f, 16.0f };

    for (int i = 0; i <= 6; i++) {
        cpet_cat_fpt_t c = cat_cubic(lc0, (cpet_cat_fpt_t){ -45.5f, 15.0f },
                                     (cpet_cat_fpt_t){ -50.5f, 1.5f }, l_out, (float)i / 6.0f);
        cat_push_fpt(cat->poly_head, &hidx, 44, cat,
                     cat_xform_head(c, tilt, p->head_dx, p->head_dy, sx, sy, by, sway));
    }
    for (int i = 1; i < 7; i++) {
        cpet_cat_fpt_t er = cat_rot_around(ear_l_raw[i], piv_l, ear_l_ang);
        cat_push_fpt(cat->poly_head, &hidx, 44, cat,
                     cat_xform_head(er, tilt, p->head_dx, p->head_dy, sx, sy, by, sway));
    }
    for (int i = 1; i <= 4; i++) {
        cpet_cat_fpt_t c = cat_cubic(l_in, (cpet_cat_fpt_t){ -6.0f, -34.5f },
                                     (cpet_cat_fpt_t){  6.0f, -34.5f }, r_in, (float)i / 5.0f);
        cat_push_fpt(cat->poly_head, &hidx, 44, cat,
                     cat_xform_head(c, tilt, p->head_dx, p->head_dy, sx, sy, by, sway));
    }
    for (int i = 0; i < 7; i++) {
        cpet_cat_fpt_t er = cat_rot_around(ear_r_raw[i], piv_r, ear_r_ang);
        cat_push_fpt(cat->poly_head, &hidx, 44, cat,
                     cat_xform_head(er, tilt, p->head_dx, p->head_dy, sx, sy, by, sway));
    }
    for (int i = 1; i <= 6; i++) {
        cpet_cat_fpt_t c = cat_cubic(r_out, (cpet_cat_fpt_t){ 50.5f, 1.5f },
                                     (cpet_cat_fpt_t){ 45.5f, 15.0f }, rc3, (float)i / 6.0f);
        cat_push_fpt(cat->poly_head, &hidx, 44, cat,
                     cat_xform_head(c, tilt, p->head_dx, p->head_dy, sx, sy, by, sway));
    }
    cat->poly_head_cnt = hidx;

    /* 3. 蓬松尾巴曲线（随身体蹲伸联动） */
    float lift = cat_clampf(p->tail_lift, 0.0f, 1.0f);
    float w1 = sinf(cat->tail_phase) * p->tail_amp;
    float w2 = cosf(cat->tail_phase - 0.85f) * p->tail_amp * 1.25f;

    cpet_cat_fpt_t t0 = cat_xform_body((cpet_cat_fpt_t){ -44.0f, 56.0f }, sx, sy, by, sway);
    cpet_cat_fpt_t t1 = { t0.x - 16.0f, t0.y + 4.0f - lift * 12.0f + w1 * 0.35f };
    cpet_cat_fpt_t t2 = { t0.x - 32.0f + lift * 4.0f, t0.y - 4.0f - lift * 38.0f - w2 * 0.5f };
    cpet_cat_fpt_t t3 = { t0.x - 14.0f - lift * 16.0f + w2, t0.y - 8.0f - lift * 64.0f };

    for (int i = 0; i < 18; i++) {
        cat->tail_pts[i] = cat_to_local_f(cat, cat_cubic(t0, t1, t2, t3, (float)i / 17.0f));
    }
    cat->tail_cnt = 18;
}

/* ── 纯矢量通用绘制原语（零 malloc，抗锯齿扫描线填充 + 圆头描边） ── */

static void cat_fill_poly_f(lv_draw_ctx_t *draw_ctx, const cpet_cat_fpt_t *pts, uint16_t n,
                            lv_coord_t ox, lv_coord_t oy, uint32_t hex_col)
{
    if (n < 3) return;
    float min_y = pts[0].y + (float)oy;
    float max_y = min_y;
    for (uint16_t i = 1; i < n; i++) {
        float y = pts[i].y + (float)oy;
        if (y < min_y) min_y = y;
        if (y > max_y) max_y = y;
    }

    lv_coord_t y0 = (lv_coord_t)floorf(min_y + 0.5f);
    lv_coord_t y1 = (lv_coord_t)floorf(max_y - 0.5f);
    if (y0 < draw_ctx->clip_area->y1) y0 = draw_ctx->clip_area->y1;
    if (y1 > draw_ctx->clip_area->y2) y1 = draw_ctx->clip_area->y2;
    if (y0 > y1) return;

    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = lv_color_hex(hex_col);
    dsc.bg_opa = LV_OPA_COVER;
    dsc.radius = 0;
    dsc.border_width = 0;
    dsc.outline_width = 0;
    dsc.shadow_width = 0;

    float xs[16];
    for (lv_coord_t y = y0; y <= y1; y++) {
        float sy = (float)y + 0.5f;
        uint16_t cnt = 0;
        uint16_t j = n - 1;
        for (uint16_t i = 0; i < n; i++) {
            float yi = pts[i].y + (float)oy;
            float yj = pts[j].y + (float)oy;
            if ((yi <= sy && yj > sy) || (yj <= sy && yi > sy)) {
                float xi = pts[i].x + (float)ox;
                float xj = pts[j].x + (float)ox;
                float x = xi + (sy - yi) * (xj - xi) / (yj - yi);
                if (cnt < 16) xs[cnt++] = x;
            }
            j = i;
        }
        for (uint16_t a = 1; a < cnt; a++) {
            float key = xs[a];
            int16_t b = (int16_t)a - 1;
            while (b >= 0 && xs[b] > key) {
                xs[b + 1] = xs[b];
                b--;
            }
            xs[b + 1] = key;
        }
        for (uint16_t k = 0; k + 1 < cnt; k += 2) {
            lv_coord_t x_l = (lv_coord_t)lroundf(xs[k] + 0.25f);
            lv_coord_t x_r = (lv_coord_t)lroundf(xs[k + 1] - 0.25f);
            if (x_r >= x_l) {
                lv_area_t span = { x_l, y, x_r, y };
                lv_draw_rect(draw_ctx, &dsc, &span);
            }
        }
    }
}

static void cat_stroke_poly_f(lv_draw_ctx_t *draw_ctx, const cpet_cat_fpt_t *pts, uint16_t n,
                              lv_coord_t ox, lv_coord_t oy, const lv_draw_line_dsc_t *dsc)
{
    if (n < 2) return;
    lv_point_t prev = cat_fpt_to_screen(pts[0], ox, oy);
    for (uint16_t i = 1; i < n; i++) {
        lv_point_t cur = cat_fpt_to_screen(pts[i], ox, oy);
        if (cur.x != prev.x || cur.y != prev.y) {
            lv_draw_line(draw_ctx, dsc, &prev, &cur);
            prev = cur;
        }
    }
}

static void cat_stroke_pts(lv_draw_ctx_t *draw_ctx, const lv_point_t *pts, uint16_t n,
                           const lv_draw_line_dsc_t *dsc)
{
    if (n < 2) return;
    lv_point_t prev = pts[0];
    for (uint16_t i = 1; i < n; i++) {
        if (pts[i].x != prev.x || pts[i].y != prev.y) {
            lv_draw_line(draw_ctx, dsc, &prev, &pts[i]);
            prev = pts[i];
        }
    }
}

static void cat_draw_circle_f(lv_draw_ctx_t *draw_ctx, float fx, float fy,
                              float rx, float ry, uint32_t hex_col, lv_opa_t opa)
{
    if (opa < 8 || rx < 0.5f || ry < 0.5f) return;
    lv_coord_t w = (lv_coord_t)cat_clampf(roundf(rx * 2.0f), 2.0f, 64.0f);
    lv_coord_t h = (lv_coord_t)cat_clampf(roundf(ry * 2.0f), 2.0f, 64.0f);
    lv_coord_t x1 = (lv_coord_t)lroundf(fx) - w / 2;
    lv_coord_t y1 = (lv_coord_t)lroundf(fy) - h / 2;
    lv_area_t a = { x1, y1, (lv_coord_t)(x1 + w - 1), (lv_coord_t)(y1 + h - 1) };

    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = lv_color_hex(hex_col);
    dsc.bg_opa = opa;
    dsc.radius = LV_RADIUS_CIRCLE;
    lv_draw_rect(draw_ctx, &dsc, &a);
}

static void cat_draw_filled_u_paw(const cpet_line_cat_t *cat, lv_draw_ctx_t *draw_ctx,
                                  lv_coord_t ox, lv_coord_t oy,
                                  cpet_cat_fpt_t sh, cpet_cat_fpt_t tp, float half_w,
                                  lv_coord_t lw)
{
    cpet_cat_fpt_t dir = { tp.x - sh.x, tp.y - sh.y };
    float len = sqrtf(dir.x * dir.x + dir.y * dir.y);
    if (len < 1.0f) len = 1.0f;
    cpet_cat_fpt_t ux = { dir.x / len, dir.y / len };
    cpet_cat_fpt_t nx = { -ux.y, ux.x };

    cpet_cat_fpt_t raw[9] = {
        { sh.x - nx.x * (half_w * 0.9f), sh.y - nx.y * (half_w * 0.9f) },
        { tp.x - ux.x * 4.5f - nx.x * half_w, tp.y - ux.y * 4.5f - nx.y * half_w },
        { tp.x + ux.x * 0.5f - nx.x * (half_w * 0.85f), tp.y + ux.y * 0.5f - nx.y * (half_w * 0.85f) },
        { tp.x + ux.x * 3.2f - nx.x * (half_w * 0.45f), tp.y + ux.y * 3.2f - nx.y * (half_w * 0.45f) },
        { tp.x + ux.x * 4.2f, tp.y + ux.y * 4.2f },
        { tp.x + ux.x * 3.2f + nx.x * (half_w * 0.45f), tp.y + ux.y * 3.2f + nx.y * (half_w * 0.45f) },
        { tp.x + ux.x * 0.5f + nx.x * (half_w * 0.85f), tp.y + ux.y * 0.5f + nx.y * (half_w * 0.85f) },
        { tp.x - ux.x * 4.5f + nx.x * half_w, tp.y - ux.y * 4.5f + nx.y * half_w },
        { sh.x + nx.x * (half_w * 0.9f), sh.y + nx.y * (half_w * 0.9f) },
    };

    cpet_cat_fpt_t fpts[9];
    for (int i = 0; i < 9; i++) fpts[i] = cat_to_local_f(cat, raw[i]);

    cat_fill_poly_f(draw_ctx, fpts, 9, ox, oy, cat->palette.body_hex);

    lv_draw_line_dsc_t ld;
    lv_draw_line_dsc_init(&ld);
    ld.color = lv_color_hex(cat->palette.stroke_hex);
    ld.width = lw;
    ld.round_start = 1;
    ld.round_end = 1;
    cat_stroke_poly_f(draw_ctx, fpts, 9, ox, oy, &ld);
}

/* ── 分层矢量绘制（Tail -> Body -> Head/Ears -> Stripes/InnerEar -> Blush/Face -> Paws -> Ahoge -> FX） ── */

static void cat_draw_tail_layer(const cpet_line_cat_t *cat, lv_draw_ctx_t *draw_ctx,
                                lv_coord_t ox, lv_coord_t oy, lv_coord_t lw_main)
{
    if (cat->tail_cnt < 4) return;
    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.round_start = 1;
    dsc.round_end = 1;

    /* 双通道立体圆润尾巴：外层描边 + 内层毛色填充 + 尾尖微光点缀 */
    dsc.color = lv_color_hex(cat->palette.stroke_hex);
    dsc.width = (lv_coord_t)(lw_main * 2 + 3);
    cat_stroke_poly_f(draw_ctx, cat->tail_pts, cat->tail_cnt, ox, oy, &dsc);

    if (cat->palette.neon_eartip) {
        dsc.color = lv_color_hex(cat->palette.accent_hex);
        cat_stroke_poly_f(draw_ctx, &cat->tail_pts[13], (uint16_t)(cat->tail_cnt - 13), ox, oy, &dsc);
    }

    dsc.color = lv_color_hex(cat->palette.body_hex);
    dsc.width = (lv_coord_t)(lw_main + 1);
    cat_stroke_poly_f(draw_ctx, cat->tail_pts, cat->tail_cnt, ox, oy, &dsc);

    /* 非纯黑猫为尾尖叠加柔和点缀/斑纹 */
    if (cat->palette.has_stripes) {
        dsc.color = lv_color_hex(cat->palette.stripe_hex);
        dsc.width = (lv_coord_t)(lw_main + 1);
        cat_stroke_poly_f(draw_ctx, &cat->tail_pts[13], (uint16_t)(cat->tail_cnt - 13), ox, oy, &dsc);
    } else if (!cat->palette.neon_eartip && cat->palette_id == CPET_CAT_PAL_MIDNIGHT) {
        dsc.color = lv_color_hex(cat->palette.accent_hex);
        dsc.width = lw_main;
        cat_stroke_poly_f(draw_ctx, &cat->tail_pts[14], (uint16_t)(cat->tail_cnt - 14), ox, oy, &dsc);
    }
}

static void cat_draw_head_details(const cpet_line_cat_t *cat, lv_draw_ctx_t *draw_ctx,
                                  lv_coord_t ox, lv_coord_t oy,
                                  float sx, float sy, float by, float sway, float tilt,
                                  lv_coord_t lw_main, lv_coord_t lw_thin)
{
    const cpet_cat_render_t *p = &cat->cur;
    const cpet_cat_fpt_t piv_l = { -28.0f, -33.0f };
    const cpet_cat_fpt_t piv_r = {  28.0f, -33.0f };
    float ear_l_ang = p->ear_l_deg + cat->ear_twitch_amt * -9.0f - cat->sp_bounce_y.vel * 0.08f;
    float ear_r_ang = p->ear_r_deg + cat->sp_bounce_y.vel * 0.08f;

    /* 赛博霓虹耳尖高亮 */
    if (cat->palette.neon_eartip && cat->poly_head_cnt >= 26) {
        lv_draw_line_dsc_t nd;
        lv_draw_line_dsc_init(&nd);
        nd.color = lv_color_hex(cat->palette.accent_hex);
        nd.width = lw_main;
        nd.round_start = 1;
        nd.round_end = 1;
        cat_stroke_poly_f(draw_ctx, &cat->poly_head[8], 5, ox, oy, &nd);
        cat_stroke_poly_f(draw_ctx, &cat->poly_head[18], 5, ox, oy, &nd);
    }

    /* 精致耳内微光折线 */
    static const cpet_cat_fpt_t in_l[4] = {
        { -35.0f, -24.0f }, { -33.5f, -39.0f }, { -30.5f, -40.0f }, { -23.0f, -31.0f }
    };
    static const cpet_cat_fpt_t in_r[4] = {
        {  35.0f, -24.0f }, {  33.5f, -39.0f }, {  30.5f, -40.0f }, {  23.0f, -31.0f }
    };
    lv_point_t pl[4], pr[4];
    for (int i = 0; i < 4; i++) {
        cpet_cat_fpt_t vl = cat_xform_head(cat_rot_around(in_l[i], piv_l, ear_l_ang),
                                           tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
        cpet_cat_fpt_t vr = cat_xform_head(cat_rot_around(in_r[i], piv_r, ear_r_ang),
                                           tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
        pl[i] = cat_vec_to_screen(cat, vl, ox, oy);
        pr[i] = cat_vec_to_screen(cat, vr, ox, oy);
    }
    lv_draw_line_dsc_t ed;
    lv_draw_line_dsc_init(&ed);
    ed.color = lv_color_hex(cat->palette.accent_hex);
    ed.width = lw_thin;
    ed.round_start = 1;
    ed.round_end = 1;
    cat_stroke_pts(draw_ctx, pl, 4, &ed);
    cat_stroke_pts(draw_ctx, pr, 4, &ed);

    /* 芝士橘猫专属：额头三道小虎纹 */
    if (cat->palette.has_stripes) {
        static const cpet_cat_fpt_t stripes[3][2] = {
            { { -7.5f, -30.5f }, { -6.5f, -23.5f } },
            { {  0.0f, -31.5f }, {  0.0f, -21.5f } },
            { {  7.5f, -30.5f }, {  6.5f, -23.5f } },
        };
        lv_draw_line_dsc_t sd;
        lv_draw_line_dsc_init(&sd);
        sd.color = lv_color_hex(cat->palette.stripe_hex);
        sd.width = (lv_coord_t)(lw_thin + 1);
        sd.round_start = 1;
        sd.round_end = 1;
        for (int s = 0; s < 3; s++) {
            cpet_cat_fpt_t a = cat_xform_head(stripes[s][0], tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
            cpet_cat_fpt_t b = cat_xform_head(stripes[s][1], tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
            lv_point_t pa = cat_vec_to_screen(cat, a, ox, oy);
            lv_point_t pb = cat_vec_to_screen(cat, b, ox, oy);
            lv_draw_line(draw_ctx, &sd, &pa, &pb);
        }
    }
}

static void cat_draw_one_eye(const cpet_line_cat_t *cat, lv_draw_ctx_t *draw_ctx,
                             lv_coord_t ox, lv_coord_t oy,
                             bool is_left, float cx_local, float cy_local,
                             float open_amt, float es,
                             float sx, float sy, float by, float sway, float tilt,
                             lv_coord_t lw_face)
{
    const cpet_cat_render_t *p = &cat->cur;
    float c_w = p->eye_crescent;
    float shy_w = p->eye_shy;
    float open_eff = open_amt * (1.0f - cat->blink_amt);

    lv_draw_line_dsc_t ld;
    lv_draw_line_dsc_init(&ld);
    ld.color = lv_color_hex(cat->palette.stroke_hex);
    ld.width = lw_face;
    ld.round_start = 1;
    ld.round_end = 1;

    if (shy_w > 0.55f) {
        /* 可爱 > < 挤眼 */
        float sgn = is_left ? 1.0f : -1.0f;
        cpet_cat_fpt_t raw[3] = {
            { cx_local - sgn * 4.8f, cy_local - 4.0f },
            { cx_local + sgn * 4.0f, cy_local + 0.0f },
            { cx_local - sgn * 4.8f, cy_local + 4.0f },
        };
        lv_point_t pts[3];
        for (int i = 0; i < 3; i++) {
            cpet_cat_fpt_t v = cat_xform_head(raw[i], tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
            pts[i] = cat_vec_to_screen(cat, v, ox, oy);
        }
        cat_stroke_pts(draw_ctx, pts, 3, &ld);
        return;
    }

    if (fabsf(c_w) > 0.45f) {
        /* 开心月牙弧 ^ ^ (c_w > 0) 或 睡眠闭眼弧 ︶ ︶ (c_w < 0) */
        float amp = (c_w > 0.0f) ? -5.0f * c_w : 4.2f * (-c_w);
        lv_point_t pts[9];
        for (int i = 0; i < 9; i++) {
            float t = (float)i / 8.0f;
            float lx = cx_local - 6.2f * es + 12.4f * es * t;
            float ly = cy_local + ((c_w > 0.0f) ? 1.6f : -1.2f) + amp * sinf(CPET_CAT_PI * t);
            cpet_cat_fpt_t v = cat_xform_head((cpet_cat_fpt_t){ lx, ly },
                                              tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
            pts[i] = cat_vec_to_screen(cat, v, ox, oy);
        }
        cat_stroke_pts(draw_ctx, pts, 9, &ld);
        return;
    }

    if (open_eff <= 0.25f) {
        /* 眨眼瞬时闭眼横弧 */
        lv_point_t pts[7];
        for (int i = 0; i < 7; i++) {
            float t = (float)i / 6.0f;
            float lx = cx_local - 5.6f * es + 11.2f * es * t;
            float ly = cy_local + 1.5f * sinf(CPET_CAT_PI * t);
            cpet_cat_fpt_t v = cat_xform_head((cpet_cat_fpt_t){ lx, ly },
                                              tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
            pts[i] = cat_vec_to_screen(cat, v, ox, oy);
        }
        cat_stroke_pts(draw_ctx, pts, 7, &ld);
        return;
    }

    /* 日系糯米团子灵魂：饱满圆润实心豆豆眼 */
    cpet_cat_fpt_t ec = cat_xform_head(
        (cpet_cat_fpt_t){ cx_local + p->look_x, cy_local + p->look_y },
        tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
    cpet_cat_fpt_t fpos = cat_to_local_f(cat, ec);
    float r_base = 5.0f * cat->scale * es;
    float ry = r_base * cat_clampf(open_eff, 0.30f, 1.05f);
    cat_draw_circle_f(draw_ctx, fpos.x + (float)ox, fpos.y + (float)oy,
                      r_base, ry, cat->palette.stroke_hex, LV_OPA_COVER);

    /* 深色豆豆眼加一粒微小高光点增加灵动感 */
    if (cat_color_luma(cat->palette.stroke_hex) < 110u && open_eff > 0.55f) {
        cat_draw_circle_f(draw_ctx,
                          fpos.x + (float)ox - r_base * 0.30f,
                          fpos.y + (float)oy - ry * 0.30f,
                          cat_clampf(r_base * 0.26f, 1.1f, 2.2f),
                          cat_clampf(r_base * 0.26f, 1.1f, 2.2f),
                          0xFFFFFFu, LV_OPA_90);
    }
}

static void cat_draw_face_layer(const cpet_line_cat_t *cat, lv_draw_ctx_t *draw_ctx,
                                lv_coord_t ox, lv_coord_t oy,
                                float sx, float sy, float by, float sway, float tilt,
                                lv_coord_t lw_thin, lv_coord_t lw_face)
{
    const cpet_cat_render_t *p = &cat->cur;

    /* 1. 柔和圆润的椭圆粉团腮红（对齐糯米团子温暖画风，支持呼吸透明度） */
    lv_opa_t b_opa = (lv_opa_t)cat_clampf(p->blush_opa * 185.0f, 0.0f, 210.0f);
    if (b_opa >= 12) {
        cpet_cat_fpt_t bl = cat_to_local_f(cat, cat_xform_head(
            (cpet_cat_fpt_t){ -25.0f, 3.2f }, tilt, p->head_dx, p->head_dy, sx, sy, by, sway));
        cpet_cat_fpt_t br = cat_to_local_f(cat, cat_xform_head(
            (cpet_cat_fpt_t){  25.0f, 3.2f }, tilt, p->head_dx, p->head_dy, sx, sy, by, sway));
        float rx = 6.6f * cat->scale;
        float ry = 3.8f * cat->scale;
        lv_opa_t outer_opa = (lv_opa_t)((b_opa * 140u) / 255u);
        cat_draw_circle_f(draw_ctx, bl.x + (float)ox, bl.y + (float)oy,
                          rx, ry, cat->palette.blush_hex, outer_opa);
        cat_draw_circle_f(draw_ctx, br.x + (float)ox, br.y + (float)oy,
                          rx, ry, cat->palette.blush_hex, outer_opa);
        cat_draw_circle_f(draw_ctx, bl.x + (float)ox, bl.y + (float)oy,
                          rx * 0.65f, ry * 0.65f, cat->palette.blush_hex, b_opa);
        cat_draw_circle_f(draw_ctx, br.x + (float)ox, br.y + (float)oy,
                          rx * 0.65f, ry * 0.65f, cat->palette.blush_hex, b_opa);
    }

    /* 2. 双眼（偏低矮的日系黄金萌点位置 y=-6.5） */
    cat_draw_one_eye(cat, draw_ctx, ox, oy, true,  -17.0f, -6.5f,
                     p->eye_open_l, p->eye_scale_l, sx, sy, by, sway, tilt, lw_face);
    cat_draw_one_eye(cat, draw_ctx, ox, oy, false,  17.0f, -6.5f,
                     p->eye_open_r, p->eye_scale_r, sx, sy, by, sway, tilt, lw_face);

    /* 3. 迷你圆润猫鼻点 + 软萌 ω 猫嘴 / 说话张嘴 */
    cpet_cat_fpt_t nc = cat_xform_head((cpet_cat_fpt_t){ 0.0f, -2.5f },
                                       tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
    cpet_cat_fpt_t np = cat_to_local_f(cat, nc);
    cat_draw_circle_f(draw_ctx, np.x + (float)ox, np.y + (float)oy,
                      1.8f * cat->scale, 1.3f * cat->scale,
                      cat->palette.stroke_hex, LV_OPA_COVER);

    float dip = 3.8f + p->mouth_smile * 1.4f;
    float span = 8.0f + p->mouth_smile * 1.0f;
    float m_open = p->mouth_open;
    if (cat->target_pose.mouth_shape == CPET_CAT_MOUTH_TALK && m_open > 0.1f) {
        m_open *= (0.55f + 0.45f * sinf(cat->time_sec * 12.0f));
    }

    if (m_open > 0.25f) {
        cpet_cat_fpt_t mpoly[13];
        for (int i = 0; i < 13; i++) {
            float t = (i <= 6) ? ((float)i / 6.0f) : (1.0f - (float)(i - 6) / 6.0f);
            float ox_l = -4.6f * cosf(CPET_CAT_PI * t);
            float oy_l = 3.5f + ((i <= 6) ? -2.2f : 4.2f * m_open) * sinf(CPET_CAT_PI * t);
            cpet_cat_fpt_t v = cat_xform_head((cpet_cat_fpt_t){ ox_l, oy_l },
                                              tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
            mpoly[i] = cat_to_local_f(cat, v);
        }
        cat_fill_poly_f(draw_ctx, mpoly, 13, ox, oy, cat->palette.blush_hex);
        lv_draw_line_dsc_t md;
        lv_draw_line_dsc_init(&md);
        md.color = lv_color_hex(cat->palette.stroke_hex);
        md.width = lw_thin;
        md.round_start = 1;
        md.round_end = 1;
        cat_stroke_poly_f(draw_ctx, mpoly, 13, ox, oy, &md);
    }

    lv_point_t mpts[13];
    for (int i = 0; i < 13; i++) {
        float t = (float)i / 12.0f;
        float u = (t <= 0.5f) ? (t * 2.0f) : ((t - 0.5f) * 2.0f);
        float mx = -span + 2.0f * span * t;
        float my = -0.5f + dip * sinf(CPET_CAT_PI * u) * (1.0f - 0.45f * m_open);
        cpet_cat_fpt_t v = cat_xform_head((cpet_cat_fpt_t){ mx, my },
                                          tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
        mpts[i] = cat_vec_to_screen(cat, v, ox, oy);
    }
    lv_draw_line_dsc_t wd;
    lv_draw_line_dsc_init(&wd);
    wd.color = lv_color_hex(cat->palette.stroke_hex);
    wd.width = lw_thin;
    wd.round_start = 1;
    wd.round_end = 1;
    cat_stroke_pts(draw_ctx, mpts, 13, &wd);
}

static void cat_draw_paws_layer(const cpet_line_cat_t *cat, lv_draw_ctx_t *draw_ctx,
                                lv_coord_t ox, lv_coord_t oy,
                                float sx, float sy, float by, float sway, float tilt,
                                lv_coord_t lw_main)
{
    const cpet_cat_render_t *p = &cat->cur;
    float loaf = cat_clampf(p->loaf_t, 0.0f, 1.0f);
    float shy = cat_clampf(p->paw_shy, 0.0f, 1.0f);
    float l_lift = cat_clampf(p->paw_l_lift, 0.0f, 1.0f);
    float r_lift = cat_clampf(p->paw_r_lift, 0.0f, 1.0f);

    /* 1. 站立态 Q 弹小短脚（非揣手态显示） */
    if (loaf < 0.85f && shy < 0.5f) {
        cpet_cat_fpt_t fl_s = cat_xform_body((cpet_cat_fpt_t){ -22.0f, 61.0f }, sx, sy, by, sway);
        cpet_cat_fpt_t fl_t = cat_xform_body((cpet_cat_fpt_t){ -22.0f, 69.5f }, sx, sy, by, sway);
        cpet_cat_fpt_t fr_s = cat_xform_body((cpet_cat_fpt_t){  22.0f, 61.0f }, sx, sy, by, sway);
        cpet_cat_fpt_t fr_t = cat_xform_body((cpet_cat_fpt_t){  22.0f, 69.5f }, sx, sy, by, sway);
        cat_draw_filled_u_paw(cat, draw_ctx, ox, oy, fl_s, fl_t, 5.8f, lw_main);
        cat_draw_filled_u_paw(cat, draw_ctx, ox, oy, fr_s, fr_t, 5.8f, lw_main);
    }

    /* 2. 揣手待机态：Card C 标志性藏胸前弧形小爪 */
    if (loaf > 0.35f && l_lift < 0.25f && r_lift < 0.25f && shy < 0.25f) {
        lv_draw_line_dsc_t pd;
        lv_draw_line_dsc_init(&pd);
        pd.color = lv_color_hex(cat->palette.stroke_hex);
        pd.width = lw_main;
        pd.opa = (lv_opa_t)cat_clampf(((loaf - 0.35f) / 0.65f) * 255.0f, 0.0f, 255.0f);
        pd.round_start = 1;
        pd.round_end = 1;

        static const cpet_cat_fpt_t loaf_l[5] = {
            { -25.0f, 54.0f }, { -21.0f, 61.0f }, { -11.0f, 62.5f }, { -2.5f, 60.0f }, { -1.5f, 56.5f }
        };
        static const cpet_cat_fpt_t loaf_r[5] = {
            {  25.0f, 54.0f }, {  21.0f, 61.0f }, {  11.0f, 62.5f }, {  2.5f, 60.0f }, {  1.5f, 56.5f }
        };
        lv_point_t pl[5], pr[5];
        for (int i = 0; i < 5; i++) {
            pl[i] = cat_vec_to_screen(cat, cat_xform_body(loaf_l[i], sx, sy, by, sway), ox, oy);
            pr[i] = cat_vec_to_screen(cat, cat_xform_body(loaf_r[i], sx, sy, by, sway), ox, oy);
        }
        cat_stroke_pts(draw_ctx, pl, 5, &pd);
        cat_stroke_pts(draw_ctx, pr, 5, &pd);
    }

    /* 3. 抬起/挥爪/捂脸小手（带填充遮挡身体边缘） */
    if (l_lift > 0.08f || shy > 0.08f) {
        cpet_cat_fpt_t sh, tp;
        if (l_lift <= 0.48f) {
            float u = l_lift / 0.48f;
            sh = (cpet_cat_fpt_t){ cat_lerpf(-32.0f, -40.0f, u) + sway * 0.4f,
                                   cat_lerpf(44.0f, 30.0f, u) + by };
            tp = (cpet_cat_fpt_t){ cat_lerpf(-34.0f, -56.0f, u) + sway * 0.3f,
                                   cat_lerpf(50.0f, 17.0f, u) + by };
        } else {
            float u = (l_lift - 0.48f) / 0.52f;
            sh = (cpet_cat_fpt_t){ cat_lerpf(-40.0f, -38.0f, u) + sway * 0.4f,
                                   cat_lerpf(30.0f, 27.0f, u) + by };
            tp = (cpet_cat_fpt_t){ cat_lerpf(-56.0f, -54.0f, u) + sway * 0.3f,
                                   cat_lerpf(17.0f, 6.0f, u) + by };
        }
        if (shy > 0.1f) {
            cpet_cat_fpt_t shy_sh = cat_xform_head((cpet_cat_fpt_t){ -30.0f, 24.0f },
                                                   tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
            cpet_cat_fpt_t shy_tp = cat_xform_head((cpet_cat_fpt_t){ -15.5f, 3.0f },
                                                   tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
            sh.x = cat_lerpf(sh.x, shy_sh.x, shy);
            sh.y = cat_lerpf(sh.y, shy_sh.y, shy);
            tp.x = cat_lerpf(tp.x, shy_tp.x, shy);
            tp.y = cat_lerpf(tp.y, shy_tp.y, shy);
        } else {
            sh = cat_xform_body(sh, sx, sy, by, 0.0f);
            tp = cat_xform_body(tp, sx, sy, by, 0.0f);
        }
        cat_draw_filled_u_paw(cat, draw_ctx, ox, oy, sh, tp, 5.4f, lw_main);
    }

    if (r_lift > 0.08f || shy > 0.08f) {
        float wave_dx = sinf(cat->time_sec * 6.8f) * 8.5f * p->paw_r_wave * r_lift;
        float wave_dy = cosf(cat->time_sec * 6.8f) * 3.0f * p->paw_r_wave * r_lift;
        cpet_cat_fpt_t sh, tp;
        if (r_lift <= 0.48f) {
            float u = r_lift / 0.48f;
            sh = (cpet_cat_fpt_t){ cat_lerpf(32.0f, 40.0f, u) + sway * 0.4f,
                                   cat_lerpf(44.0f, 30.0f, u) + by };
            tp = (cpet_cat_fpt_t){ cat_lerpf(34.0f, 56.0f, u) + sway * 0.4f + wave_dx,
                                   cat_lerpf(50.0f, 17.0f, u) + by + wave_dy };
        } else if (r_lift <= 0.72f) {
            float u = (r_lift - 0.48f) / 0.24f;
            sh = (cpet_cat_fpt_t){ cat_lerpf(40.0f, 30.0f, u) + sway * 0.4f,
                                   cat_lerpf(30.0f, 36.0f, u) + by };
            tp = (cpet_cat_fpt_t){ cat_lerpf(56.0f, 16.0f, u) + sway * 0.4f + wave_dx,
                                   cat_lerpf(17.0f, 15.5f, u) + by + wave_dy };
        } else {
            float u = (r_lift - 0.72f) / 0.28f;
            sh = (cpet_cat_fpt_t){ cat_lerpf(30.0f, 38.0f, u) + sway * 0.45f,
                                   cat_lerpf(36.0f, 27.0f, u) + by };
            tp = (cpet_cat_fpt_t){ cat_lerpf(16.0f, 55.0f, u) + sway * 0.45f + wave_dx,
                                   cat_lerpf(15.5f, 6.0f, u) + by + wave_dy };
        }
        if (shy > 0.1f) {
            cpet_cat_fpt_t shy_sh = cat_xform_head((cpet_cat_fpt_t){ 30.0f, 24.0f },
                                                   tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
            cpet_cat_fpt_t shy_tp = cat_xform_head((cpet_cat_fpt_t){ 15.5f, 3.0f },
                                                   tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
            sh.x = cat_lerpf(sh.x, shy_sh.x, shy);
            sh.y = cat_lerpf(sh.y, shy_sh.y, shy);
            tp.x = cat_lerpf(tp.x, shy_tp.x, shy);
            tp.y = cat_lerpf(tp.y, shy_tp.y, shy);
        } else {
            sh = cat_xform_body(sh, sx, sy, by, 0.0f);
            tp = cat_xform_body(tp, sx, sy, by, 0.0f);
        }
        cat_draw_filled_u_paw(cat, draw_ctx, ox, oy, sh, tp, 5.4f, lw_main);
    }
}

static void cat_draw_ahoge_layer(const cpet_line_cat_t *cat, lv_draw_ctx_t *draw_ctx,
                                 lv_coord_t ox, lv_coord_t oy,
                                 float sx, float sy, float by, float sway, float tilt,
                                 lv_coord_t lw_thin)
{
    if (!cat->ahoge_enabled) return;
    const cpet_cat_render_t *p = &cat->cur;
    cpet_cat_fpt_t root = { 0.0f, -33.0f };
    float ang = cat->sp_ahoge_ang.pos;
    float spin = p->ahoge_spin;

    /* 思考态时呆毛尖端小卷环摆动 */
    float loop_x = sinf(cat->time_sec * 5.2f) * 6.5f * spin;
    float loop_y = cosf(cat->time_sec * 5.2f) * 3.5f * spin;

    cpet_cat_fpt_t c1 = cat_rot_around((cpet_cat_fpt_t){  4.5f + loop_x * 0.3f, -45.5f }, root, ang);
    cpet_cat_fpt_t c2 = cat_rot_around((cpet_cat_fpt_t){ -3.5f + loop_x * 0.7f, -55.0f + loop_y }, root, ang);
    cpet_cat_fpt_t c3 = cat_rot_around((cpet_cat_fpt_t){  8.0f + loop_x,        -58.5f + loop_y }, root, ang);

    lv_point_t pts[10];
    cpet_cat_fpt_t tip_local = root;
    for (int i = 0; i < 10; i++) {
        cpet_cat_fpt_t c = cat_cubic(root, c1, c2, c3, (float)i / 9.0f);
        cpet_cat_fpt_t x = cat_xform_head(c, tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
        if (i == 9) tip_local = cat_to_local_f(cat, x);
        pts[i] = cat_vec_to_screen(cat, x, ox, oy);
    }

    lv_draw_line_dsc_t ad;
    lv_draw_line_dsc_init(&ad);
    ad.round_start = 1;
    ad.round_end = 1;
    if (cat_color_luma(cat->palette.body_hex) > 85u) {
        /* 浅色/有色猫在纯黑 OLED 上用描边+毛色双层绘制，防止深色呆毛隐没于黑底 */
        ad.color = lv_color_hex(cat->palette.stroke_hex);
        ad.width = (lv_coord_t)(lw_thin + 3);
        cat_stroke_pts(draw_ctx, pts, 10, &ad);
        ad.color = lv_color_hex(cat->palette.body_hex);
        ad.width = lw_thin;
        cat_stroke_pts(draw_ctx, pts, 10, &ad);
    } else {
        ad.color = lv_color_hex(cat->palette.stroke_hex);
        ad.width = lw_thin;
        cat_stroke_pts(draw_ctx, pts, 10, &ad);
    }

    /* 呆毛顶端微光呼吸光点 */
    float glow = 0.85f + 0.15f * sinf(cat->time_sec * 3.6f);
    float r_tip = 2.6f * cat->scale * glow;
    cat_draw_circle_f(draw_ctx, tip_local.x + (float)ox, tip_local.y + (float)oy,
                      r_tip * 1.9f, r_tip * 1.9f, cat->palette.accent_hex, 75);
    cat_draw_circle_f(draw_ctx, tip_local.x + (float)ox, tip_local.y + (float)oy,
                      r_tip, r_tip, cat->palette.accent_hex, LV_OPA_COVER);
}

static void cat_draw_star(const cpet_line_cat_t *cat, lv_draw_ctx_t *draw_ctx,
                          lv_coord_t ox, lv_coord_t oy,
                          float fx, float fy, float r, uint32_t hex, lv_coord_t lw, lv_opa_t opa)
{
    float ri = r * 0.28f;
    static const float dirs[8][2] = {
        { 0.0f, -1.0f }, {  0.7f, -0.7f }, {  1.0f,  0.0f }, {  0.7f,  0.7f },
        { 0.0f,  1.0f }, { -0.7f,  0.7f }, { -1.0f,  0.0f }, { -0.7f, -0.7f }
    };
    lv_point_t pts[9];
    for (int i = 0; i < 8; i++) {
        float mag = (i % 2 == 0) ? r : ri;
        pts[i] = cat_vec_to_screen(cat, (cpet_cat_fpt_t){ fx + dirs[i][0] * mag, fy + dirs[i][1] * mag }, ox, oy);
    }
    pts[8] = pts[0];
    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.color = lv_color_hex(hex);
    dsc.width = lw;
    dsc.opa = opa;
    dsc.round_start = 1;
    dsc.round_end = 1;
    cat_stroke_pts(draw_ctx, pts, 9, &dsc);
}

static void cat_draw_arc_pts(const cpet_line_cat_t *cat, lv_draw_ctx_t *draw_ctx,
                             lv_coord_t ox, lv_coord_t oy,
                             float acx, float acy, float r, float deg_s, float deg_e,
                             bool use_head, float sx, float sy, float by, float sway, float tilt,
                             uint32_t hex, lv_coord_t lw, lv_opa_t opa)
{
    const cpet_cat_render_t *p = &cat->cur;
    lv_point_t pts[13];
    for (int i = 0; i < 13; i++) {
        float t = (float)i / 12.0f;
        float a = (deg_s + (deg_e - deg_s) * t) * CPET_CAT_DEG2RAD;
        cpet_cat_fpt_t v = { acx + r * cosf(a), acy + r * sinf(a) };
        if (use_head) {
            v = cat_xform_head(v, tilt, p->head_dx, p->head_dy, sx, sy, by, sway);
        }
        pts[i] = cat_vec_to_screen(cat, v, ox, oy);
    }
    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.color = lv_color_hex(hex);
    dsc.width = lw;
    dsc.opa = opa;
    dsc.round_start = 1;
    dsc.round_end = 1;
    cat_stroke_pts(draw_ctx, pts, 13, &dsc);
}

static void cat_draw_fx_layer(const cpet_line_cat_t *cat, lv_draw_ctx_t *draw_ctx,
                              lv_coord_t ox, lv_coord_t oy,
                              float sx, float sy, float by, float sway, float tilt,
                              lv_coord_t lw_thin)
{
    lv_opa_t base_opa = (lv_opa_t)cat_clampf(cat->fx_alpha * 255.0f, 0.0f, 255.0f);
    if (base_opa < 12) return;

    float t = cat->time_sec;
    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.width = lw_thin;
    dsc.opa = base_opa;
    dsc.round_start = 1;
    dsc.round_end = 1;

    switch (cat->fx_cur) {
    case CPET_CAT_FX_SPARKLE:
    case CPET_CAT_FX_CHEER: {
        float s1 = 9.0f + 2.0f * sinf(t * 4.5f);
        float s2 = 7.5f + 1.8f * cosf(t * 4.5f);
        cat_draw_star(cat, draw_ctx, ox, oy, -64.0f, -54.0f + sinf(t * 3.0f) * 2.5f,
                      s1, CAT_COL_AMBER, lw_thin, base_opa);
        cat_draw_star(cat, draw_ctx, ox, oy,  66.0f, -44.0f + cosf(t * 3.2f) * 2.5f,
                      s2, CAT_COL_AMBER, lw_thin, base_opa);
        if (cat->fx_cur == CPET_CAT_FX_CHEER) {
            cat_draw_star(cat, draw_ctx, ox, oy, -56.0f, -18.0f + cosf(t * 4.0f) * 2.0f,
                          5.5f, CAT_COL_CYAN, lw_thin, base_opa);
            cat_draw_star(cat, draw_ctx, ox, oy,  58.0f, -16.0f + sinf(t * 4.0f) * 2.0f,
                          5.5f, CAT_COL_CYAN, lw_thin, base_opa);
        } else {
            dsc.color = lv_color_hex(CAT_COL_CYAN);
            dsc.opa = (lv_opa_t)(base_opa * 3 / 4);
            lv_point_t h1 = cat_vec_to_screen(cat, (cpet_cat_fpt_t){ 50.0f, -66.0f }, ox, oy);
            lv_point_t h2 = cat_vec_to_screen(cat, (cpet_cat_fpt_t){ 58.0f, -66.0f }, ox, oy);
            lv_point_t v1 = cat_vec_to_screen(cat, (cpet_cat_fpt_t){ 54.0f, -70.0f }, ox, oy);
            lv_point_t v2 = cat_vec_to_screen(cat, (cpet_cat_fpt_t){ 54.0f, -62.0f }, ox, oy);
            lv_draw_line(draw_ctx, &dsc, &h1, &h2);
            lv_draw_line(draw_ctx, &dsc, &v1, &v2);
        }
        break;
    }

    case CPET_CAT_FX_WAVE: {
        for (int i = 0; i < 3; i++) {
            float pulse = 0.55f + 0.45f * sinf(t * 5.0f - (float)i * 1.1f);
            float r = 13.0f + (float)i * 8.0f;
            cat_draw_arc_pts(cat, draw_ctx, ox, oy, 55.0f, -20.0f, r, -38.0f, 38.0f,
                             false, sx, sy, by, sway, tilt,
                             CAT_COL_CYAN, lw_thin, (lv_opa_t)(base_opa * pulse));
        }
        break;
    }

    case CPET_CAT_FX_THINK_RING: {
        float bob = sinf(t * 2.4f) * 2.0f;
        cat_draw_arc_pts(cat, draw_ctx, ox, oy, 64.0f, -54.0f + bob, 14.0f, -110.0f, 75.0f,
                         false, sx, sy, by, sway, tilt,
                         CAT_COL_CYAN, lw_thin, (lv_opa_t)(base_opa * 2 / 3));
        static const cpet_cat_fpt_t qm[7] = {
            { 59.5f, -59.0f }, { 62.0f, -63.0f }, { 67.0f, -63.0f },
            { 69.5f, -59.0f }, { 67.0f, -54.0f }, { 64.0f, -51.5f }, { 64.0f, -48.0f }
        };
        lv_point_t qpts[7];
        for (int i = 0; i < 7; i++) {
            qpts[i] = cat_vec_to_screen(cat, (cpet_cat_fpt_t){ qm[i].x, qm[i].y + bob }, ox, oy);
        }
        dsc.color = lv_color_hex(CAT_COL_CYAN);
        cat_stroke_pts(draw_ctx, qpts, 7, &dsc);
        cpet_cat_fpt_t d1 = cat_to_local_f(cat, (cpet_cat_fpt_t){ 64.0f, -43.0f + bob });
        cpet_cat_fpt_t d2 = cat_to_local_f(cat, (cpet_cat_fpt_t){ 48.0f, -35.0f + bob * 0.6f });
        cat_draw_circle_f(draw_ctx, d1.x + (float)ox, d1.y + (float)oy,
                          1.8f * cat->scale, 1.8f * cat->scale, CAT_COL_CYAN, base_opa);
        cat_draw_circle_f(draw_ctx, d2.x + (float)ox, d2.y + (float)oy,
                          2.2f * cat->scale, 2.2f * cat->scale, CAT_COL_CYAN,
                          (lv_opa_t)(base_opa * 3 / 4));
        break;
    }

    case CPET_CAT_FX_ZZZ: {
        for (int k = 0; k < 2; k++) {
            float ph = fmodf(t * 0.42f + (float)k * 0.48f, 1.0f);
            float zx = 48.0f + ph * 22.0f;
            float zy = -24.0f - ph * 34.0f;
            float sz = 5.2f + ph * 3.8f;
            float fade = 0.45f + 0.55f * sinf(CPET_CAT_PI * ph);
            lv_point_t zpts[4] = {
                cat_vec_to_screen(cat, (cpet_cat_fpt_t){ zx - sz, zy - sz }, ox, oy),
                cat_vec_to_screen(cat, (cpet_cat_fpt_t){ zx + sz, zy - sz }, ox, oy),
                cat_vec_to_screen(cat, (cpet_cat_fpt_t){ zx - sz, zy + sz }, ox, oy),
                cat_vec_to_screen(cat, (cpet_cat_fpt_t){ zx + sz, zy + sz }, ox, oy),
            };
            dsc.color = lv_color_hex((k == 0) ? CAT_COL_CYAN : CAT_COL_MUTED);
            dsc.opa = (lv_opa_t)(base_opa * fade);
            cat_stroke_pts(draw_ctx, zpts, 4, &dsc);
        }
        break;
    }

    case CPET_CAT_FX_NOTE: {
        uint32_t hp_col = (cat->palette_id == CPET_CAT_PAL_CREAM || cat->palette_id == CPET_CAT_PAL_ORANGE)
                          ? cat->palette.stroke_hex : CAT_COL_CYAN;
        cat_draw_arc_pts(cat, draw_ctx, ox, oy, 0.0f, -12.0f, 54.0f, -145.0f, -35.0f,
                         true, sx, sy, by, sway, tilt, hp_col, (lv_coord_t)(lw_thin + 1), base_opa);
        cat_draw_arc_pts(cat, draw_ctx, ox, oy, -47.0f, -4.0f, 10.5f, 105.0f, 255.0f,
                         true, sx, sy, by, sway, tilt, hp_col, (lv_coord_t)(lw_thin + 1), base_opa);
        cat_draw_arc_pts(cat, draw_ctx, ox, oy,  47.0f, -4.0f, 10.5f, -75.0f, 75.0f,
                         true, sx, sy, by, sway, tilt, hp_col, (lv_coord_t)(lw_thin + 1), base_opa);

        float nbob = sinf(t * 4.2f) * 3.5f;
        float nx = 68.0f, ny = -44.0f + nbob;
        lv_point_t npts[4] = {
            cat_vec_to_screen(cat, (cpet_cat_fpt_t){ nx, ny }, ox, oy),
            cat_vec_to_screen(cat, (cpet_cat_fpt_t){ nx, ny - 15.0f }, ox, oy),
            cat_vec_to_screen(cat, (cpet_cat_fpt_t){ nx + 8.0f, ny - 10.0f }, ox, oy),
            cat_vec_to_screen(cat, (cpet_cat_fpt_t){ nx + 6.0f, ny - 5.5f }, ox, oy),
        };
        dsc.color = lv_color_hex(CAT_COL_AMBER);
        cat_stroke_pts(draw_ctx, npts, 4, &dsc);
        cpet_cat_fpt_t nd = cat_to_local_f(cat, (cpet_cat_fpt_t){ nx - 2.5f, ny + 0.5f });
        cat_draw_circle_f(draw_ctx, nd.x + (float)ox, nd.y + (float)oy,
                          3.2f * cat->scale, 2.6f * cat->scale, CAT_COL_AMBER, base_opa);
        break;
    }

    default:
        break;
    }
}

static void cat_draw_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_DRAW_MAIN) return;
    lv_obj_t *obj = lv_event_get_target(e);
    cpet_line_cat_t *cat = (cpet_line_cat_t *)lv_event_get_user_data(e);
    if (!cat || !cat->initialized) return;

    lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
    if (!draw_ctx) return;

    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    lv_coord_t ox = coords.x1;
    lv_coord_t oy = coords.y1;

    lv_coord_t lw_main = (cat->scale >= 1.15f) ? 4 : ((cat->scale >= 0.72f) ? 3 : 2);
    lv_coord_t lw_thin = (cat->scale >= 1.15f) ? 3 : 2;
    lv_coord_t lw_face = lw_thin;

    float sx, sy, by, sway, tilt;
    cat_get_eff_motion(cat, &sx, &sy, &by, &sway, &tilt);

    lv_draw_line_dsc_t ld;
    lv_draw_line_dsc_init(&ld);
    ld.color = lv_color_hex(cat->palette.stroke_hex);
    ld.width = lw_main;
    ld.round_start = 1;
    ld.round_end = 1;

    /* 1. 尾巴（身体后方） */
    cat_draw_tail_layer(cat, draw_ctx, ox, oy, lw_main);

    /* 2. 糯米团子身体：柔和底色填充 + 圆头外粗描边（最后 1 点为内部搭接桥，不描边） */
    cat_fill_poly_f(draw_ctx, cat->poly_body, cat->poly_body_cnt, ox, oy, cat->palette.body_hex);
    if (cat->poly_body_cnt > 1) {
        cat_stroke_poly_f(draw_ctx, cat->poly_body, (uint16_t)(cat->poly_body_cnt - 1), ox, oy, &ld);
    }

    /* 3. 头部与双耳：底色覆盖颈部接缝 + 外轮廓（下颚留萌系连体豁口） */
    cat_fill_poly_f(draw_ctx, cat->poly_head, cat->poly_head_cnt, ox, oy, cat->palette.body_hex);
    cat_stroke_poly_f(draw_ctx, cat->poly_head, cat->poly_head_cnt, ox, oy, &ld);

    /* 4. 耳内微光折线 + 霓虹耳尖 + 橘猫额头虎纹 */
    cat_draw_head_details(cat, draw_ctx, ox, oy, sx, sy, by, sway, tilt, lw_main, lw_thin);

    /* 5. 五官与珊瑚腮红 */
    cat_draw_face_layer(cat, draw_ctx, ox, oy, sx, sy, by, sway, tilt, lw_thin, lw_face);

    /* 6. 揣手爪 / 短脚 / 抬爪与捂脸手 */
    cat_draw_paws_layer(cat, draw_ctx, ox, oy, sx, sy, by, sway, tilt, lw_main);

    /* 7. 头顶随惯性与情绪摇摆的小呆毛 */
    cat_draw_ahoge_layer(cat, draw_ctx, ox, oy, sx, sy, by, sway, tilt, lw_thin);

    /* 8. 氛围线稿特效 */
    cat_draw_fx_layer(cat, draw_ctx, ox, oy, sx, sy, by, sway, tilt, lw_thin);
}

/* ── 指令解析辅助（紧凑查表，零 malloc） ── */

typedef struct {
    const char *name;
    uint8_t     val;
} cat_kw_t;

static int cat_lookup_kw(const cat_kw_t *tbl, size_t n, const char *s, int def)
{
    for (size_t i = 0; i < n; i++) {
        if (cat_streq_ci(tbl[i].name, s)) return (int)tbl[i].val;
    }
    return def;
}

static int cat_parse_floats(const char *val, float *out, int max_n)
{
    int cnt = 0;
    const char *p = val;
    while (*p && cnt < max_n) {
        while (*p == ' ' || *p == '[' || *p == ']' || *p == ',') p++;
        if (!*p) break;
        char *endp = NULL;
        float f = strtof(p, &endp);
        if (endp == p) break;
        out[cnt++] = f;
        p = endp;
    }
    return cnt;
}

/* ── 公开 API ── */

void cpet_line_cat_init(cpet_line_cat_t *cat, lv_obj_t *parent, lv_coord_t w, lv_coord_t h)
{
    if (!cat || !parent) return;
    memset(cat, 0, sizeof(*cat));

    cat->w = (w > 40) ? w : 200;
    cat->h = (h > 40) ? h : 200;
    lv_coord_t min_dim = (cat->w < cat->h) ? cat->w : cat->h;
    cat->scale = (float)min_dim / 214.0f;
    cat->cx = (float)cat->w * 0.5f + 2.0f * cat->scale;
    cat->cy = (float)cat->h * 0.55f;

    cat->palette_id = CPET_CAT_PAL_CREAM;
    cat->palette    = s_palettes[CPET_CAT_PAL_CREAM];

    cat->root = lv_obj_create(parent);
    lv_obj_remove_style_all(cat->root);
    lv_obj_set_size(cat->root, cat->w, cat->h);
    lv_obj_clear_flag(cat->root, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(cat->root, cat_draw_event_cb, LV_EVENT_DRAW_MAIN, cat);

    cat_spring_init(&cat->sp_squash_x,  1.05f, 240.0f, 13.5f);
    cat_spring_init(&cat->sp_squash_y,  0.95f, 240.0f, 13.5f);
    cat_spring_init(&cat->sp_bounce_y,  0.0f,  220.0f, 14.0f);
    cat_spring_init(&cat->sp_head_tilt, 0.0f,  190.0f, 15.0f);
    cat_spring_init(&cat->sp_ahoge_ang, 0.0f,  160.0f, 8.5f);
    cat_spring_init(&cat->sp_sway_x,    0.0f,  180.0f, 14.0f);

    cat->state            = CPET_CAT_IDLE_LOAF;
    cat->fx_cur           = CPET_CAT_FX_NONE;
    cat->ahoge_enabled    = false;
    cat->blink_timer      = 2.6f;
    cat->ear_twitch_timer = 3.8f;
    cat->damp_rate        = 10.0f;

    cat_pose_for_state(CPET_CAT_IDLE_LOAF, &cat->target_pose, false);
    cat_sync_pose_to_render(cat);
    cat->cur = cat->target;
    cat->sp_squash_x.pos = cat->sp_squash_x.target;
    cat->sp_squash_y.pos = cat->sp_squash_y.target;
    cat->sp_bounce_y.pos = cat->sp_bounce_y.target;
    cat->sp_head_tilt.pos = cat->sp_head_tilt.target;
    cat->initialized = true;

    cat_rebuild_contours(cat);
}

cpet_line_cat_t *cpet_line_cat_create(lv_obj_t *parent, lv_coord_t w, lv_coord_t h)
{
    if (!parent) return NULL;
    cpet_line_cat_t *cat = (cpet_line_cat_t *)calloc(1, sizeof(cpet_line_cat_t));
    if (!cat) return NULL;
    cpet_line_cat_init(cat, parent, w, h);
    return cat;
}

void cpet_line_cat_deinit(cpet_line_cat_t *cat)
{
    if (!cat || !cat->initialized) return;
    if (cat->root && lv_obj_is_valid(cat->root)) {
        lv_obj_del(cat->root);
    }
    cat->root = NULL;
    cat->initialized = false;
}

void cpet_line_cat_destroy(cpet_line_cat_t *cat)
{
    if (!cat) return;
    cpet_line_cat_deinit(cat);
    free(cat);
}

void cpet_line_cat_set_palette(cpet_line_cat_t *cat, cpet_cat_palette_id_t palette_id)
{
    if (!cat || !cat->initialized) return;
    if ((int)palette_id < 0 || palette_id >= CPET_CAT_PAL_CUSTOM) {
        palette_id = CPET_CAT_PAL_CREAM;
    }
    cat->palette_id = palette_id;
    cat->palette = s_palettes[palette_id];
    if (cat->root) lv_obj_invalidate(cat->root);
}

void cpet_line_cat_set_custom_colors(cpet_line_cat_t *cat,
                                     uint32_t body_hex,
                                     uint32_t stroke_hex,
                                     uint32_t accent_hex)
{
    if (!cat || !cat->initialized) return;
    cat->palette_id = CPET_CAT_PAL_CUSTOM;
    cat->palette.body_hex    = body_hex & 0xFFFFFFu;
    cat->palette.stroke_hex  = stroke_hex & 0xFFFFFFu;
    cat->palette.accent_hex  = accent_hex & 0xFFFFFFu;
    cat->palette.blush_hex   = (cat_color_luma(body_hex) > 150u) ? 0xF45B69u : 0xFB7185u;
    cat->palette.stripe_hex  = stroke_hex & 0xFFFFFFu;
    cat->palette.has_stripes = false;
    cat->palette.neon_eartip = (cat_color_luma(body_hex) < 40u && accent_hex != 0x38BDF8u);
    if (cat->root) lv_obj_invalidate(cat->root);
}

void cpet_line_cat_get_palette(const cpet_line_cat_t *cat, cpet_cat_palette_t *out_pal)
{
    if (!cat || !out_pal) return;
    *out_pal = cat->palette;
}

const char *cpet_line_cat_palette_name(cpet_cat_palette_id_t palette_id)
{
    static const char *const names[CPET_CAT_PAL_COUNT] = {
        "MIDNIGHT", "CREAM", "ORANGE", "MIST", "NEON", "CUSTOM"
    };
    if ((int)palette_id >= 0 && palette_id < CPET_CAT_PAL_COUNT) return names[palette_id];
    return "MIDNIGHT";
}

void cpet_line_cat_set_state(cpet_line_cat_t *cat, cpet_cat_state_t state)
{
    if (!cat || !cat->initialized) return;
    if ((int)state < 0 || state >= CPET_CAT_STATE_COUNT) {
        state = CPET_CAT_IDLE_LOAF;
    }
    cpet_cat_state_t prev = cat->state;
    cat->state = state;
    cat->damp_rate = 10.5f;
    if (prev != state && (state == CPET_CAT_HAPPY || state == CPET_CAT_CHEER)) {
        cat->jump_phase = 0.05f;
    }
    cat_pose_for_state(state, &cat->target_pose, cat->ahoge_enabled);
    cat_sync_pose_to_render(cat);
}

cpet_cat_state_t cpet_line_cat_get_state(const cpet_line_cat_t *cat)
{
    return cat ? cat->state : CPET_CAT_IDLE_LOAF;
}

void cpet_line_cat_poke(cpet_line_cat_t *cat)
{
    if (!cat || !cat->initialized) return;
    cpet_line_cat_set_state(cat, CPET_CAT_POKE);
    /* 向二阶弹簧注入 Q 弹压扁与回弹速度脉冲 */
    cat->sp_squash_x.vel  += 5.2f;
    cat->sp_squash_y.vel  -= 5.2f;
    cat->sp_bounce_y.vel  += 40.0f;
    cat->sp_head_tilt.vel += 120.0f;
    cat->sp_ahoge_ang.vel -= 380.0f;
}

void cpet_line_cat_set_pose(cpet_line_cat_t *cat, const cpet_cat_pose_t *pose, uint32_t transition_ms)
{
    if (!cat || !cat->initialized || !pose || pose->mask == 0) return;
    uint32_t m = pose->mask;

    if (m & CPET_POSE_HEAD_TILT)   cat->target_pose.head_tilt_deg = pose->head_tilt_deg;
    if (m & CPET_POSE_BODY_OFFSET) cat->target_pose.body_offset_y = pose->body_offset_y;
    if (m & CPET_POSE_BREATH_RATE) cat->target_pose.breath_rate   = pose->breath_rate;
    if (m & CPET_POSE_EAR_L)       cat->target_pose.ear_l_deg     = pose->ear_l_deg;
    if (m & CPET_POSE_EAR_R)       cat->target_pose.ear_r_deg     = pose->ear_r_deg;
    if (m & CPET_POSE_EYE_SHAPE)   cat->target_pose.eye_shape     = pose->eye_shape;
    if (m & CPET_POSE_EYE_OPEN)    cat->target_pose.eye_open      = pose->eye_open;
    if (m & CPET_POSE_GAZE) {
        cat->target_pose.gaze_x = pose->gaze_x;
        cat->target_pose.gaze_y = pose->gaze_y;
    }
    if (m & CPET_POSE_MOUTH_SHAPE) cat->target_pose.mouth_shape   = pose->mouth_shape;
    if (m & CPET_POSE_TAIL) {
        cat->target_pose.tail_lift     = pose->tail_lift;
        cat->target_pose.tail_wag_amp  = pose->tail_wag_amp;
        cat->target_pose.tail_wag_freq = pose->tail_wag_freq;
    }
    if (m & CPET_POSE_PAW_R) {
        cat->target_pose.paw_r_lift = pose->paw_r_lift;
        cat->target_pose.paw_r_wave = pose->paw_r_wave;
    }
    if (m & CPET_POSE_PAW_L) cat->target_pose.paw_l_lift = pose->paw_l_lift;
    if (m & CPET_POSE_FX)    cat->target_pose.fx_type    = pose->fx_type;
    if (m & CPET_POSE_SQUASH) {
        cat->target_pose.squash_x = pose->squash_x;
        cat->target_pose.squash_y = pose->squash_y;
    }
    if (m & CPET_POSE_AHOGE) cat->target_pose.ahoge_enabled = pose->ahoge_enabled;

    cat_sync_pose_to_render(cat);

    if (transition_ms == 0) {
        cat->cur = cat->target;
        cat->sp_squash_x.pos  = cat->sp_squash_x.target;  cat->sp_squash_x.vel  = 0.0f;
        cat->sp_squash_y.pos  = cat->sp_squash_y.target;  cat->sp_squash_y.vel  = 0.0f;
        cat->sp_bounce_y.pos  = cat->sp_bounce_y.target;  cat->sp_bounce_y.vel  = 0.0f;
        cat->sp_head_tilt.pos = cat->sp_head_tilt.target; cat->sp_head_tilt.vel = 0.0f;
        cat->sp_sway_x.pos    = cat->sp_sway_x.target;    cat->sp_sway_x.vel    = 0.0f;
        cat->fx_cur = cat->target_pose.fx_type;
        cat->fx_alpha = (cat->fx_cur == CPET_CAT_FX_NONE) ? 0.0f : 1.0f;
        cat_rebuild_contours(cat);
        if (cat->root) lv_obj_invalidate(cat->root);
    } else {
        float sec = (float)transition_ms * 0.001f;
        cat->damp_rate = cat_clampf(3.0f / sec, 2.0f, 30.0f);
    }
}

void cpet_line_cat_get_pose(const cpet_line_cat_t *cat, cpet_cat_pose_t *out_pose)
{
    if (!cat || !out_pose) return;
    *out_pose = cat->target_pose;
}

void cpet_line_cat_set_head(cpet_line_cat_t *cat, float tilt_deg, float gaze_x, float gaze_y)
{
    cpet_cat_pose_t p = { .mask = CPET_POSE_HEAD_TILT | CPET_POSE_GAZE,
                          .head_tilt_deg = tilt_deg, .gaze_x = gaze_x, .gaze_y = gaze_y };
    cpet_line_cat_set_pose(cat, &p, 220);
}

void cpet_line_cat_set_ears(cpet_line_cat_t *cat, float l_deg, float r_deg)
{
    cpet_cat_pose_t p = { .mask = CPET_POSE_EAR_L | CPET_POSE_EAR_R,
                          .ear_l_deg = l_deg, .ear_r_deg = r_deg };
    cpet_line_cat_set_pose(cat, &p, 180);
}

void cpet_line_cat_set_eyes(cpet_line_cat_t *cat, cpet_cat_eye_t shape, float open_amt)
{
    cpet_cat_pose_t p = { .mask = CPET_POSE_EYE_SHAPE | CPET_POSE_EYE_OPEN,
                          .eye_shape = shape, .eye_open = open_amt };
    cpet_line_cat_set_pose(cat, &p, 160);
}

void cpet_line_cat_set_mouth(cpet_line_cat_t *cat, cpet_cat_mouth_t shape)
{
    cpet_cat_pose_t p = { .mask = CPET_POSE_MOUTH_SHAPE, .mouth_shape = shape };
    cpet_line_cat_set_pose(cat, &p, 150);
}

void cpet_line_cat_set_tail(cpet_line_cat_t *cat, float lift, float amp, float freq)
{
    cpet_cat_pose_t p = { .mask = CPET_POSE_TAIL,
                          .tail_lift = lift, .tail_wag_amp = amp, .tail_wag_freq = freq };
    cpet_line_cat_set_pose(cat, &p, 260);
}

void cpet_line_cat_set_paw(cpet_line_cat_t *cat, float right_lift, float wave_amp)
{
    cpet_cat_pose_t p = { .mask = CPET_POSE_PAW_R, .paw_r_lift = right_lift, .paw_r_wave = wave_amp };
    cpet_line_cat_set_pose(cat, &p, 220);
}

void cpet_line_cat_set_paws(cpet_line_cat_t *cat, float left_lift, float right_lift, float right_wave)
{
    cpet_cat_pose_t p = { .mask = CPET_POSE_PAW_L | CPET_POSE_PAW_R,
                          .paw_l_lift = left_lift, .paw_r_lift = right_lift, .paw_r_wave = right_wave };
    cpet_line_cat_set_pose(cat, &p, 220);
}

void cpet_line_cat_set_squash(cpet_line_cat_t *cat, float sx, float sy)
{
    cpet_cat_pose_t p = { .mask = CPET_POSE_SQUASH, .squash_x = sx, .squash_y = sy };
    cpet_line_cat_set_pose(cat, &p, 180);
}

void cpet_line_cat_set_ahoge(cpet_line_cat_t *cat, bool enabled)
{
    if (cat) cat->ahoge_enabled = enabled;
    cpet_cat_pose_t p = { .mask = CPET_POSE_AHOGE, .ahoge_enabled = enabled };
    cpet_line_cat_set_pose(cat, &p, 120);
}

void cpet_line_cat_set_fx(cpet_line_cat_t *cat, cpet_cat_fx_t fx_type)
{
    cpet_cat_pose_t p = { .mask = CPET_POSE_FX, .fx_type = fx_type };
    cpet_line_cat_set_pose(cat, &p, 180);
}

bool cpet_line_cat_apply_cmd(cpet_line_cat_t *cat, const char *kv_or_json)
{
    if (!cat || !cat->initialized || !kv_or_json) return false;

    static const cat_kw_t eye_tbl[] = {
        { "normal", CPET_CAT_EYE_NORMAL }, { "happy", CPET_CAT_EYE_HAPPY },
        { "smile", CPET_CAT_EYE_HAPPY },   { "half", CPET_CAT_EYE_HALF },
        { "sleepy", CPET_CAT_EYE_HALF },   { "focus", CPET_CAT_EYE_FOCUS },
        { "squint", CPET_CAT_EYE_FOCUS },  { "curious", CPET_CAT_EYE_CURIOUS },
        { "closed", CPET_CAT_EYE_CLOSED }, { "close", CPET_CAT_EYE_CLOSED },
        { "shy", CPET_CAT_EYE_SHY },
    };
    static const cat_kw_t mouth_tbl[] = {
        { "w", CPET_CAT_MOUTH_W },         { "smile", CPET_CAT_MOUTH_SMILE },
        { "talk", CPET_CAT_MOUTH_TALK },   { "speak", CPET_CAT_MOUTH_TALK },
        { "pout", CPET_CAT_MOUTH_POUT },   { "yawn", CPET_CAT_MOUTH_YAWN },
    };
    static const cat_kw_t fx_tbl[] = {
        { "none", CPET_CAT_FX_NONE },           { "blush", CPET_CAT_FX_BLUSH },
        { "sparkle", CPET_CAT_FX_SPARKLE },     { "star", CPET_CAT_FX_SPARKLE },
        { "note", CPET_CAT_FX_NOTE },           { "music", CPET_CAT_FX_NOTE },
        { "wave", CPET_CAT_FX_WAVE },           { "sound", CPET_CAT_FX_WAVE },
        { "zzz", CPET_CAT_FX_ZZZ },             { "sleep", CPET_CAT_FX_ZZZ },
        { "think_ring", CPET_CAT_FX_THINK_RING }, { "think", CPET_CAT_FX_THINK_RING },
        { "cheer", CPET_CAT_FX_CHEER },
    };
    static const cat_kw_t pal_tbl[] = {
        { "midnight", CPET_CAT_PAL_MIDNIGHT }, { "black", CPET_CAT_PAL_MIDNIGHT },
        { "cream", CPET_CAT_PAL_CREAM },       { "white", CPET_CAT_PAL_CREAM },
        { "orange", CPET_CAT_PAL_ORANGE },     { "cheese", CPET_CAT_PAL_ORANGE },
        { "mist", CPET_CAT_PAL_MIST },         { "blue", CPET_CAT_PAL_MIST },
        { "neon", CPET_CAT_PAL_NEON },         { "cyber", CPET_CAT_PAL_NEON },
    };

    cpet_cat_pose_t pose;
    memset(&pose, 0, sizeof(pose));
    uint32_t trans_ms = 220;
    bool applied = false;

    const char *p = kv_or_json;
    while (*p) {
        while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' ||
                      *p == '{' || *p == '}' || *p == ';' || *p == ',' || *p == '"')) {
            p++;
        }
        if (!*p) break;

        char key[20];
        size_t ki = 0;
        while (*p && *p != '=' && *p != ':' && *p != '"' && *p != ';' && *p != '}') {
            if (*p != ' ' && ki + 1 < sizeof(key)) key[ki++] = (char)tolower((unsigned char)*p);
            p++;
        }
        key[ki] = '\0';
        while (*p == '"' || *p == ' ') p++;
        if (*p != '=' && *p != ':') {
            while (*p && *p != ';' && *p != ',') p++;
            continue;
        }
        p++;
        while (*p == ' ' || *p == '"') p++;

        char val[44];
        size_t vi = 0;
        bool in_bracket = false;
        while (*p && *p != ';' && *p != '}') {
            if (*p == '[') in_bracket = true;
            else if (*p == ']') in_bracket = false;
            else if (!in_bracket && *p == ',') {
                const char *nxt = p + 1;
                while (*nxt == ' ') nxt++;
                if (*nxt == '"' || isalpha((unsigned char)*nxt)) break;
            }
            if (*p != '"' && vi + 1 < sizeof(val)) val[vi++] = *p;
            p++;
        }
        while (vi > 0 && val[vi - 1] == ' ') vi--;
        val[vi] = '\0';

        float nums[3];
        int n = cat_parse_floats(val, nums, 3);
        if (strcmp(key, "state") == 0 || strcmp(key, "preset") == 0) {
            if (cat_streq_ci(val, "idle")) {
                cpet_line_cat_set_state(cat, CPET_CAT_IDLE_LOAF);
                applied = true;
            } else {
                for (int s = 0; s < CPET_CAT_STATE_COUNT; s++) {
                    if (cat_streq_ci(val, cpet_line_cat_state_name((cpet_cat_state_t)s))) {
                        cpet_line_cat_set_state(cat, (cpet_cat_state_t)s);
                        applied = true;
                        break;
                    }
                }
            }
        } else if (strcmp(key, "color") == 0 || strcmp(key, "palette") == 0) {
            int pal = cat_lookup_kw(pal_tbl, sizeof(pal_tbl) / sizeof(pal_tbl[0]), val, -1);
            if (pal >= 0) {
                cpet_line_cat_set_palette(cat, (cpet_cat_palette_id_t)pal);
                applied = true;
            }
        } else if (strcmp(key, "squash") == 0 && n >= 1) {
            pose.mask |= CPET_POSE_SQUASH;
            pose.squash_x = nums[0];
            pose.squash_y = (n >= 2) ? nums[1] : (2.0f - nums[0]);
            applied = true;
        } else if (strcmp(key, "ahoge") == 0) {
            pose.mask |= CPET_POSE_AHOGE;
            pose.ahoge_enabled = !(cat_streq_ci(val, "0") || cat_streq_ci(val, "false") ||
                                   cat_streq_ci(val, "off"));
            applied = true;
        } else if (strcmp(key, "tilt") == 0 && n >= 1) {
            pose.mask |= CPET_POSE_HEAD_TILT; pose.head_tilt_deg = nums[0]; applied = true;
        } else if (strcmp(key, "body_y") == 0 && n >= 1) {
            pose.mask |= CPET_POSE_BODY_OFFSET; pose.body_offset_y = nums[0]; applied = true;
        } else if (strcmp(key, "breath") == 0 && n >= 1) {
            pose.mask |= CPET_POSE_BREATH_RATE; pose.breath_rate = nums[0]; applied = true;
        } else if (strcmp(key, "ear_l") == 0 && n >= 1) {
            pose.mask |= CPET_POSE_EAR_L; pose.ear_l_deg = nums[0]; applied = true;
        } else if (strcmp(key, "ear_r") == 0 && n >= 1) {
            pose.mask |= CPET_POSE_EAR_R; pose.ear_r_deg = nums[0]; applied = true;
        } else if (strcmp(key, "ears") == 0 && n >= 1) {
            pose.mask |= CPET_POSE_EAR_L | CPET_POSE_EAR_R;
            pose.ear_l_deg = nums[0]; pose.ear_r_deg = (n >= 2) ? nums[1] : -nums[0]; applied = true;
        } else if (strcmp(key, "eye") == 0) {
            pose.mask |= CPET_POSE_EYE_SHAPE;
            pose.eye_shape = (cpet_cat_eye_t)cat_lookup_kw(eye_tbl, sizeof(eye_tbl) / sizeof(eye_tbl[0]),
                                                           val, CPET_CAT_EYE_NORMAL);
            applied = true;
        } else if (strcmp(key, "eye_open") == 0 && n >= 1) {
            pose.mask |= CPET_POSE_EYE_OPEN; pose.eye_open = nums[0]; applied = true;
        } else if (strcmp(key, "gaze") == 0 && n >= 1) {
            pose.mask |= CPET_POSE_GAZE;
            pose.gaze_x = nums[0]; pose.gaze_y = (n >= 2) ? nums[1] : 0.0f; applied = true;
        } else if (strcmp(key, "mouth") == 0) {
            pose.mask |= CPET_POSE_MOUTH_SHAPE;
            pose.mouth_shape = (cpet_cat_mouth_t)cat_lookup_kw(mouth_tbl, sizeof(mouth_tbl) / sizeof(mouth_tbl[0]),
                                                               val, CPET_CAT_MOUTH_W);
            applied = true;
        } else if (strcmp(key, "tail") == 0 && n >= 1) {
            pose.mask |= CPET_POSE_TAIL;
            pose.tail_lift = nums[0];
            pose.tail_wag_amp  = (n >= 3) ? nums[1] : (4.5f + nums[0] * 5.0f);
            pose.tail_wag_freq = (n >= 3) ? nums[2] : ((n == 2) ? nums[1] : 2.4f);
            applied = true;
        } else if ((strcmp(key, "paw") == 0 || strcmp(key, "paw_r") == 0) && n >= 1) {
            pose.mask |= CPET_POSE_PAW_R;
            pose.paw_r_lift = nums[0]; pose.paw_r_wave = (n >= 2) ? nums[1] : 0.0f; applied = true;
        } else if (strcmp(key, "paw_l") == 0 && n >= 1) {
            pose.mask |= CPET_POSE_PAW_L; pose.paw_l_lift = nums[0]; applied = true;
        } else if (strcmp(key, "fx") == 0) {
            pose.mask |= CPET_POSE_FX;
            pose.fx_type = (cpet_cat_fx_t)cat_lookup_kw(fx_tbl, sizeof(fx_tbl) / sizeof(fx_tbl[0]),
                                                         val, CPET_CAT_FX_NONE);
            applied = true;
        } else if ((strcmp(key, "ms") == 0 || strcmp(key, "dur") == 0) && n >= 1 && nums[0] >= 0.0f) {
            trans_ms = (uint32_t)nums[0];
        }
    }

    if (pose.mask != 0) cpet_line_cat_set_pose(cat, &pose, trans_ms);
    return applied;
}

void cpet_line_cat_tick(cpet_line_cat_t *cat, uint32_t dt_ms)
{
    if (!cat || !cat->initialized) return;

    float dt = cat_clampf((float)dt_ms * 0.001f, 0.001f, 0.08f);
    cat->time_sec += dt;
    cat->tail_phase += dt * cat->cur.tail_freq;
    if (cat->tail_phase > 628.3185f) cat->tail_phase -= 628.3185f;

    /* 1. 一阶阻尼插值面部/局部自由度 */
    float damp = 1.0f - expf(-cat->damp_rate * dt);
    float *c_ptr = (float *)&cat->cur;
    const float *t_ptr = (const float *)&cat->target;
    const size_t n_floats = sizeof(cpet_cat_render_t) / sizeof(float);
    for (size_t i = 0; i < n_floats; i++) {
        c_ptr[i] += (t_ptr[i] - c_ptr[i]) * damp;
    }

    /* 2. 动作物理周期激励（HAPPY/CHEER Q 弹跳，MUSIC 律动压弹） */
    if (cat->state == CPET_CAT_HAPPY || cat->state == CPET_CAT_CHEER) {
        cat->jump_phase = fmodf(cat->jump_phase + dt * 1.25f, 1.0f);
        float jp = cat->jump_phase;
        float hop_h = (cat->state == CPET_CAT_CHEER) ? -11.5f : -10.0f;
        if (jp < 0.16f) {
            cat->sp_squash_x.target = 1.15f;
            cat->sp_squash_y.target = 0.86f;
            cat->sp_bounce_y.target = 3.2f;
        } else if (jp < 0.56f) {
            cat->sp_squash_x.target = 0.90f;
            cat->sp_squash_y.target = 1.11f;
            cat->sp_bounce_y.target = hop_h * sinf(CPET_CAT_PI * ((jp - 0.16f) / 0.40f));
        } else if (jp < 0.78f) {
            cat->sp_squash_x.target = 1.16f;
            cat->sp_squash_y.target = 0.85f;
            cat->sp_bounce_y.target = 2.8f;
        } else {
            cat->sp_squash_x.target = cat->target_pose.squash_x;
            cat->sp_squash_y.target = cat->target_pose.squash_y;
            cat->sp_bounce_y.target = 0.0f;
        }
    } else if (cat->state == CPET_CAT_MUSIC) {
        float beat = fabsf(sinf(cat->time_sec * 3.8f));
        cat->sp_squash_x.target = 1.0f + beat * 0.09f;
        cat->sp_squash_y.target = 1.0f - beat * 0.08f;
        cat->sp_bounce_y.target = -beat * 3.5f;
    }

    /* 呆毛惯性耦合目标 */
    float ambient_ahoge = sinf(cat->time_sec * 2.2f) * 8.0f;
    cat->sp_ahoge_ang.target = cat_clampf(
        ambient_ahoge - cat->sp_sway_x.vel * 0.45f
                      - cat->sp_head_tilt.vel * 0.12f
                      - cat->sp_bounce_y.vel * 0.25f,
        -48.0f, 48.0f);

    /* 3. 推进全部二阶弹簧阻尼振子 */
    cat_spring_step(&cat->sp_squash_x,  dt);
    cat_spring_step(&cat->sp_squash_y,  dt);
    cat_spring_step(&cat->sp_bounce_y,  dt);
    cat_spring_step(&cat->sp_head_tilt, dt);
    cat_spring_step(&cat->sp_ahoge_ang, dt);
    cat_spring_step(&cat->sp_sway_x,    dt);

    /* 4. 自主自然眨眼与单耳轻抖 */
    if (cat->cur.eye_open_l > 0.25f && fabsf(cat->cur.eye_crescent) < 0.35f && cat->cur.eye_shy < 0.35f) {
        cat->blink_timer -= dt;
        if (cat->blink_timer <= 0.0f) cat->blink_timer = 3.4f;
        cat->blink_amt = (cat->blink_timer > 3.22f)
                         ? sinf(CPET_CAT_PI * ((3.4f - cat->blink_timer) / 0.18f))
                         : 0.0f;
    } else {
        cat->blink_amt = 0.0f;
    }

    if (cat->state == CPET_CAT_IDLE_LOAF || cat->state == CPET_CAT_LISTEN) {
        cat->ear_twitch_timer -= dt;
        if (cat->ear_twitch_timer <= 0.0f) cat->ear_twitch_timer = 4.6f;
        cat->ear_twitch_amt = (cat->ear_twitch_timer > 4.38f)
                              ? sinf(CPET_CAT_PI * ((4.6f - cat->ear_twitch_timer) / 0.22f))
                              : 0.0f;
    } else {
        cat->ear_twitch_amt *= expf(-12.0f * dt);
    }

    /* 5. 特效交叉淡入淡出 */
    cpet_cat_fx_t desired_fx = cat->target_pose.fx_type;
    if (cat->fx_cur != desired_fx) {
        cat->fx_alpha -= dt * 7.5f;
        if (cat->fx_alpha <= 0.0f) {
            cat->fx_alpha = 0.0f;
            cat->fx_cur = desired_fx;
        }
    } else {
        float target_alpha = (desired_fx == CPET_CAT_FX_NONE) ? 0.0f : 1.0f;
        cat->fx_alpha += (target_alpha - cat->fx_alpha) * (1.0f - expf(-9.0f * dt));
    }

    cat_rebuild_contours(cat);
    if (cat->root) lv_obj_invalidate(cat->root);
}

void cpet_line_cat_set_pos(cpet_line_cat_t *cat, lv_coord_t x, lv_coord_t y)
{
    if (cat && cat->root) lv_obj_set_pos(cat->root, x, y);
}

lv_obj_t *cpet_line_cat_get_root(const cpet_line_cat_t *cat)
{
    return cat ? cat->root : NULL;
}

const char *cpet_line_cat_state_name(cpet_cat_state_t state)
{
    static const char *const names[CPET_CAT_STATE_COUNT] = {
        "IDLE_LOAF", "HAPPY", "LISTEN", "THINK", "SLEEP",
        "WAVE", "MUSIC", "POKE", "SHY", "CHEER"
    };
    if ((int)state >= 0 && state < CPET_CAT_STATE_COUNT) return names[state];
    return "UNKNOWN";
}
