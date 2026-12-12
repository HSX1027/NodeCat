/**
 * @file page_home.c
 * @brief 宠物空间（独立应用页：← 安全顶栏 + 糯米团子猫 + 5 色毛色圆点 + 状态胶囊 + 轻气泡 + 迷你音乐条）
 */
#include "ui_pages.h"
#include "ui_theme_ds.h"
#include "cpet_line_cat.h"
#include <stdio.h>
#include <stdlib.h>

#define HOME_PAL_COUNT 5u

typedef struct {
    struct cpet_page_home *page;
    uint8_t idx;
} home_pal_ctx_t;

struct cpet_page_home {
    lv_obj_t *root;
    cpet_app_header_t header;
    lv_obj_t *cat_stage;
    cpet_line_cat_t *cat;
    lv_timer_t *cat_timer;
    lv_obj_t *pal_dots[HOME_PAL_COUNT];
    home_pal_ctx_t pal_ctx[HOME_PAL_COUNT];
    uint8_t cur_pal;
    uint8_t last_model_pal;
    bool pal_synced;
    uint16_t poke_hold_ms;
    uint16_t feed_chew_ms;
    uint16_t combo_rem_ms;
    uint8_t combo_count;
    bool cat_long_pressed;
    cpet_cat_state_t mood_state;
    lv_obj_t *pill_mood;
    lv_obj_t *lbl_mood_text;
    lv_obj_t *pill_energy;
    lv_obj_t *btn_feed;
    lv_obj_t *btn_pet;
    lv_obj_t *btn_play;
    lv_obj_t *lbl_bubble;
    lv_obj_t *mini_bar;
    lv_obj_t *lbl_mini_title;
    lv_obj_t *lbl_mini_sub;
    lv_obj_t *btn_mini_play;
    lv_obj_t *lbl_mini_play;
    const cpet_ui_callbacks_t *cbs;
    cpet_nav_cb_t on_nav;
    void         *nav_ud;
};

static const uint32_t s_pal_dot_fill[HOME_PAL_COUNT] = {
    0x05070Bu, /* MIDNIGHT */
    0xF5F0E6u, /* CREAM */
    0xF5B971u, /* ORANGE */
    0x64748Bu, /* MIST */
    0x38BDF8u, /* NEON */
};

static const uint32_t s_pal_dot_ring[HOME_PAL_COUNT] = {
    0xEEF4FFu, /* MIDNIGHT */
    0x1E293Bu, /* CREAM */
    0x3B2314u, /* ORANGE */
    0xE2E8F0u, /* MIST */
    0xC084FCu, /* NEON */
};

static void update_pal_dots(cpet_page_home_t *p)
{
    if (!p) return;
    for (uint8_t i = 0; i < HOME_PAL_COUNT; i++) {
        if (!p->pal_dots[i]) continue;
        bool active = (i == p->cur_pal);
        lv_obj_set_style_border_color(p->pal_dots[i],
                                      lv_color_hex(active ? 0xFFFFFFu : s_pal_dot_ring[i]), 0);
        lv_obj_set_style_border_width(p->pal_dots[i], active ? 2 : 1, 0);
        lv_obj_set_size(p->pal_dots[i], active ? 20 : 16, active ? 20 : 16);
        lv_obj_center(p->pal_dots[i]);
    }
}

static void on_back_click(lv_event_t *e)
{
    cpet_page_home_t *p = (cpet_page_home_t *)lv_event_get_user_data(e);
    if (p && p->on_nav) p->on_nav(CPET_OS_VIEW_DESKTOP, 0, p->nav_ud);
}

static void on_mini_play_click(lv_event_t *e)
{
    cpet_page_home_t *p = (cpet_page_home_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_music_toggle_play) {
        p->cbs->on_music_toggle_play(p->cbs->user_data);
    }
}

