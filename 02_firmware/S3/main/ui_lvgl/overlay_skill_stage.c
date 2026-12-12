/**
 * @file overlay_skill_stage.c
 * @brief 实验性自编程微技能运行舞台与 AI 绘图展示浮层 (410x502, R=112 安全区)
 */
#include "overlay_skill_stage.h"
#include "skill_canvas_fx.h"
#include "ui_theme_ds.h"
#include "cpet_lvgl_alloc.h"
#include "utf8_safe.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct cpet_overlay_skill_stage {
    lv_obj_t                   *root;
    lv_obj_t                   *pill_exp;
    lv_obj_t                   *pill_mood;
    lv_obj_t                   *lbl_skill;
    lv_obj_t                   *stage_card;
    lv_obj_t                   *img_paint;
    lv_obj_t                   *lbl_text;
    lv_obj_t                   *btn_stop;
    lv_img_dsc_t                img_dsc;
    cpet_skill_stage_stop_cb_t  on_stop;
    void                       *user_data;
    bool                        visible;
};

static void on_stop_btn_click(lv_event_t *e)
{
    cpet_overlay_skill_stage_t *ov =
        (cpet_overlay_skill_stage_t *)lv_event_get_user_data(e);
    if (!ov) return;
    if (ov->on_stop) {
        ov->on_stop(ov->user_data);
    }
    cpet_overlay_skill_stage_hide(ov);
}

static uint32_t mood_pill_color(const char *mood)
{
    if (!mood || !mood[0]) return CPET_COL_CYAN;
    if (strcmp(mood, "开心") == 0) return CPET_COL_MINT;
    if (strcmp(mood, "难过") == 0 || strcmp(mood, "困倦") == 0) return CPET_COL_PURPLE;
    if (strcmp(mood, "生气") == 0) return CPET_COL_CORAL;
    if (strcmp(mood, "休息") == 0) return CPET_COL_AMBER;
    return CPET_COL_CYAN;
}

