/**
 * @file skill_canvas_fx.c
 * @brief AMOLED 轻量级相对坐标视觉画布引擎 (LVGL 8.4 · 15 对象静态池 · 零高斯模糊开销)
 */
#include "skill_canvas_fx.h"
#include "ui_theme_ds.h"
#include "fonts/cpet_fonts.h"
#include <string.h>

#define FX_SAFE_W 362
#define FX_SAFE_H 310
#define FX_TRACK  0x162032
#define FX_GLASS  0x0D131F
#define FX_BORDER 0x24344D
#define FX_ANIM   180

typedef struct { lv_obj_t *obj; bool pulse; } fx_arc_t;
typedef struct { lv_obj_t *glow, *core; } fx_orb_t;
typedef struct { lv_obj_t *card, *lbl; } fx_hero_t;
typedef struct {
    lv_obj_t *line;
    lv_point_t pts[CV_FX_SPARK_PTS];
    int32_t vals[CV_FX_SPARK_PTS];
    uint8_t cnt;
    int32_t x, y, w, h;
    bool ready;
} fx_spark_t;

static struct {
    lv_obj_t *root;
    int32_t w, h;
    fx_arc_t arc[CV_FX_ARC_SLOTS];
    lv_obj_t *bar[CV_FX_BAR_SLOTS];
    fx_orb_t orb[CV_FX_ORB_SLOTS];
    fx_spark_t spark[CV_FX_SPARK_SLOTS];
    fx_hero_t hero[CV_FX_HERO_SLOTS];
} s_fx;

static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) { return (v < lo) ? lo : ((v > hi) ? hi : v); }

static lv_obj_t *fx_blank(lv_obj_t *parent, bool hidden)
{
    lv_obj_t *o = lv_obj_create(parent); lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    if (hidden) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    return o;
}

static void fx_rect(int32_t rx, int32_t ry, int32_t rw, int32_t rh, cv_fx_align_t align,
                    bool sq, int32_t *ox, int32_t *oy, int32_t *ow, int32_t *oh)
{
    rx = clamp_i32(rx, 0, 100); ry = clamp_i32(ry, 0, 100);
    rw = clamp_i32(rw, 1, 100); rh = clamp_i32(rh, 1, 100);
    int32_t pw = clamp_i32((s_fx.w * rw + 50) / 100, 4, s_fx.w), ph = clamp_i32((s_fx.h * rh + 50) / 100, 4, s_fx.h);
    if (sq) { pw = ph = (pw < ph) ? pw : ph; }
    int32_t ax = (s_fx.w * rx + 50) / 100, ay = (s_fx.h * ry + 50) / 100;
    int32_t px = ax - pw / 2, py = ay - ph / 2;
    if (align == CV_FX_ALIGN_TOP_LEFT)        { px = ax; py = ay; }
    else if (align == CV_FX_ALIGN_TOP_MID)    { py = ay; }
    else if (align == CV_FX_ALIGN_BOTTOM_MID) { py = ay - ph; }
    *ox = clamp_i32(px, 0, s_fx.w - pw); *oy = clamp_i32(py, 0, s_fx.h - ph);
    *ow = pw; *oh = ph;
}

static void anim_arc_val(void *v, int32_t x) { lv_arc_set_value((lv_obj_t *)v, (int16_t)x); }
static void anim_arc_opa(void *v, int32_t x) { lv_obj_set_style_arc_opa((lv_obj_t *)v, (lv_opa_t)x, LV_PART_INDICATOR); }
static void anim_obj_x(void *v, int32_t x)   { lv_obj_set_x((lv_obj_t *)v, (lv_coord_t)x); }
static void anim_obj_y(void *v, int32_t x)   { lv_obj_set_y((lv_obj_t *)v, (lv_coord_t)x); }