static void on_cat_pressed(lv_event_t *e)
{
    cpet_page_home_t *p = (cpet_page_home_t *)lv_event_get_user_data(e);
    if (p) p->cat_long_pressed = false;
}

static void on_cat_long_press(lv_event_t *e)
{
    cpet_page_home_t *p = (cpet_page_home_t *)lv_event_get_user_data(e);
    if (!p || !p->cat) return;
    p->cat_long_pressed = true;
    p->feed_chew_ms = 0u;
    p->poke_hold_ms = 2000u;
    cpet_line_cat_set_state(p->cat, CPET_CAT_IDLE_LOAF);
    cpet_line_cat_set_eyes(p->cat, CPET_CAT_EYE_HAPPY, 1.0f);
    cpet_line_cat_set_mouth(p->cat, CPET_CAT_MOUTH_SMILE);
    cpet_line_cat_set_fx(p->cat, CPET_CAT_FX_BLUSH);
    cpet_line_cat_set_squash(p->cat, 1.08f, 0.92f);
    if (p->cbs && p->cbs->on_pet_interact) {
        p->cbs->on_pet_interact(CPET_PET_ACT_PET, 1u, p->cbs->user_data);
    }
}

static void on_cat_poke_click(lv_event_t *e)
{
    cpet_page_home_t *p = (cpet_page_home_t *)lv_event_get_user_data(e);
    if (!p || !p->cat) return;
    if (p->cat_long_pressed) {
        p->cat_long_pressed = false;
        return;
    }
    if (p->combo_rem_ms > 0u) {
        if (p->combo_count < 99u) p->combo_count++;
    } else {
        p->combo_count = 1u;
    }
    p->combo_rem_ms = 2500u;
    p->feed_chew_ms = 0u;

    if (p->combo_count <= 2u) {
        p->poke_hold_ms = 1100u;
        cpet_line_cat_poke(p->cat);
    } else if (p->combo_count <= 5u) {
        p->poke_hold_ms = 1400u;
        cpet_line_cat_set_state(p->cat, (p->combo_count % 2u) ? CPET_CAT_SHY : CPET_CAT_WAVE);
        cpet_line_cat_set_fx(p->cat, CPET_CAT_FX_BLUSH);
    } else {
        p->poke_hold_ms = 1600u;
        cpet_line_cat_set_state(p->cat, (p->combo_count % 2u) ? CPET_CAT_HAPPY : CPET_CAT_CHEER);
    }

    if (p->cbs && p->cbs->on_pet_interact) {
        p->cbs->on_pet_interact(CPET_PET_ACT_POKE, p->combo_count, p->cbs->user_data);
    }
}

static void on_btn_feed_click(lv_event_t *e)
{
    cpet_page_home_t *p = (cpet_page_home_t *)lv_event_get_user_data(e);
    if (!p || !p->cat) return;
    p->feed_chew_ms = 750u;
    p->poke_hold_ms = 2200u;
    cpet_line_cat_set_state(p->cat, CPET_CAT_IDLE_LOAF);
    cpet_line_cat_set_mouth(p->cat, CPET_CAT_MOUTH_TALK);
    cpet_line_cat_set_fx(p->cat, CPET_CAT_FX_SPARKLE);
    cpet_line_cat_set_squash(p->cat, 1.06f, 0.94f);
    if (p->cbs && p->cbs->on_pet_interact) {
        p->cbs->on_pet_interact(CPET_PET_ACT_FEED, 1u, p->cbs->user_data);
    }
}

static void on_btn_pet_click(lv_event_t *e)
{
    cpet_page_home_t *p = (cpet_page_home_t *)lv_event_get_user_data(e);
    if (!p || !p->cat) return;
    p->feed_chew_ms = 0u;
    p->poke_hold_ms = 2000u;
    cpet_line_cat_set_state(p->cat, CPET_CAT_IDLE_LOAF);
    cpet_line_cat_set_eyes(p->cat, CPET_CAT_EYE_HAPPY, 1.0f);
    cpet_line_cat_set_mouth(p->cat, CPET_CAT_MOUTH_SMILE);
    cpet_line_cat_set_fx(p->cat, CPET_CAT_FX_BLUSH);
    cpet_line_cat_set_squash(p->cat, 1.08f, 0.92f);
    if (p->cbs && p->cbs->on_pet_interact) {
        p->cbs->on_pet_interact(CPET_PET_ACT_PET, 1u, p->cbs->user_data);
    }
}

