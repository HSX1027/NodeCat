/**
 * @file page_ai_lab.c
 * @brief VibeCoding IDE 双视图：视图 A（会话列表）+ 视图 B（单应用调试会话 + 构建状态卡）
 */
#include "ui_pages.h"
#include "ui_theme_ds.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct cpet_page_ai_lab {
    lv_obj_t *root;

    /* ── 视图 A：会话列表 ── */
    lv_obj_t *view_sessions;
    cpet_app_header_t hdr_sessions;
    lv_obj_t *empty_sess_lbl;
    lv_obj_t *sess_cards[CPET_AI_MAX_SKILLS];
    lv_obj_t *sess_names[CPET_AI_MAX_SKILLS];
    lv_obj_t *sess_vers[CPET_AI_MAX_SKILLS];
    lv_obj_t *sess_dots[CPET_AI_MAX_SKILLS];
    lv_obj_t *sess_sums[CPET_AI_MAX_SKILLS];

    /* ── 视图 B：单应用调试会话 ── */
    lv_obj_t *view_debug;
    cpet_app_header_t hdr_debug;
    lv_obj_t *dbg_chat;
    lv_obj_t *dbg_rows[CPET_IDE_MAX_TURNS];
    lv_obj_t *dbg_cards[CPET_IDE_MAX_TURNS];
    lv_obj_t *dbg_lbls[CPET_IDE_MAX_TURNS];
    lv_obj_t *action_bar;
    lv_obj_t *btn_run;
    lv_obj_t *lbl_btn_run;
    lv_obj_t *btn_rollback;
    lv_obj_t *btn_delete;
    lv_obj_t *build_card;
    lv_obj_t *lbl_build_status;
    lv_obj_t *lbl_memory_hint;
    cpet_voice_bar_t   voice_bar;
    cpet_kbd_overlay_t kbd;

    bool     in_debug;
    uint8_t  active_idx;
    bool     local_view_override;
    bool     typing_open;
    uint8_t  last_dbg_count;
    uint32_t last_dbg_seq;

    const cpet_ui_callbacks_t *cbs;
    cpet_nav_cb_t on_nav;
    void         *nav_ud;
};

typedef struct {
    cpet_page_ai_lab_t *page;
    uint8_t idx;
} ide_sess_ctx_t;

static ide_sess_ctx_t s_sess_ctx[CPET_AI_MAX_SKILLS];