static void fx_anim(void *v, lv_anim_exec_xcb_t cb, int32_t a0, int32_t a1, uint32_t ms, bool loop)
{
    lv_anim_t a;
    lv_anim_init(&a); lv_anim_set_var(&a, v); lv_anim_set_exec_cb(&a, cb);
    lv_anim_set_values(&a, a0, a1); lv_anim_set_time(&a, ms);
    lv_anim_set_path_cb(&a, loop ? lv_anim_path_ease_in_out : lv_anim_path_ease_out);
    if (loop) { lv_anim_set_playback_time(&a, ms); lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE); }
    lv_anim_start(&a);
}

static bool fx_has_non_ascii(const char *s)
{
    if (!s) return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        if (*p >= 0x80u) return true;
    }
    return false;
}

static const lv_font_t *fx_font(cv_fx_font_t t, const char *text)
{
    const bool non_ascii = fx_has_non_ascii(text);
    if (t == CV_FX_FONT_SMALL) return &cpet_font_cn_16;
    if (t == CV_FX_FONT_TITLE) return &cpet_font_cn_26;
    if (!non_ascii) {
#if LV_FONT_MONTSERRAT_28
        if (t == CV_FX_FONT_NUM_MD) return &lv_font_montserrat_28;
#endif
#if LV_FONT_MONTSERRAT_48
        if (t == CV_FX_FONT_NUM_LG) return &lv_font_montserrat_48;
#endif
    }
    return (t >= CV_FX_FONT_NUM_MD) ? &cpet_font_cn_26 : &cpet_font_cn_20;
}

bool skill_canvas_fx_create(lv_obj_t *parent)
{
    if (!parent) return false;
    skill_canvas_fx_destroy();
    lv_obj_update_layout(parent);
    int32_t cw = lv_obj_get_content_width(parent), ch = lv_obj_get_content_height(parent);
    s_fx.w = (cw > 16) ? cw : FX_SAFE_W; s_fx.h = (ch > 16) ? ch : FX_SAFE_H;

    s_fx.root = fx_blank(parent, false);
    lv_obj_set_size(s_fx.root, (lv_coord_t)s_fx.w, (lv_coord_t)s_fx.h); lv_obj_center(s_fx.root);
    lv_obj_set_style_bg_color(s_fx.root, lv_color_hex(0x000000), 0); lv_obj_set_style_bg_opa(s_fx.root, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_fx.root, 14, 0); lv_obj_set_style_clip_corner(s_fx.root, true, 0);
    lv_obj_clear_flag(s_fx.root, LV_OBJ_FLAG_OVERFLOW_VISIBLE);

    for (uint8_t i = 0; i < CV_FX_ARC_SLOTS; ++i) {
        lv_obj_t *a = lv_arc_create(s_fx.root);
        lv_obj_remove_style(a, NULL, LV_PART_KNOB); lv_obj_clear_flag(a, LV_OBJ_FLAG_CLICKABLE);
        lv_arc_set_rotation(a, 270); lv_arc_set_bg_angles(a, 0, 360); lv_arc_set_range(a, 0, 1000);
        lv_obj_set_style_arc_color(a, lv_color_hex(FX_TRACK), LV_PART_MAIN);
        lv_obj_set_style_arc_rounded(a, true, LV_PART_MAIN); lv_obj_set_style_arc_rounded(a, true, LV_PART_INDICATOR);
        lv_obj_add_flag(a, LV_OBJ_FLAG_HIDDEN); s_fx.arc[i].obj = a;
    }
    for (uint8_t i = 0; i < CV_FX_BAR_SLOTS; ++i) {
        lv_obj_t *b = lv_bar_create(s_fx.root);
        lv_bar_set_range(b, 0, 1000); lv_obj_set_style_anim_time(b, FX_ANIM, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(FX_TRACK), LV_PART_MAIN); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(b, 1, LV_PART_MAIN); lv_obj_set_style_border_color(b, lv_color_hex(FX_BORDER), LV_PART_MAIN);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN); lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
        lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN); s_fx.bar[i] = b;
    }
    for (uint8_t i = 0; i < CV_FX_ORB_SLOTS; ++i) {
        lv_obj_t *g = fx_blank(s_fx.root, true), *c = fx_blank(s_fx.root, true);
        lv_obj_set_style_radius(g, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(g, LV_OPA_30, 0); lv_obj_set_style_border_width(g, 1, 0); lv_obj_set_style_border_opa(g, LV_OPA_60, 0);
        lv_obj_set_style_bg_color(c, lv_color_hex(0xF8FAFC), 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(c, 3, 0); s_fx.orb[i].glow = g; s_fx.orb[i].core = c;
    }
    for (uint8_t i = 0; i < CV_FX_SPARK_SLOTS; ++i) {
        lv_obj_t *l = lv_line_create(s_fx.root);
        lv_obj_set_style_line_width(l, 3, 0); lv_obj_set_style_line_rounded(l, true, 0);
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN); s_fx.spark[i].line = l;
    }
    for (uint8_t i = 0; i < CV_FX_HERO_SLOTS; ++i) {
        lv_obj_t *card = fx_blank(s_fx.root, true), *lbl = lv_label_create(card);
        lv_obj_set_style_radius(card, 16, 0); lv_obj_set_style_pad_hor(card, 8, 0);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP); lv_obj_center(lbl);
        s_fx.hero[i].card = card; s_fx.hero[i].lbl = lbl;
    }
    return true;
}