static void on_btn_play_click(lv_event_t *e)
{
    cpet_page_home_t *p = (cpet_page_home_t *)lv_event_get_user_data(e);
    if (!p || !p->cat) return;
    static uint8_t s_play_tog = 0u;
    s_play_tog++;
    p->feed_chew_ms = 0u;
    p->poke_hold_ms = 2000u;
    cpet_line_cat_set_state(p->cat, (s_play_tog & 1u) ? CPET_CAT_WAVE : CPET_CAT_CHEER);
    cpet_line_cat_set_fx(p->cat, CPET_CAT_FX_CHEER);
    if (p->cbs && p->cbs->on_pet_interact) {
        p->cbs->on_pet_interact(CPET_PET_ACT_PLAY, 1u, p->cbs->user_data);
    }
}

static void on_pal_dot_long_press(lv_event_t *e)
{
    home_pal_ctx_t *ctx = (home_pal_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->page || !ctx->page->cat) return;
    cpet_page_home_t *p = ctx->page;
    p->cur_pal = ctx->idx;
    p->last_model_pal = ctx->idx;
    p->pal_synced = true;
    cpet_line_cat_set_palette(p->cat, (cpet_cat_palette_id_t)ctx->idx);
    update_pal_dots(p);
    if (p->cbs && p->cbs->on_pet_palette_change) {
        p->cbs->on_pet_palette_change(ctx->idx, p->cbs->user_data);
    }
}

static void on_cat_timer(lv_timer_t *t)
{
    cpet_page_home_t *p = (cpet_page_home_t *)t->user_data;
    if (!p || !p->cat || !p->root) return;

    lv_obj_t *slot = lv_obj_get_parent(p->root);
    if (lv_obj_has_flag(p->root, LV_OBJ_FLAG_HIDDEN) ||
        (slot && lv_obj_has_flag(slot, LV_OBJ_FLAG_HIDDEN))) {
        return;
    }

    if (p->combo_rem_ms > 0u) {
        if (p->combo_rem_ms <= 33u) {
            p->combo_rem_ms = 0u;
            p->combo_count = 0u;
        } else {
            p->combo_rem_ms -= 33u;
        }
    }

    if (p->feed_chew_ms > 0u) {
        if (p->feed_chew_ms <= 33u) {
            p->feed_chew_ms = 0u;
            cpet_line_cat_set_state(p->cat, CPET_CAT_HAPPY);
            cpet_line_cat_set_fx(p->cat, CPET_CAT_FX_SPARKLE);
        } else {
            p->feed_chew_ms -= 33u;
        }
    }

    if (p->poke_hold_ms > 0u) {
        if (p->poke_hold_ms <= 33u) {
            p->poke_hold_ms = 0u;
            cpet_line_cat_set_state(p->cat, p->mood_state);
        } else {
            p->poke_hold_ms -= 33u;
        }
    }
    cpet_line_cat_tick(p->cat, 33u);
}

static void on_home_delete(lv_event_t *e)
{
    cpet_page_home_t *p = (cpet_page_home_t *)lv_event_get_user_data(e);
    if (!p) return;
    if (p->cat_timer) {
        lv_timer_del(p->cat_timer);
        p->cat_timer = NULL;
    }
    if (p->cat) {
        cpet_line_cat_destroy(p->cat);
        p->cat = NULL;
    }
    free(p);
}