static void apply_debug_layout(cpet_page_ai_lab_t *p, bool typing, bool is_new)
{
    if (!p) return;
    p->typing_open = typing;
    if (typing) {
        lv_obj_set_pos(p->dbg_chat, 20, 50);
        lv_obj_set_size(p->dbg_chat, 370, 180);
        if (p->action_bar) lv_obj_add_flag(p->action_bar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(p->build_card, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(p->voice_bar.root, LV_OBJ_FLAG_HIDDEN);
        cpet_ds_kbd_set_visible(&p->kbd, true);
        lv_obj_update_layout(p->dbg_chat);
        lv_obj_scroll_to_y(p->dbg_chat, LV_COORD_MAX, LV_ANIM_OFF);
    } else {
        lv_obj_set_pos(p->dbg_chat, 20, 54);
        lv_obj_set_size(p->dbg_chat, 370, is_new ? 276 : 238);
        if (p->action_bar) {
            if (is_new) lv_obj_add_flag(p->action_bar, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_clear_flag(p->action_bar, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_clear_flag(p->build_card, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(p->voice_bar.root, LV_OBJ_FLAG_HIDDEN);
        cpet_ds_kbd_set_visible(&p->kbd, false);
    }
}

static void apply_ide_view(cpet_page_ai_lab_t *p)
{
    if (!p) return;
    if (p->in_debug) {
        lv_obj_add_flag(p->view_sessions, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(p->view_debug, LV_OBJ_FLAG_HIDDEN);
    } else {
        apply_debug_layout(p, false, p->active_idx == 0xFFu);
        lv_obj_clear_flag(p->view_sessions, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(p->view_debug, LV_OBJ_FLAG_HIDDEN);
    }
}

void cpet_page_ai_lab_set_view(cpet_page_ai_lab_t *page, bool debug_view, uint8_t app_idx)
{
    if (!page) return;
    page->local_view_override = true;
    page->in_debug = debug_view;
    page->active_idx = app_idx;
    if (!debug_view) {
        apply_debug_layout(page, false, app_idx == 0xFFu);
    }
    apply_ide_view(page);
}

static void on_sessions_back(lv_event_t *e)
{
    cpet_page_ai_lab_t *p = (cpet_page_ai_lab_t *)lv_event_get_user_data(e);
    if (p && p->on_nav) p->on_nav(CPET_OS_VIEW_DESKTOP, 0, p->nav_ud);
}

static void on_debug_back(lv_event_t *e)
{
    cpet_page_ai_lab_t *p = (cpet_page_ai_lab_t *)lv_event_get_user_data(e);
    if (!p) return;
    apply_debug_layout(p, false, p->active_idx == 0xFFu);
    p->local_view_override = true;
    p->in_debug = false;
    if (p->cbs && p->cbs->on_ide_back) {
        p->cbs->on_ide_back(p->cbs->user_data);
    }
    apply_ide_view(p);
}

static void on_new_app_click(lv_event_t *e)
{
    cpet_page_ai_lab_t *p = (cpet_page_ai_lab_t *)lv_event_get_user_data(e);
    if (!p) return;
    p->local_view_override = true;
    p->in_debug = true;
    p->active_idx = 0xFFu;
    if (p->cbs && p->cbs->on_ide_new_app) {
        p->cbs->on_ide_new_app(p->cbs->user_data);
    }
    apply_ide_view(p);
    apply_debug_layout(p, false, true);
}

static void on_sess_card_click(lv_event_t *e)
{
    ide_sess_ctx_t *ctx = (ide_sess_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->page) return;
    cpet_page_ai_lab_t *p = ctx->page;
    p->local_view_override = true;
    p->in_debug = true;
    p->active_idx = ctx->idx;
    if (p->cbs && p->cbs->on_ide_select_app) {
        p->cbs->on_ide_select_app(ctx->idx, p->cbs->user_data);
    }
    apply_ide_view(p);
    apply_debug_layout(p, false, false);
}

static void on_test_run_click(lv_event_t *e)
{
    cpet_page_ai_lab_t *p = (cpet_page_ai_lab_t *)lv_event_get_user_data(e);
    if (!p || !p->cbs || p->active_idx == 0xFFu) return;
    if (p->cbs->on_ide_test_run) {
        p->cbs->on_ide_test_run(p->active_idx, p->cbs->user_data);
    } else if (p->cbs->on_ai_run_skill) {
        p->cbs->on_ai_run_skill(p->active_idx, p->cbs->user_data);
    }
}

static void on_rollback_click(lv_event_t *e)
{
    cpet_page_ai_lab_t *p = (cpet_page_ai_lab_t *)lv_event_get_user_data(e);
    if (!p || !p->cbs || p->active_idx == 0xFFu) return;
    if (p->cbs->on_app_longpress_rollback) {
        p->cbs->on_app_longpress_rollback(p->active_idx, p->cbs->user_data);
    }
}

static void on_delete_click(lv_event_t *e)
{
    cpet_page_ai_lab_t *p = (cpet_page_ai_lab_t *)lv_event_get_user_data(e);
    if (!p || !p->cbs || p->active_idx == 0xFFu) return;
    const uint8_t del_idx = p->active_idx;
    apply_debug_layout(p, false, true);
    p->local_view_override = true;
    p->in_debug = false;
    p->active_idx = 0xFFu;
    if (p->cbs->on_app_longpress_delete) {
        p->cbs->on_app_longpress_delete(del_idx, p->cbs->user_data);
    }
    if (p->cbs->on_ide_back) {
        p->cbs->on_ide_back(p->cbs->user_data);
    }
    apply_ide_view(p);
}

static void on_dbg_kbd_toggle_click(lv_event_t *e)
{
    cpet_page_ai_lab_t *p = (cpet_page_ai_lab_t *)lv_event_get_user_data(e);
    if (!p) return;
    const bool is_new = (p->active_idx == 0xFFu);
    apply_debug_layout(p, !p->typing_open, is_new);
}

static void on_dbg_kbd_toggle_cb(bool visible, void *ud)
{
    cpet_page_ai_lab_t *p = (cpet_page_ai_lab_t *)ud;
    if (!p) return;
    const bool is_new = (p->active_idx == 0xFFu);
    apply_debug_layout(p, visible, is_new);
}

static void on_dbg_kbd_submit_cb(const char *text, void *ud)
{
    cpet_page_ai_lab_t *p = (cpet_page_ai_lab_t *)ud;
    if (!p || !text || !text[0]) return;
    if (p->cbs && p->cbs->on_ide_send_text) {
        p->cbs->on_ide_send_text(text, p->cbs->user_data);
    }
}

static void on_dbg_voice_evt(lv_event_t *e)
{
    cpet_page_ai_lab_t *p = (cpet_page_ai_lab_t *)lv_event_get_user_data(e);
    if (!p) return;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        cpet_ds_voice_bar_set_listening(&p->voice_bar, true);
        if (p->cbs && p->cbs->on_ide_voice_hold) {
            p->cbs->on_ide_voice_hold(true, p->cbs->user_data);
        }
    } else if (code == LV_EVENT_PRESS_LOST) {
        cpet_ds_voice_bar_set_listening(&p->voice_bar, false);
        if (p->cbs && p->cbs->on_ide_voice_cancel) {
            p->cbs->on_ide_voice_cancel(p->cbs->user_data);
        } else if (p->cbs && p->cbs->on_ide_voice_hold) {
            p->cbs->on_ide_voice_hold(false, p->cbs->user_data);
        }
    } else if (code == LV_EVENT_RELEASED) {
        lv_indev_t *indev = lv_indev_get_act();
        const bool scrolling = (indev && lv_indev_get_scroll_obj(indev) != NULL);
        cpet_ds_voice_bar_set_listening(&p->voice_bar, false);
        if (scrolling && p->cbs && p->cbs->on_ide_voice_cancel) {
            p->cbs->on_ide_voice_cancel(p->cbs->user_data);
        } else if (p->cbs && p->cbs->on_ide_voice_hold) {
            p->cbs->on_ide_voice_hold(false, p->cbs->user_data);
        }
    }
}

static void build_sessions_view(cpet_page_ai_lab_t *p)
{
    p->view_sessions = lv_obj_create(p->root);
    cpet_ds_make_container(p->view_sessions);
    lv_obj_set_size(p->view_sessions, CPET_SCREEN_W, CPET_SCREEN_H);

    /* 1. 顶部安全导航栏 */
    cpet_ds_create_app_header(
        p->view_sessions, "AI 试验工坊", "离线模式", CPET_COL_AMBER, false,
        on_sessions_back, NULL, p, &p->hdr_sessions);

    /* 1b. [试验功能] 能力边界提示条 (x=26..384, y=52..94, h=42) */
    lv_obj_t *exp_bar = lv_obj_create(p->view_sessions);
    lv_obj_remove_style_all(exp_bar);
    lv_obj_set_size(exp_bar, 358, 42);
    lv_obj_set_pos(exp_bar, 26, 52);
    lv_obj_set_style_radius(exp_bar, 14, 0);
    lv_obj_set_style_bg_color(exp_bar, lv_color_hex(0x1E1B12), 0);
    lv_obj_set_style_bg_opa(exp_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(exp_bar, 1, 0);
    lv_obj_set_style_border_color(exp_bar, lv_color_hex(CPET_COL_AMBER), 0);
    lv_obj_set_style_border_opa(exp_bar, LV_OPA_50, 0);
    lv_obj_clear_flag(exp_bar, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *exp_pill = cpet_ds_create_pill(
        exp_bar, "试验功能", CPET_COL_AMBER, CPET_COL_AMBER, LV_OPA_20);
    lv_obj_align(exp_pill, LV_ALIGN_LEFT_MID, 10, 0);

    lv_obj_t *exp_sub = lv_label_create(exp_bar);
    lv_obj_set_style_text_font(exp_sub, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(exp_sub, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_long_mode(exp_sub, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(exp_sub, 252);
    lv_label_set_text(exp_sub, "实验性微技能工坊 · 仅支持轻量计时/传感器/声光小工具");
    lv_obj_align(exp_sub, LV_ALIGN_LEFT_MID, 96, 0);

    /* 2. 醒目的「+ 新建应用」主卡片按钮 (x=26..384, y=100..164, w=358, h=64) */
    lv_obj_t *new_card = lv_btn_create(p->view_sessions);
    lv_obj_remove_style_all(new_card);
    lv_obj_set_size(new_card, 358, 64);
    lv_obj_set_pos(new_card, 26, 100);
    lv_obj_set_style_radius(new_card, 20, 0);
    lv_obj_set_style_bg_color(new_card, lv_color_hex(0x0D2940), 0);
    lv_obj_set_style_bg_opa(new_card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(new_card, 1, 0);
    lv_obj_set_style_border_color(new_card, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_border_opa(new_card, LV_OPA_80, 0);
    lv_obj_set_style_shadow_width(new_card, 0, 0);
    lv_obj_set_style_bg_color(new_card, lv_color_hex(0x123856), LV_STATE_PRESSED);
    lv_obj_add_event_cb(new_card, on_new_app_click, LV_EVENT_CLICKED, p);

    lv_obj_t *plus_badge = lv_obj_create(new_card);
    lv_obj_remove_style_all(plus_badge);
    lv_obj_set_size(plus_badge, 40, 40);
    lv_obj_set_style_radius(plus_badge, CPET_RADIUS_PILL, 0);
    lv_obj_set_style_bg_color(plus_badge, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_bg_opa(plus_badge, LV_OPA_COVER, 0);
    lv_obj_align(plus_badge, LV_ALIGN_LEFT_MID, 14, 0);

    lv_obj_t *plus_ic = lv_label_create(plus_badge);
    lv_obj_set_style_text_font(plus_ic, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(plus_ic, lv_color_hex(CPET_COL_BG), 0);
    lv_label_set_text(plus_ic, CPET_ICON_PLUS);
    lv_obj_center(plus_ic);

    lv_obj_t *nt = lv_label_create(new_card);
    lv_obj_set_style_text_font(nt, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(nt, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(nt, "新建微技能 [试验]");
    lv_obj_set_pos(nt, 66, 9);

    lv_obj_t *ns = lv_label_create(new_card);
    lv_obj_set_style_text_font(ns, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(ns, lv_color_hex(CPET_COL_CYAN), 0);
    lv_label_set_text(ns, "仅限轻量计时/传感/声光小工具");
    lv_obj_set_pos(ns, 66, 34);

    /* 3. 会话列表标题 */
    lv_obj_t *sec = lv_label_create(p->view_sessions);
    lv_obj_set_style_text_font(sec, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(sec, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(sec, "已有微技能会话");
    lv_obj_set_pos(sec, 28, 172);

    /* 4. 已有 AI 应用会话列表卡片 (y=196..452, w=358) */
    lv_obj_t *list = lv_obj_create(p->view_sessions);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, 358, 256);
    lv_obj_set_pos(list, 26, 196);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 10, 0);

    p->empty_sess_lbl = lv_label_create(list);
    lv_obj_set_style_text_font(p->empty_sess_lbl, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->empty_sess_lbl, lv_color_hex(CPET_COL_TEXT_MUTED), 0);
    lv_obj_set_style_text_align(p->empty_sess_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(p->empty_sess_lbl, 350);
    lv_obj_set_style_pad_top(p->empty_sess_lbl, 36, 0);
    lv_label_set_text(p->empty_sess_lbl, "还没有自制微技能\n点击上方「+ 新建微技能」开始创作");

    for (uint8_t i = 0; i < CPET_AI_MAX_SKILLS; i++) {
        lv_obj_t *card = cpet_ds_create_card(list, 358, 78);
        lv_obj_set_style_radius(card, 20, 0);
        lv_obj_set_style_pad_left(card, 14, 0);
        lv_obj_set_style_pad_right(card, 14, 0);
        lv_obj_set_style_pad_top(card, 10, 0);
        lv_obj_set_style_pad_bottom(card, 10, 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(CPET_COL_ELEVATED), LV_STATE_PRESSED);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *nm = lv_label_create(card);
        lv_obj_set_style_text_font(nm, CPET_FONT_20, 0);
        lv_obj_set_style_text_color(nm, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
        lv_obj_set_pos(nm, 0, 2);

        lv_obj_t *ver = cpet_ds_create_pill(card, "v1", CPET_COL_PURPLE, CPET_COL_PURPLE, LV_OPA_20);
        lv_obj_set_pos(ver, 106, 2);

        lv_obj_t *dot = lv_obj_create(card);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 8, 8);
        lv_obj_set_style_radius(dot, 4, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(CPET_COL_MINT), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_pos(dot, 160, 10);

        lv_obj_t *sm = lv_label_create(card);
        lv_obj_set_style_text_font(sm, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(sm, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
        lv_label_set_long_mode(sm, LV_LABEL_LONG_DOT);
        lv_obj_set_width(sm, 296);
        lv_obj_set_pos(sm, 0, 32);

        lv_obj_t *arrow = lv_label_create(card);
        lv_obj_set_style_text_font(arrow, CPET_FONT_ICON_20, 0);
        lv_obj_set_style_text_color(arrow, lv_color_hex(CPET_COL_TEXT_MUTED), 0);
        lv_label_set_text(arrow, CPET_ICON_CHEVRON_RIGHT);
        lv_obj_align(arrow, LV_ALIGN_RIGHT_MID, 0, 0);

        s_sess_ctx[i].page = p;
        s_sess_ctx[i].idx = i;
        lv_obj_add_event_cb(card, on_sess_card_click, LV_EVENT_CLICKED, &s_sess_ctx[i]);

        p->sess_cards[i] = card;
        p->sess_names[i] = nm;
        p->sess_vers[i] = ver;
        p->sess_dots[i] = dot;
        p->sess_sums[i] = sm;
    }
}

static void build_debug_view(cpet_page_ai_lab_t *p)
{
    p->view_debug = lv_obj_create(p->root);
    cpet_ds_make_container(p->view_debug);
    lv_obj_set_size(p->view_debug, CPET_SCREEN_W, CPET_SCREEN_H);

    /* 1. 顶部安全导航栏: ← + 标题 + [运行/停止] 胶囊按钮 */
    cpet_ds_create_app_header(
        p->view_debug, "新建微技能", "运行", CPET_COL_CYAN, true,
        on_debug_back, on_test_run_click, p, &p->hdr_debug);

    /* 2. 中部多轮调试气泡流 (y=54..292, x=20..390) */
    p->dbg_chat = lv_obj_create(p->view_debug);
    lv_obj_remove_style_all(p->dbg_chat);
    lv_obj_set_size(p->dbg_chat, 370, 238);
    lv_obj_set_pos(p->dbg_chat, 20, 54);
    lv_obj_set_style_bg_opa(p->dbg_chat, LV_OPA_TRANSP, 0);
    lv_obj_set_scroll_dir(p->dbg_chat, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p->dbg_chat, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(p->dbg_chat, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(p->dbg_chat, 8, 0);
    lv_obj_set_style_pad_top(p->dbg_chat, 4, 0);

    for (uint8_t i = 0; i < CPET_IDE_MAX_TURNS; i++) {
        lv_obj_t *row = lv_obj_create(p->dbg_chat);
        cpet_ds_make_container(row);
        lv_obj_set_width(row, 370);
        lv_obj_set_height(row, LV_SIZE_CONTENT);

        lv_obj_t *card = lv_obj_create(row);
        lv_obj_remove_style_all(card);
        lv_obj_set_size(card, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_max_width(card, 304, 0);
        lv_obj_set_style_radius(card, 16, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_pad_left(card, 12, 0);
        lv_obj_set_style_pad_right(card, 12, 0);
        lv_obj_set_style_pad_top(card, 8, 0);
        lv_obj_set_style_pad_bottom(card, 8, 0);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *lbl = lv_label_create(card);
        lv_obj_set_style_text_font(lbl, CPET_FONT_16, 0);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_max_width(lbl, 276, 0);

        p->dbg_rows[i] = row;
        p->dbg_cards[i] = card;
        p->dbg_lbls[i] = lbl;
    }

    /* 2b. 单技能操作条: [运行/停止] [回滚] [删除] (y=296..328, x=22..388, h=32) */
    p->action_bar = lv_obj_create(p->view_debug);
    cpet_ds_make_container(p->action_bar);
    lv_obj_set_size(p->action_bar, 366, 32);
    lv_obj_set_pos(p->action_bar, 22, 296);
    lv_obj_set_flex_flow(p->action_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(p->action_bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    p->btn_run = cpet_ds_create_button(
        p->action_bar, "运行", 116, 30, CPET_COL_CYAN_DARK, CPET_COL_CYAN, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(p->btn_run, 15, 0);
    lv_obj_set_style_border_width(p->btn_run, 1, 0);
    lv_obj_set_style_border_color(p->btn_run, lv_color_hex(CPET_COL_CYAN), 0);
    p->lbl_btn_run = lv_obj_get_child(p->btn_run, 0);
    lv_obj_add_event_cb(p->btn_run, on_test_run_click, LV_EVENT_CLICKED, p);

    p->btn_rollback = cpet_ds_create_button(
        p->action_bar, "回滚版本", 116, 30, CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(p->btn_rollback, 15, 0);
    lv_obj_set_style_border_width(p->btn_rollback, 1, 0);
    lv_obj_set_style_border_color(p->btn_rollback, lv_color_hex(CPET_COL_BORDER), 0);
    lv_obj_add_event_cb(p->btn_rollback, on_rollback_click, LV_EVENT_CLICKED, p);

    p->btn_delete = cpet_ds_create_button(
        p->action_bar, "删除", 116, 30, 0x2B121C, CPET_COL_CORAL, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(p->btn_delete, 15, 0);
    lv_obj_set_style_border_width(p->btn_delete, 1, 0);
    lv_obj_set_style_border_color(p->btn_delete, lv_color_hex(CPET_COL_CORAL), 0);
    lv_obj_add_event_cb(p->btn_delete, on_delete_click, LV_EVENT_CLICKED, p);

    /* 3. 紧凑构建状态卡 (y=334..410, x=22..388, h=76) */
    p->build_card = lv_obj_create(p->view_debug);
    lv_obj_remove_style_all(p->build_card);
    lv_obj_set_size(p->build_card, 366, 76);
    lv_obj_set_pos(p->build_card, 22, 334);
    lv_obj_set_style_radius(p->build_card, 18, 0);
    lv_obj_set_style_bg_color(p->build_card, lv_color_hex(0x0F1C2B), 0);
    lv_obj_set_style_bg_opa(p->build_card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(p->build_card, 1, 0);
    lv_obj_set_style_border_color(p->build_card, lv_color_hex(CPET_COL_MINT), 0);
    lv_obj_set_style_border_opa(p->build_card, LV_OPA_50, 0);
    lv_obj_set_style_pad_left(p->build_card, 14, 0);
    lv_obj_set_style_pad_right(p->build_card, 14, 0);
    lv_obj_clear_flag(p->build_card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ic_build = lv_label_create(p->build_card);
    lv_obj_set_style_text_font(ic_build, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(ic_build, lv_color_hex(CPET_COL_MINT), 0);
    lv_label_set_text(ic_build, CPET_ICON_CHECK);
    lv_obj_set_pos(ic_build, 0, 11);

    p->lbl_build_status = lv_label_create(p->build_card);
    lv_obj_set_style_text_font(p->lbl_build_status, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_build_status, lv_color_hex(CPET_COL_MINT), 0);
    lv_label_set_long_mode(p->lbl_build_status, LV_LABEL_LONG_DOT);
    lv_obj_set_width(p->lbl_build_status, 314);
    lv_label_set_text(p->lbl_build_status, "待命 · 说出或输入你想写的小工具");
    lv_obj_set_pos(p->lbl_build_status, 24, 12);

    p->lbl_memory_hint = lv_label_create(p->build_card);
    lv_obj_set_style_text_font(p->lbl_memory_hint, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_memory_hint, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_long_mode(p->lbl_memory_hint, LV_LABEL_LONG_DOT);
    lv_obj_set_width(p->lbl_memory_hint, 336);
    lv_label_set_text(p->lbl_memory_hint, "共享记忆已就绪");
    lv_obj_set_pos(p->lbl_memory_hint, 0, 40);

    /* 4. 底部输入栏：按住说话(主) + 键盘(辅) + 共享软键盘浮层 */
    cpet_ds_create_voice_bar(p->view_debug, on_dbg_voice_evt, on_dbg_kbd_toggle_click, p, &p->voice_bar);
    static const char *const kIdeQuick[4] = { "倒计时", "计步器", "亮灯", "提醒" };
    cpet_ds_create_kbd_overlay(
        p->view_debug, "描述想做或想改的功能...|", kIdeQuick,
        on_dbg_kbd_submit_cb, on_dbg_kbd_toggle_cb, p, &p->kbd);

    lv_obj_add_flag(p->view_debug, LV_OBJ_FLAG_HIDDEN);
}

cpet_page_ai_lab_t *cpet_page_ai_lab_create(lv_obj_t *parent,
                                            const cpet_ui_callbacks_t *cbs,
                                            cpet_nav_cb_t on_nav,
                                            void *nav_ud)
{
    cpet_page_ai_lab_t *p = (cpet_page_ai_lab_t *)calloc(1, sizeof(*p));
    p->cbs = cbs;
    p->on_nav = on_nav;
    p->nav_ud = nav_ud;

    p->root = lv_obj_create(parent);
    cpet_ds_make_container(p->root);
    lv_obj_set_size(p->root, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(p->root, lv_color_hex(CPET_COL_BG), 0);
    lv_obj_set_style_bg_opa(p->root, LV_OPA_COVER, 0);

    build_sessions_view(p);
    build_debug_view(p);
    return p;
}

void cpet_page_ai_lab_update(cpet_page_ai_lab_t *page, const cpet_ui_model_t *m)
{
    if (!page || !m) return;

    /* 1. 顶部在线状态胶囊 */
    char sbuf[32];
    if (m->ai_online) {
        snprintf(sbuf, sizeof(sbuf), "%s", m->ai_model[0] ? m->ai_model : "DeepSeek");
        cpet_ds_update_pill(page->hdr_sessions.right_pill, sbuf, CPET_COL_MINT);
    } else {
        cpet_ds_update_pill(page->hdr_sessions.right_pill, "离线模式", CPET_COL_AMBER);
    }

    /* 2. 会话列表填充（仅真实已安装微技能；无技能时显示空态提示） */
    uint8_t scnt = m->ide_session_count;
    const cpet_ide_session_t *slist = m->ide_sessions;
    if (scnt > CPET_AI_MAX_SKILLS) scnt = CPET_AI_MAX_SKILLS;

    if (scnt == 0) {
        lv_obj_clear_flag(page->empty_sess_lbl, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(page->empty_sess_lbl, LV_OBJ_FLAG_HIDDEN);
    }

    for (uint8_t i = 0; i < CPET_AI_MAX_SKILLS; i++) {
        if (i >= scnt) {
            lv_obj_add_flag(page->sess_cards[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(page->sess_cards[i], LV_OBJ_FLAG_HIDDEN);
        const cpet_ide_session_t *it = &slist[i];
        lv_label_set_text(page->sess_names[i], it->app_name);

        char vbuf[12];
        snprintf(vbuf, sizeof(vbuf), "v%u", (unsigned)(it->version ? it->version : 1));
        cpet_ds_update_pill(page->sess_vers[i], vbuf, CPET_COL_PURPLE);

        if (it->running) lv_obj_clear_flag(page->sess_dots[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(page->sess_dots[i], LV_OBJ_FLAG_HIDDEN);

        lv_label_set_text(page->sess_sums[i], it->summary);
    }

    /* 3. 同步视图态与当前激活技能索引（绝不把 0xFF 夹断为 0） */
    if (!page->local_view_override) {
        page->in_debug = m->ide_debug_view;
        page->active_idx = m->ide_active_idx;
    } else if (page->in_debug == m->ide_debug_view) {
        page->local_view_override = false;
        page->active_idx = m->ide_active_idx;
    }

    const uint8_t idx = page->active_idx;
    const bool is_new = (idx == 0xFFu || scnt == 0 || idx >= scnt);
    if (is_new) {
        lv_label_set_text(page->hdr_debug.lbl_title, "新建微技能");
        if (page->hdr_debug.right_pill) {
            lv_obj_add_flag(page->hdr_debug.right_pill, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        char hdr_t[48];
        const cpet_ide_session_t *cur = &slist[idx];
        snprintf(hdr_t, sizeof(hdr_t), "%s v%u",
                 cur->app_name[0] ? cur->app_name : "微技能",
                 (unsigned)(cur->version ? cur->version : 1));
        lv_label_set_text(page->hdr_debug.lbl_title, hdr_t);
        const char *run_txt = cur->running ? "停止" : "运行";
        if (page->hdr_debug.right_pill) {
            lv_obj_clear_flag(page->hdr_debug.right_pill, LV_OBJ_FLAG_HIDDEN);
            lv_obj_t *hl = lv_obj_get_child(page->hdr_debug.right_pill, 0);
            if (hl) lv_label_set_text(hl, run_txt);
            lv_obj_set_style_bg_color(page->hdr_debug.right_pill,
                lv_color_hex(cur->running ? CPET_COL_CORAL : CPET_COL_CYAN), 0);
        }
        if (page->lbl_btn_run) {
            lv_label_set_text(page->lbl_btn_run, run_txt);
            lv_obj_set_style_text_color(page->lbl_btn_run,
                lv_color_hex(cur->running ? CPET_COL_CORAL : CPET_COL_CYAN), 0);
        }
        if (page->btn_run) {
            lv_obj_set_style_border_color(page->btn_run,
                lv_color_hex(cur->running ? CPET_COL_CORAL : CPET_COL_CYAN), 0);
        }
    }

    cpet_chat_msg_t empty_dbg;
    uint8_t dcnt = m->ide_debug_count;
    const cpet_chat_msg_t *dlist = m->ide_debug_msgs;
    if (dcnt == 0) {
        memset(&empty_dbg, 0, sizeof(empty_dbg));
        empty_dbg.is_user = false;
        snprintf(empty_dbg.text, sizeof(empty_dbg.text),
                 is_new ? "请按住下方说话或点键盘，告诉我你想创造的轻量小工具（如：倒计时、计步、摇一摇亮灯）。"
                        : "请说出或输入你希望如何修改当前微技能，构建结果与自检信息将显示在这里。");
        dlist = &empty_dbg;
        dcnt = 1;
    }
    if (dcnt > CPET_IDE_MAX_TURNS) dcnt = CPET_IDE_MAX_TURNS;

    for (uint8_t i = 0; i < CPET_IDE_MAX_TURNS; i++) {
        if (i >= dcnt) {
            lv_obj_add_flag(page->dbg_rows[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(page->dbg_rows[i], LV_OBJ_FLAG_HIDDEN);
        bool is_u = dlist[i].is_user;
        lv_obj_t *c = page->dbg_cards[i];
        lv_obj_t *l = page->dbg_lbls[i];
        if (is_u) {
            lv_obj_set_style_bg_color(c, lv_color_hex(CPET_COL_CYAN_DARK), 0);
            lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
            lv_obj_set_style_border_color(c, lv_color_hex(CPET_COL_CYAN), 0);
            lv_obj_set_style_border_opa(c, LV_OPA_50, 0);
            lv_obj_set_style_text_color(l, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
            lv_obj_align(c, LV_ALIGN_RIGHT_MID, 0, 0);
        } else {
            lv_obj_set_style_bg_color(c, lv_color_hex(0x16142A), 0);
            lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
            lv_obj_set_style_border_color(c, lv_color_hex(CPET_COL_PURPLE), 0);
            lv_obj_set_style_border_opa(c, LV_OPA_60, 0);
            lv_obj_set_style_text_color(l, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
            lv_obj_align(c, LV_ALIGN_LEFT_MID, 0, 0);
        }
        char clean_dbg[256];
        cpet_lvgl_sanitize_utf8(clean_dbg, dlist[i].text, sizeof(clean_dbg));
        lv_label_set_text(l, clean_dbg);
        lv_obj_set_width(l, strlen(clean_dbg) > 34 ? 276 : LV_SIZE_CONTENT);
    }
    if (m->ide_debug_count != page->last_dbg_count ||
        m->ide_debug_seq != page->last_dbg_seq) {
        page->last_dbg_count = m->ide_debug_count;
        page->last_dbg_seq = m->ide_debug_seq;
        lv_obj_update_layout(page->dbg_chat);
        lv_obj_scroll_to_y(page->dbg_chat, LV_COORD_MAX, LV_ANIM_OFF);
    }

    if (m->ide_build_status[0]) {
        lv_label_set_text(page->lbl_build_status, m->ide_build_status);
    }
    if (m->ide_memory_hint[0]) {
        lv_label_set_text(page->lbl_memory_hint, m->ide_memory_hint);
    }

    cpet_ds_voice_bar_set_listening(&page->voice_bar, m->voice_listening);
    if (page->voice_bar.lbl_voice) {
        lv_label_set_long_mode(page->voice_bar.lbl_voice, LV_LABEL_LONG_DOT);
        lv_obj_set_style_max_width(page->voice_bar.lbl_voice, 165, 0);
        if (m->voice_subtitle[0]) {
            char clean_sub[160];
            cpet_lvgl_sanitize_utf8(clean_sub, m->voice_subtitle, sizeof(clean_sub));
            lv_label_set_text(page->voice_bar.lbl_voice, clean_sub);
        } else if (!m->voice_listening) {
            lv_label_set_text(page->voice_bar.lbl_voice, "按住说话");
        }
    }

    apply_ide_view(page);
    if (page->in_debug) {
        apply_debug_layout(page, page->typing_open, is_new);
    }
}