static void fx_hide_anim(lv_obj_t *o) { lv_anim_del(o, NULL); lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }

void skill_canvas_fx_set_visible(bool visible)
{
    if (!s_fx.root) return;
    if (visible) lv_obj_clear_flag(s_fx.root, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_fx.root, LV_OBJ_FLAG_HIDDEN);
}

void skill_canvas_fx_clear(void)
{
    if (!s_fx.root) return;
    for (uint8_t i = 0; i < CV_FX_ARC_SLOTS; ++i) { fx_hide_anim(s_fx.arc[i].obj); s_fx.arc[i].pulse = false; }
    for (uint8_t i = 0; i < CV_FX_BAR_SLOTS; ++i) { fx_hide_anim(s_fx.bar[i]); }
    for (uint8_t i = 0; i < CV_FX_ORB_SLOTS; ++i) { fx_hide_anim(s_fx.orb[i].glow); fx_hide_anim(s_fx.orb[i].core); }
    for (uint8_t i = 0; i < CV_FX_SPARK_SLOTS; ++i) { s_fx.spark[i].cnt = 0; s_fx.spark[i].ready = false; lv_obj_add_flag(s_fx.spark[i].line, LV_OBJ_FLAG_HIDDEN); }
    for (uint8_t i = 0; i < CV_FX_HERO_SLOTS; ++i) { lv_obj_add_flag(s_fx.hero[i].card, LV_OBJ_FLAG_HIDDEN); }
}

void skill_canvas_fx_destroy(void)
{
    if (!s_fx.root) return;
    skill_canvas_fx_clear();
    lv_obj_del(s_fx.root);
    memset(&s_fx, 0, sizeof(s_fx));
}