cpet_page_home_t *cpet_page_home_create(lv_obj_t *parent,
                                        const cpet_ui_callbacks_t *cbs,
                                        cpet_nav_cb_t on_nav,
                                        void *nav_ud)
{
    cpet_page_home_t *p = (cpet_page_home_t *)calloc(1, sizeof(*p));
    p->cbs = cbs;
    p->on_nav = on_nav;
    p->nav_ud = nav_ud;
    p->mood_state = CPET_CAT_IDLE_LOAF;

    p->root = lv_obj_create(parent);
    cpet_ds_make_container(p->root);
    lv_obj_set_size(p->root, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(p->root, lv_color_hex(CPET_COL_BG), 0);
    lv_obj_set_style_bg_opa(p->root, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(p->root, on_home_delete, LV_EVENT_DELETE, p);

    /* 1. 顶部安全导航栏 */
    cpet_ds_create_app_header(
        p->root, "宠物空间", "猫", CPET_COL_CYAN, false,
        on_back_click, NULL, p, &p->header);

    const lv_coord_t home_card_w = CPET_SCREEN_W - 24 * 2; /* 362px */

    /* 2. 居中奶油白糯米团子猫 (y=48..202, 短按连戳 Q 弹 / 长按撸猫眯眼脸红) */
    p->cat_stage = lv_obj_create(p->root);
    cpet_ds_make_container(p->cat_stage);
    lv_obj_set_size(p->cat_stage, 280, 154);
    lv_obj_set_pos(p->cat_stage, (CPET_SCREEN_W - 280) / 2, 48);
    lv_obj_add_flag(p->cat_stage, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(p->cat_stage, on_cat_pressed, LV_EVENT_PRESSED, p);
    lv_obj_add_event_cb(p->cat_stage, on_cat_long_press, LV_EVENT_LONG_PRESSED, p);
    lv_obj_add_event_cb(p->cat_stage, on_cat_poke_click, LV_EVENT_CLICKED, p);

    p->cat = cpet_line_cat_create(p->cat_stage, 280, 154);
    cpet_line_cat_set_ahoge(p->cat, false);
    p->cur_pal = CPET_CAT_PAL_CREAM;
    p->last_model_pal = CPET_CAT_PAL_CREAM;
    cpet_line_cat_set_palette(p->cat, CPET_CAT_PAL_CREAM);

    /* 2b. 5 套毛色底部切换圆点 (y=204..230，长按切换防误触) */
    lv_obj_t *pal_row = lv_obj_create(p->root);
    cpet_ds_make_container(pal_row);
    lv_obj_set_size(pal_row, 180, 26);
    lv_obj_set_pos(pal_row, (CPET_SCREEN_W - 180) / 2, 204);
    lv_obj_set_flex_flow(pal_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pal_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(pal_row, 6, 0);

    for (uint8_t i = 0; i < HOME_PAL_COUNT; i++) {
        lv_obj_t *hit = lv_obj_create(pal_row);
        cpet_ds_make_container(hit);
        lv_obj_set_size(hit, 28, 26);
        lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
        p->pal_ctx[i].page = p;
        p->pal_ctx[i].idx = i;
        lv_obj_add_event_cb(hit, on_pal_dot_long_press, LV_EVENT_LONG_PRESSED, &p->pal_ctx[i]);

        lv_obj_t *dot = lv_obj_create(hit);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 16, 16);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(s_pal_dot_fill[i]), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_center(dot);
        p->pal_dots[i] = dot;
    }
    update_pal_dots(p);

    p->cat_timer = lv_timer_create(on_cat_timer, 33u, p);

    /* 3. 心情与活力胶囊行 (y=232..262) */
    lv_obj_t *pills_row = lv_obj_create(p->root);
    cpet_ds_make_container(pills_row);
    lv_obj_set_size(pills_row, home_card_w, 30);
    lv_obj_set_pos(pills_row, 24, 232);
    lv_obj_set_flex_flow(pills_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pills_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(pills_row, 10, 0);

    p->pill_mood = lv_obj_create(pills_row);
    lv_obj_remove_style_all(p->pill_mood);
    lv_obj_add_style(p->pill_mood, &g_cpet_ds.pill, 0);
    lv_obj_set_size(p->pill_mood, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(p->pill_mood, lv_color_hex(CPET_COL_MINT), 0);
    lv_obj_set_style_bg_opa(p->pill_mood, LV_OPA_20, 0);
    lv_obj_set_style_border_color(p->pill_mood, lv_color_hex(CPET_COL_MINT), 0);
    lv_obj_set_flex_flow(p->pill_mood, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(p->pill_mood, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(p->pill_mood, 4, 0);
    lv_obj_clear_flag(p->pill_mood, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *mood_ic = lv_label_create(p->pill_mood);
    lv_obj_set_style_text_font(mood_ic, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(mood_ic, lv_color_hex(CPET_COL_MINT), 0);
    lv_label_set_text(mood_ic, CPET_ICON_CHECK);

    p->lbl_mood_text = lv_label_create(p->pill_mood);
    lv_obj_set_style_text_font(p->lbl_mood_text, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_mood_text, lv_color_hex(CPET_COL_MINT), 0);
    lv_label_set_text(p->lbl_mood_text, "心情 平静");

    p->pill_energy = cpet_ds_create_pill(pills_row, "活力 100%", CPET_COL_CYAN, CPET_COL_CYAN, LV_OPA_20);

    /* 3b. 3 个圆角互动按钮行：喂食 / 撸猫 / 逗猫 (y=266..304, 大热区 114x38, 安全无裁切) */
    lv_obj_t *act_row = lv_obj_create(p->root);
    cpet_ds_make_container(act_row);
    lv_obj_set_size(act_row, home_card_w, 38);
    lv_obj_set_pos(act_row, 24, 266);
    lv_obj_set_flex_flow(act_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(act_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    p->btn_feed = cpet_ds_create_button(
        act_row, "喂食", 114, 38,
        CPET_COL_ELEVATED, CPET_COL_AMBER, CPET_FONT_20, NULL);
    lv_obj_set_style_radius(p->btn_feed, 18, 0);
    lv_obj_set_style_border_width(p->btn_feed, 1, 0);
    lv_obj_set_style_border_color(p->btn_feed, lv_color_hex(CPET_COL_AMBER), 0);
    lv_obj_add_event_cb(p->btn_feed, on_btn_feed_click, LV_EVENT_CLICKED, p);

    p->btn_pet = cpet_ds_create_button(
        act_row, "撸猫", 114, 38,
        CPET_COL_ELEVATED, CPET_COL_CORAL, CPET_FONT_20, NULL);
    lv_obj_set_style_radius(p->btn_pet, 18, 0);
    lv_obj_set_style_border_width(p->btn_pet, 1, 0);
    lv_obj_set_style_border_color(p->btn_pet, lv_color_hex(CPET_COL_CORAL), 0);
    lv_obj_add_event_cb(p->btn_pet, on_btn_pet_click, LV_EVENT_CLICKED, p);

    p->btn_play = cpet_ds_create_button(
        act_row, "逗猫", 114, 38,
        CPET_COL_ELEVATED, CPET_COL_CYAN, CPET_FONT_20, NULL);
    lv_obj_set_style_radius(p->btn_play, 18, 0);
    lv_obj_set_style_border_width(p->btn_play, 1, 0);
    lv_obj_set_style_border_color(p->btn_play, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_add_event_cb(p->btn_play, on_btn_play_click, LV_EVENT_CLICKED, p);

    /* 4. AI 宠物轻气泡卡 (y=310..382) */
    lv_obj_t *bubble = cpet_ds_create_card(p->root, home_card_w, 72);
    lv_obj_set_style_radius(bubble, 20, 0);
    lv_obj_set_style_pad_left(bubble, 16, 0);
    lv_obj_set_style_pad_right(bubble, 14, 0);
    lv_obj_set_style_pad_top(bubble, 10, 0);
    lv_obj_set_style_pad_bottom(bubble, 10, 0);
    lv_obj_set_pos(bubble, 24, 310);

    lv_obj_t *accent = lv_obj_create(bubble);
    lv_obj_remove_style_all(accent);
    lv_obj_set_size(accent, 4, 44);
    lv_obj_set_style_radius(accent, 2, 0);
    lv_obj_set_style_bg_color(accent, lv_color_hex(CPET_COL_PURPLE), 0);
    lv_obj_set_style_bg_opa(accent, LV_OPA_COVER, 0);
    lv_obj_align(accent, LV_ALIGN_LEFT_MID, -2, 0);

    p->lbl_bubble = lv_label_create(bubble);
    lv_obj_set_style_text_font(p->lbl_bubble, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_bubble, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_long_mode(p->lbl_bubble, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(p->lbl_bubble, home_card_w - 48);
    lv_label_set_text(p->lbl_bubble, "软乎乎的团子猫正在等你互动~");
    lv_obj_align(p->lbl_bubble, LV_ALIGN_LEFT_MID, 12, 0);

    /* 5. 底部正在播放迷你音乐条 (y=388..452, radius=26 避让 R=112 底角) */
    p->mini_bar = cpet_ds_create_card(p->root, home_card_w, 64);
    lv_obj_set_style_bg_color(p->mini_bar, lv_color_hex(CPET_COL_ELEVATED), 0);
    lv_obj_set_style_radius(p->mini_bar, 26, 0);
    lv_obj_set_style_pad_left(p->mini_bar, 14, 0);
    lv_obj_set_style_pad_right(p->mini_bar, 14, 0);
    lv_obj_set_style_pad_top(p->mini_bar, 8, 0);
    lv_obj_set_style_pad_bottom(p->mini_bar, 8, 0);
    lv_obj_set_pos(p->mini_bar, 24, 388);

    lv_obj_t *disc = lv_obj_create(p->mini_bar);
    lv_obj_remove_style_all(disc);
    lv_obj_set_size(disc, 42, 42);
    lv_obj_set_style_radius(disc, CPET_RADIUS_PILL, 0);
    lv_obj_set_style_bg_color(disc, lv_color_hex(0x0B101B), 0);
    lv_obj_set_style_bg_opa(disc, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(disc, 2, 0);
    lv_obj_set_style_border_color(disc, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_align(disc, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *disc_ic = lv_label_create(disc);
    lv_obj_set_style_text_font(disc_ic, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(disc_ic, lv_color_hex(CPET_COL_CYAN), 0);
    lv_label_set_text(disc_ic, CPET_ICON_MUSIC);
    lv_obj_center(disc_ic);

    p->lbl_mini_title = lv_label_create(p->mini_bar);
    lv_obj_set_style_text_font(p->lbl_mini_title, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(p->lbl_mini_title, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_long_mode(p->lbl_mini_title, LV_LABEL_LONG_DOT);
    lv_obj_set_size(p->lbl_mini_title, 224, 24);
    lv_label_set_text(p->lbl_mini_title, "晴天 (Live)");
    lv_obj_set_pos(p->lbl_mini_title, 54, 1);

    p->lbl_mini_sub = lv_label_create(p->mini_bar);
    lv_obj_set_style_text_font(p->lbl_mini_sub, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_mini_sub, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_long_mode(p->lbl_mini_sub, LV_LABEL_LONG_DOT);
    lv_obj_set_size(p->lbl_mini_sub, 224, 20);
    lv_label_set_text(p->lbl_mini_sub, "周杰伦 · 蓝牙耳机播放中");
    lv_obj_set_pos(p->lbl_mini_sub, 54, 27);

    p->btn_mini_play = cpet_ds_create_button(
        p->mini_bar, CPET_ICON_PAUSE, 40, 40,
        CPET_COL_CYAN, CPET_COL_BG, CPET_FONT_ICON_20, &p->lbl_mini_play);
    lv_obj_set_style_radius(p->btn_mini_play, CPET_RADIUS_PILL, 0);
    lv_obj_align(p->btn_mini_play, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(p->btn_mini_play, on_mini_play_click, LV_EVENT_CLICKED, p);

    return p;
}

static cpet_cat_state_t map_mood_to_cat_state(cpet_pet_mood_t mood, bool music_playing)
{
    if (music_playing) return CPET_CAT_MUSIC;
    switch (mood) {
        case CPET_MOOD_LISTENING: return CPET_CAT_LISTEN;
        case CPET_MOOD_THINKING:  return CPET_CAT_THINK;
        case CPET_MOOD_SLEEPY:    return CPET_CAT_SLEEP;
        case CPET_MOOD_CURIOUS:   return CPET_CAT_WAVE;
        case CPET_MOOD_HAPPY:
        default:                  return CPET_CAT_IDLE_LOAF;
    }
}

void cpet_page_home_update(cpet_page_home_t *page, const cpet_ui_model_t *m)
{
    if (!page || !m) return;

    cpet_ds_update_pill(page->header.right_pill,
                        m->pet_name[0] ? m->pet_name : "猫",
                        CPET_COL_CYAN);

    if (m->pet_palette < HOME_PAL_COUNT &&
        (!page->pal_synced || m->pet_palette != page->last_model_pal)) {
        page->pal_synced = true;
        page->last_model_pal = m->pet_palette;
        if (page->cur_pal != m->pet_palette) {
            page->cur_pal = m->pet_palette;
            if (page->cat) cpet_line_cat_set_palette(page->cat, (cpet_cat_palette_id_t)m->pet_palette);
            update_pal_dots(page);
        }
    }

    cpet_cat_state_t next_state = map_mood_to_cat_state(m->mood, m->music_playing);
    if (next_state != page->mood_state) {
        page->mood_state = next_state;
        if (page->cat && page->poke_hold_ms == 0u) {
            cpet_line_cat_set_state(page->cat, next_state);
        }
    }

    char clean_mood[64];
    cpet_lvgl_sanitize_utf8(clean_mood, m->mood_label[0] ? m->mood_label : "心情愉悦", sizeof(clean_mood));
    lv_label_set_text(page->lbl_mood_text, clean_mood);
    cpet_ds_update_pill(page->pill_energy, m->energy_label[0] ? m->energy_label : "活力 92%", CPET_COL_CYAN);

    if (m->pet_bubble[0]) {
        char clean_bubble[256];
        cpet_lvgl_sanitize_utf8(clean_bubble, m->pet_bubble, sizeof(clean_bubble));
        lv_label_set_text(page->lbl_bubble, clean_bubble);
    }

    if (m->music_track_count > 0 && m->music_track_idx < m->music_track_count) {
        const cpet_music_track_t *t = &m->tracks[m->music_track_idx];
        char clean_title[96];
        cpet_lvgl_sanitize_utf8(clean_title, t->title, sizeof(clean_title));
        lv_label_set_text(page->lbl_mini_title, clean_title);
        char sub[80];
        snprintf(sub, sizeof(sub), "%s · %s",
                 t->artist,
                 m->music_playing ? (m->bt_connected ? "蓝牙耳机播放中" : "本地播放中") : "已暂停");
        cpet_lvgl_sanitize_utf8(sub, sub, sizeof(sub));
        lv_label_set_text(page->lbl_mini_sub, sub);
    } else {
        lv_label_set_text(page->lbl_mini_title, "暂无本地曲目");
        lv_label_set_text(page->lbl_mini_sub, "可插入 TF 卡放入 MP3");
    }

    lv_label_set_text(page->lbl_mini_play, m->music_playing ? CPET_ICON_PAUSE : CPET_ICON_PLAY);
}