cpet_overlay_skill_stage_t *cpet_overlay_skill_stage_create(
    lv_obj_t *parent,
    cpet_skill_stage_stop_cb_t on_stop,
    void *user_data)
{
    if (!parent) return NULL;
    cpet_ds_init();

    cpet_overlay_skill_stage_t *ov =
        (cpet_overlay_skill_stage_t *)cpet_lv_malloc(sizeof(*ov));
    if (!ov) return NULL;
    memset(ov, 0, sizeof(*ov));
    ov->on_stop = on_stop;
    ov->user_data = user_data;

    /* 全屏运行舞台底板（默认隐藏） */
    ov->root = lv_obj_create(parent);
    lv_obj_remove_style_all(ov->root);
    lv_obj_set_size(ov->root, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(ov->root, lv_color_hex(CPET_COL_BG), 0);
    lv_obj_set_style_bg_opa(ov->root, LV_OPA_COVER, 0);
    lv_obj_clear_flag(ov->root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(ov->root, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);

    /* 1. 顶部安全区徽章栏 (x=64..346, y=16..46) */
    lv_obj_t *hdr = lv_obj_create(ov->root);
    cpet_ds_make_container(hdr);
    lv_obj_set_size(hdr, CPET_TOPBAR_W, CPET_TOPBAR_H);
    lv_obj_set_pos(hdr, CPET_TOPBAR_X, CPET_TOPBAR_Y);

    ov->pill_exp = cpet_ds_create_pill(
        hdr, "试验功能 · 运行中", CPET_COL_AMBER, CPET_COL_AMBER, LV_OPA_20);
    lv_obj_align(ov->pill_exp, LV_ALIGN_LEFT_MID, 0, 0);

    ov->pill_mood = cpet_ds_create_pill(
        hdr, "待机", CPET_COL_CYAN, CPET_COL_CYAN, LV_OPA_20);
    lv_obj_align(ov->pill_mood, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 2. 技能名称标题 (y=52..78) */
    ov->lbl_skill = lv_label_create(ov->root);
    lv_obj_set_width(ov->lbl_skill, 350);
    lv_obj_set_pos(ov->lbl_skill, 30, 52);
    lv_obj_set_style_text_font(ov->lbl_skill, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(ov->lbl_skill, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_obj_set_style_text_align(ov->lbl_skill, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(ov->lbl_skill, LV_LABEL_LONG_DOT);
    lv_label_set_text(ov->lbl_skill, "实验微技能");

    /* 3. 中央舞台卡片 (x=22, y=84, w=366, h=322) */
    ov->stage_card = cpet_ds_create_card(ov->root, CPET_CARD_W, 322);
    lv_obj_set_pos(ov->stage_card, CPET_PAD_X, 84);
    lv_obj_set_style_pad_all(ov->stage_card, 16, 0);
    lv_obj_set_style_border_color(ov->stage_card, lv_color_hex(CPET_COL_BORDER), 0);
    lv_obj_clear_flag(ov->stage_card, LV_OBJ_FLAG_SCROLLABLE);

    /* 160x160 AI Painter RGB565 画布（LV_COLOR_16_SWAP=0，直接指向 PSRAM 小端像素） */
    ov->img_paint = lv_img_create(ov->stage_card);
    lv_obj_set_size(ov->img_paint, 160, 160);
    lv_obj_align(ov->img_paint, LV_ALIGN_TOP_MID, 0, 4);
    lv_obj_set_style_radius(ov->img_paint, 14, 0);
    lv_obj_set_style_clip_corner(ov->img_paint, true, 0);
    lv_obj_add_flag(ov->img_paint, LV_OBJ_FLAG_HIDDEN);

    /* 多行文本输出区 */
    ov->lbl_text = lv_label_create(ov->stage_card);
    lv_obj_set_width(ov->lbl_text, 332);
    lv_obj_set_style_text_font(ov->lbl_text, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(ov->lbl_text, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_obj_set_style_text_align(ov->lbl_text, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(ov->lbl_text, 6, 0);
    lv_label_set_long_mode(ov->lbl_text, LV_LABEL_LONG_WRAP);
    lv_label_set_text(ov->lbl_text, "微技能运行中...");
    lv_obj_center(ov->lbl_text);

    skill_canvas_fx_create(ov->stage_card);
    skill_canvas_fx_set_visible(false);

    /* 4. 底部安全区 [停止并退出] 按钮 (x=75..335, y=424..472) */
    ov->btn_stop = cpet_ds_create_button(
        ov->root, "停止并退出", 260, 48,
        CPET_COL_CORAL, CPET_COL_PURE_BLACK, CPET_FONT_20, NULL);
    lv_obj_set_pos(ov->btn_stop, 75, 424);
    lv_obj_set_style_radius(ov->btn_stop, 24, 0);
    lv_obj_set_style_bg_color(ov->btn_stop, lv_color_hex(0xE11D48), LV_STATE_PRESSED);
    lv_obj_add_event_cb(ov->btn_stop, on_stop_btn_click, LV_EVENT_CLICKED, ov);

    return ov;
}

void cpet_overlay_skill_stage_hide(cpet_overlay_skill_stage_t *ov)
{
    if (!ov || !ov->root) return;
    if (ov->visible) {
        ov->visible = false;
        skill_canvas_fx_clear();
        skill_canvas_fx_set_visible(false);
        lv_obj_add_flag(ov->root, LV_OBJ_FLAG_HIDDEN);
    }
}

static uint32_t cv_slot_color(const cpet_skill_stage_state_t *s, uint8_t slot, uint32_t def)
{
    return s->cv_color_valid[slot] ? s->cv_colors[slot] : def;
}

/* cv_val 统一为 0..100 百分比；skill_canvas_fx 内部量程为 0..1000，故乘 10 映射 */
static int32_t cv_pct_to_fx(int32_t pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return pct * 10;
}

void cpet_overlay_skill_stage_update(
    cpet_overlay_skill_stage_t *ov,
    const cpet_skill_stage_state_t *state)
{
    if (!ov || !ov->root || !state) return;
    if (!state->active) {
        cpet_overlay_skill_stage_hide(ov);
        return;
    }

    char clean_sname[64];
    cpet_utf8_safe_copy(clean_sname, sizeof(clean_sname),
                        state->skill_name[0] ? state->skill_name : "实验微技能");
    cpet_lvgl_sanitize_utf8(clean_sname, clean_sname, sizeof(clean_sname));
    utf8_trim_incomplete_tail(clean_sname);
    lv_label_set_text(ov->lbl_skill, clean_sname);

    char clean_mood[32];
    cpet_utf8_safe_copy(clean_mood, sizeof(clean_mood),
                        state->mood_label[0] ? state->mood_label : "运行中");
    utf8_trim_incomplete_tail(clean_mood);
    cpet_ds_update_pill(ov->pill_mood, clean_mood, mood_pill_color(clean_mood));

    if (state->has_image && state->rgb565_pixels && state->img_w > 0 && state->img_h > 0) {
        skill_canvas_fx_clear();
        skill_canvas_fx_set_visible(false);
        cpet_ds_update_pill(ov->pill_exp, "试验功能 · 画布", CPET_COL_CYAN);
        memset(&ov->img_dsc, 0, sizeof(ov->img_dsc));
        ov->img_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
        ov->img_dsc.header.w = state->img_w;
        ov->img_dsc.header.h = state->img_h;
        ov->img_dsc.data_size = (uint32_t)state->img_w * (uint32_t)state->img_h * 2u;
        ov->img_dsc.data = (const uint8_t *)state->rgb565_pixels;

        lv_img_set_src(ov->img_paint, &ov->img_dsc);
        lv_obj_clear_flag(ov->img_paint, LV_OBJ_FLAG_HIDDEN);
        lv_img_cache_invalidate_src(&ov->img_dsc);
        lv_obj_invalidate(ov->img_paint);

        lv_obj_clear_flag(ov->lbl_text, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_font(ov->lbl_text, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(ov->lbl_text, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
        lv_obj_align(ov->lbl_text, LV_ALIGN_TOP_MID, 0, (lv_coord_t)(state->img_h + 16));
        char clean_text[256];
        cpet_utf8_safe_copy(clean_text, sizeof(clean_text), state->text[0] ? state->text : "实验画布输出");
        cpet_lvgl_sanitize_utf8(clean_text, clean_text, sizeof(clean_text));
        utf8_trim_incomplete_tail(clean_text);
        lv_label_set_text(ov->lbl_text, clean_text);
    } else if (state->has_canvas) {
        cpet_ds_update_pill(ov->pill_exp, "试验功能 · 动态画布", CPET_COL_CYAN);
        lv_obj_add_flag(ov->img_paint, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(ov->lbl_text, LV_OBJ_FLAG_HIDDEN);
        skill_canvas_fx_clear();
        skill_canvas_fx_set_visible(true);

        char cv_clean[128];
        /* 三段安全垂直分区 (y=0..25% / 26..72% / 73..100%) 防重叠；先画底层 orb 光球再画前景 arc/bar/hero */
        if (state->cv_val_valid[3] || state->cv_color_valid[3] ||
            (state->cv_text_valid[3] && state->cv_texts[3][0])) {
            int32_t ov_pct = state->cv_val_valid[3] ? state->cv_vals[3] : 50;
            if (ov_pct < 0) ov_pct = 0;
            if (ov_pct > 100) ov_pct = 100;
            uint32_t orb0_col = cv_slot_color(state, 3, cv_slot_color(state, 0, CPET_COL_PURPLE));
            int32_t orb0_sz = 18 + (ov_pct * 14) / 100;
            skill_canvas_fx_set_orb(0, 18 + (ov_pct / 6), 32, orb0_sz, orb0_sz,
                                    CV_FX_ALIGN_CENTER, orb0_col);
            if (ov_pct >= 35 || state->cv_color_valid[3]) {
                skill_canvas_fx_set_orb(1, 82 - (ov_pct / 6), 68, 20, 20,
                                        CV_FX_ALIGN_CENTER,
                                        cv_slot_color(state, 1, CPET_COL_CYAN));
            }
            if (!state->mood_label[0] && state->cv_text_valid[3] && state->cv_texts[3][0]) {
                cpet_utf8_safe_copy(cv_clean, sizeof(cv_clean), state->cv_texts[3]);
                utf8_trim_incomplete_tail(cv_clean);
                cpet_ds_update_pill(ov->pill_mood, cv_clean, orb0_col);
            }
        }
        if (state->cv_text_valid[0] && state->cv_texts[0][0]) {
            cpet_utf8_safe_copy(cv_clean, sizeof(cv_clean), state->cv_texts[0]);
            utf8_trim_incomplete_tail(cv_clean);
            skill_canvas_fx_set_hero(0, 50, 14, 92, 22, CV_FX_ALIGN_CENTER,
                                     cv_clean,
                                     cv_slot_color(state, 0, 0xE2E8F0),
                                     CV_FX_FONT_TITLE, true);
        }
        const bool has_mid_txt = state->cv_text_valid[1] && state->cv_texts[1][0];
        if (has_mid_txt) {
            cpet_utf8_safe_copy(cv_clean, sizeof(cv_clean), state->cv_texts[1]);
            utf8_trim_incomplete_tail(cv_clean);
            if (state->cv_val_valid[2]) {
                skill_canvas_fx_set_hero(1, 35, 44, 62, 28, CV_FX_ALIGN_CENTER,
                                         cv_clean,
                                         cv_slot_color(state, 1, 0xF8FAFC),
                                         CV_FX_FONT_NUM_LG, true);
                skill_canvas_fx_set_arc(1, 82, 44, 24, 24, CV_FX_ALIGN_CENTER,
                                        cv_pct_to_fx(state->cv_vals[2]),
                                        cv_slot_color(state, 2, CPET_COL_AMBER),
                                        8, 1);
            } else {
                skill_canvas_fx_set_hero(1, 50, 44, 92, 28, CV_FX_ALIGN_CENTER,
                                         cv_clean,
                                         cv_slot_color(state, 1, 0xF8FAFC),
                                         CV_FX_FONT_NUM_LG, true);
            }
            if (state->cv_val_valid[0]) {
                skill_canvas_fx_set_bar(0, 50, 66, 88, 8, CV_FX_ALIGN_CENTER,
                                        cv_pct_to_fx(state->cv_vals[0]),
                                        cv_slot_color(state, 2, cv_slot_color(state, 0, CPET_COL_CYAN)));
            }
        } else if (state->cv_val_valid[0] && state->cv_val_valid[2]) {
            skill_canvas_fx_set_arc(0, 32, 48, 34, 34, CV_FX_ALIGN_CENTER,
                                    cv_pct_to_fx(state->cv_vals[0]),
                                    cv_slot_color(state, 1, cv_slot_color(state, 0, CPET_COL_CYAN)),
                                    9, 0);
            skill_canvas_fx_set_arc(1, 68, 48, 34, 34, CV_FX_ALIGN_CENTER,
                                    cv_pct_to_fx(state->cv_vals[2]),
                                    cv_slot_color(state, 2, CPET_COL_AMBER),
                                    9, 1);
        } else if (state->cv_val_valid[0]) {
            skill_canvas_fx_set_arc(0, 50, 48, 42, 42, CV_FX_ALIGN_CENTER,
                                    cv_pct_to_fx(state->cv_vals[0]),
                                    cv_slot_color(state, 1, cv_slot_color(state, 0, CPET_COL_CYAN)),
                                    10, 0);
        } else if (state->cv_val_valid[2]) {
            skill_canvas_fx_set_arc(1, 50, 48, 42, 42, CV_FX_ALIGN_CENTER,
                                    cv_pct_to_fx(state->cv_vals[2]),
                                    cv_slot_color(state, 2, CPET_COL_AMBER),
                                    10, 1);
        }
        if (state->cv_val_valid[1]) {
            skill_canvas_fx_set_bar(1, 50, 76, 84, 7, CV_FX_ALIGN_CENTER,
                                    cv_pct_to_fx(state->cv_vals[1]),
                                    cv_slot_color(state, 2, cv_slot_color(state, 1, CPET_COL_MINT)));
        }
        const char *bot_txt = (state->cv_text_valid[2] && state->cv_texts[2][0])
                                  ? state->cv_texts[2]
                                  : (state->text[0] ? state->text : NULL);
        if (bot_txt && bot_txt[0] && !state->cv_val_valid[1]) {
            cpet_utf8_safe_copy(cv_clean, sizeof(cv_clean), bot_txt);
            utf8_trim_incomplete_tail(cv_clean);
            skill_canvas_fx_set_hero(2, 50, 86, 92, 20, CV_FX_ALIGN_CENTER,
                                     cv_clean,
                                     cv_slot_color(state, 2, 0x94A3B8),
                                     CV_FX_FONT_BODY, false);
        } else if (bot_txt && bot_txt[0]) {
            cpet_utf8_safe_copy(cv_clean, sizeof(cv_clean), bot_txt);
            utf8_trim_incomplete_tail(cv_clean);
            skill_canvas_fx_set_hero(2, 50, 90, 92, 16, CV_FX_ALIGN_CENTER,
                                     cv_clean,
                                     cv_slot_color(state, 2, 0x94A3B8),
                                     CV_FX_FONT_SMALL, false);
        }
    } else {
        skill_canvas_fx_clear();
        skill_canvas_fx_set_visible(false);
        cpet_ds_update_pill(ov->pill_exp, "试验功能 · 运行中", CPET_COL_AMBER);
        lv_obj_add_flag(ov->img_paint, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(ov->lbl_text, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_font(ov->lbl_text, CPET_FONT_20, 0);
        lv_obj_set_style_text_color(ov->lbl_text, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
        char clean_text[256];
        cpet_utf8_safe_copy(clean_text, sizeof(clean_text),
                            state->text[0] ? state->text
                                           : "微技能运行中...\n(表现异常可随时点击下方停止)");
        cpet_lvgl_sanitize_utf8(clean_text, clean_text, sizeof(clean_text));
        utf8_trim_incomplete_tail(clean_text);
        lv_label_set_text(ov->lbl_text, clean_text);
        lv_obj_center(ov->lbl_text);
    }

    if (!ov->visible) {
        ov->visible = true;
        lv_obj_clear_flag(ov->root, LV_OBJ_FLAG_HIDDEN);
    }
}