void skill_canvas_fx_set_arc(uint8_t slot, int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                             cv_fx_align_t align, int32_t val_0_1000, uint32_t color_hex,
                             uint8_t stroke_px, uint8_t pulse)
{
    if (!s_fx.root || slot >= CV_FX_ARC_SLOTS) return;
    int32_t x, y, w, h; fx_rect(rx, ry, rw, rh, align, true, &x, &y, &w, &h);
    lv_obj_t *a = s_fx.arc[slot].obj;
    uint8_t sw = (uint8_t)clamp_i32(stroke_px ? stroke_px : 10, 4, 24);
    lv_obj_set_pos(a, (lv_coord_t)x, (lv_coord_t)y); lv_obj_set_size(a, (lv_coord_t)w, (lv_coord_t)h);
    lv_obj_set_style_arc_width(a, sw, LV_PART_MAIN); lv_obj_set_style_arc_width(a, sw, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(a, lv_color_hex(color_hex), LV_PART_INDICATOR);
    lv_obj_clear_flag(a, LV_OBJ_FLAG_HIDDEN);
    lv_anim_del(a, anim_arc_val);
    fx_anim(a, anim_arc_val, lv_arc_get_value(a), clamp_i32(val_0_1000, 0, 1000), FX_ANIM, false);
    if (pulse && !s_fx.arc[slot].pulse) { s_fx.arc[slot].pulse = true; fx_anim(a, anim_arc_opa, 110, 255, 1100, true); }
    else if (!pulse && s_fx.arc[slot].pulse) { s_fx.arc[slot].pulse = false; lv_anim_del(a, anim_arc_opa); lv_obj_set_style_arc_opa(a, LV_OPA_COVER, LV_PART_INDICATOR); }
}

void skill_canvas_fx_set_bar(uint8_t slot, int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                             cv_fx_align_t align, int32_t val_0_1000, uint32_t color_hex)
{
    if (!s_fx.root || slot >= CV_FX_BAR_SLOTS) return;
    int32_t x, y, w, h; fx_rect(rx, ry, rw, rh, align, false, &x, &y, &w, &h);
    lv_obj_t *b = s_fx.bar[slot];
    lv_obj_set_pos(b, (lv_coord_t)x, (lv_coord_t)y); lv_obj_set_size(b, (lv_coord_t)w, (lv_coord_t)h);
    lv_obj_set_style_bg_color(b, lv_color_hex(color_hex), LV_PART_INDICATOR);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_HIDDEN);
    lv_bar_set_value(b, clamp_i32(val_0_1000, 0, 1000), LV_ANIM_ON);
}

void skill_canvas_fx_set_orb(uint8_t slot, int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                             cv_fx_align_t align, uint32_t color_hex)
{
    if (!s_fx.root || slot >= CV_FX_ORB_SLOTS) return;
    int32_t x, y, w, h; fx_rect(rx, ry, rw, rh, align, true, &x, &y, &w, &h);
    int32_t cw = clamp_i32((w * 45) / 100, 8, w), cx = x + (w - cw) / 2, cy = y + (h - cw) / 2;
    lv_obj_t *g = s_fx.orb[slot].glow, *c = s_fx.orb[slot].core;
    lv_obj_set_size(g, (lv_coord_t)w, (lv_coord_t)h); lv_obj_set_size(c, (lv_coord_t)cw, (lv_coord_t)cw);
    lv_obj_set_style_bg_color(g, lv_color_hex(color_hex), 0);
    lv_obj_set_style_border_color(g, lv_color_hex(color_hex), 0);
    lv_obj_set_style_border_color(c, lv_color_hex(color_hex), 0);
    if (lv_obj_has_flag(g, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_set_pos(g, (lv_coord_t)x, (lv_coord_t)y); lv_obj_set_pos(c, (lv_coord_t)cx, (lv_coord_t)cy);
        lv_obj_clear_flag(g, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(c, LV_OBJ_FLAG_HIDDEN);
    } else {
        fx_anim(g, anim_obj_x, lv_obj_get_x(g), x, 140, false); fx_anim(g, anim_obj_y, lv_obj_get_y(g), y, 140, false);
        fx_anim(c, anim_obj_x, lv_obj_get_x(c), cx, 140, false); fx_anim(c, anim_obj_y, lv_obj_get_y(c), cy, 140, false);
    }
}

void skill_canvas_fx_set_spark(uint8_t slot, int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                               cv_fx_align_t align, uint32_t color_hex)
{
    if (!s_fx.root || slot >= CV_FX_SPARK_SLOTS) return;
    fx_spark_t *sp = &s_fx.spark[slot];
    fx_rect(rx, ry, rw, rh, align, false, &sp->x, &sp->y, &sp->w, &sp->h);
    sp->ready = true; lv_obj_set_style_line_color(sp->line, lv_color_hex(color_hex), 0);
}

void skill_canvas_fx_spark_push(uint8_t slot, int32_t val)
{
    if (!s_fx.root || slot >= CV_FX_SPARK_SLOTS) return;
    fx_spark_t *sp = &s_fx.spark[slot];
    if (!sp->ready) skill_canvas_fx_set_spark(slot, 50, 40, 88, 38, CV_FX_ALIGN_CENTER, 0x38BDF8);
    if (sp->cnt < CV_FX_SPARK_PTS) sp->vals[sp->cnt++] = val;
    else { memmove(&sp->vals[0], &sp->vals[1], (CV_FX_SPARK_PTS - 1) * sizeof(int32_t)); sp->vals[CV_FX_SPARK_PTS - 1] = val; }
    int32_t vmin = sp->vals[0], vmax = sp->vals[0];
    for (uint8_t i = 1; i < sp->cnt; ++i) { if (sp->vals[i] < vmin) vmin = sp->vals[i]; if (sp->vals[i] > vmax) vmax = sp->vals[i]; }
    int32_t span = (vmax > vmin) ? (vmax - vmin) : 1, pad = clamp_i32(sp->h / 10, 4, 16);
    int32_t ih = (sp->h > pad * 2) ? (sp->h - pad * 2) : sp->h;
    for (uint8_t i = 0; i < sp->cnt; ++i) {
        sp->pts[i].x = (lv_coord_t)(sp->x + (sp->cnt > 1 ? (sp->w * i) / (sp->cnt - 1) : sp->w / 2));
        sp->pts[i].y = (lv_coord_t)(sp->y + pad + (vmax == vmin ? ih / 2 : ((vmax - sp->vals[i]) * ih) / span));
    }
    lv_obj_clear_flag(sp->line, LV_OBJ_FLAG_HIDDEN); lv_line_set_points(sp->line, sp->pts, sp->cnt);
}

void skill_canvas_fx_set_hero(uint8_t slot, int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                              cv_fx_align_t align, const char *text, uint32_t color_hex,
                              cv_fx_font_t font_tier, bool with_card)
{
    if (!s_fx.root || slot >= CV_FX_HERO_SLOTS) return;
    int32_t x, y, w, h; fx_rect(rx, ry, rw, rh, align, false, &x, &y, &w, &h);
    lv_obj_t *card = s_fx.hero[slot].card, *lbl = s_fx.hero[slot].lbl;
    lv_obj_set_pos(card, (lv_coord_t)x, (lv_coord_t)y); lv_obj_set_size(card, (lv_coord_t)w, (lv_coord_t)h);
    lv_obj_set_style_bg_color(card, lv_color_hex(FX_GLASS), 0);
    lv_obj_set_style_bg_opa(card, with_card ? LV_OPA_80 : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(card, with_card ? 1 : 0, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(color_hex ? color_hex : FX_BORDER), 0);
    lv_obj_set_style_border_opa(card, LV_OPA_50, 0);
    lv_obj_set_style_clip_corner(card, true, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_set_width(lbl, (lv_coord_t)(w > 20 ? w - 16 : w));
    lv_label_set_long_mode(lbl, (h < 52) ? LV_LABEL_LONG_DOT : LV_LABEL_LONG_WRAP);
    lv_obj_set_style_max_height(lbl, (lv_coord_t)(h > 12 ? h - 8 : h), 0);
    lv_obj_set_style_text_font(lbl, fx_font(font_tier, text), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(color_hex ? color_hex : 0xF8FAFC), 0);
    char clean_text[256];
    cpet_lvgl_sanitize_utf8(clean_text, text ? text : "", sizeof(clean_text));
    lv_label_set_text(lbl, clean_text); lv_obj_center(lbl);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_HIDDEN);
}
