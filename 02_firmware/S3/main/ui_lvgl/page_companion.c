/**
 * @file page_companion.c
 * @brief 主屏 1：陪伴对话（全宽气泡流 + 共享记忆指示 + 语音主按钮 + 紧凑深色拼音软键盘浮层）
 */
#include "ui_pages.h"
#include "ui_theme_ds.h"
#include "pinyin_engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct cpet_page_companion {
    lv_obj_t *root;
    lv_obj_t *mem_dot;
    lv_obj_t *lbl_mem;
    cpet_page_dots_t dots;

    lv_obj_t *chat_list;
    lv_obj_t *bubble_rows[CPET_CHAT_MAX_MSGS];
    lv_obj_t *bubble_cards[CPET_CHAT_MAX_MSGS];
    lv_obj_t *bubble_tags[CPET_CHAT_MAX_MSGS];
    lv_obj_t *bubble_lbls[CPET_CHAT_MAX_MSGS];

    cpet_voice_bar_t voice_bar;

    /* 打字输入态：复用共享拼音+英文软键盘浮层 */
    cpet_kbd_overlay_t kbd;
    bool      local_typing;
    bool      typing_override;

    const cpet_ui_callbacks_t *cbs;
};

static void on_voice_event(lv_event_t *e)
{
    cpet_page_companion_t *p = (cpet_page_companion_t *)lv_event_get_user_data(e);
    if (!p) return;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        cpet_ds_voice_bar_set_listening(&p->voice_bar, true);
        if (p->cbs && p->cbs->on_companion_voice_hold) {
            p->cbs->on_companion_voice_hold(true, p->cbs->user_data);
        }
    } else if (code == LV_EVENT_PRESS_LOST) {
        cpet_ds_voice_bar_set_listening(&p->voice_bar, false);
        if (p->cbs && p->cbs->on_companion_voice_cancel) {
            p->cbs->on_companion_voice_cancel(p->cbs->user_data);
        } else if (p->cbs && p->cbs->on_companion_voice_hold) {
            p->cbs->on_companion_voice_hold(false, p->cbs->user_data);
        }
    } else if (code == LV_EVENT_RELEASED) {
        lv_indev_t *indev = lv_indev_get_act();
        const bool scrolling = (indev && lv_indev_get_scroll_obj(indev) != NULL);
        cpet_ds_voice_bar_set_listening(&p->voice_bar, false);
        if (scrolling && p->cbs && p->cbs->on_companion_voice_cancel) {
            p->cbs->on_companion_voice_cancel(p->cbs->user_data);
        } else if (p->cbs && p->cbs->on_companion_voice_hold) {
            p->cbs->on_companion_voice_hold(false, p->cbs->user_data);
        }
    }
}

static void apply_typing_layout(cpet_page_companion_t *p, bool typing)
{
    if (!p) return;
    if (typing) {
        lv_obj_set_size(p->chat_list, 374, 182);
        lv_obj_set_pos(p->chat_list, 18, 50);
        lv_obj_set_style_pad_row(p->chat_list, 5, 0);
        lv_obj_set_style_pad_top(p->chat_list, 2, 0);
        lv_obj_set_style_pad_bottom(p->chat_list, 2, 0);
        for (uint8_t i = 0; i < CPET_CHAT_MAX_MSGS; i++) {
            lv_obj_set_style_pad_top(p->bubble_cards[i], 6, 0);
            lv_obj_set_style_pad_bottom(p->bubble_cards[i], 6, 0);
            lv_obj_set_style_pad_row(p->bubble_cards[i], 2, 0);
        }
        lv_obj_add_flag(p->voice_bar.root, LV_OBJ_FLAG_HIDDEN);
        cpet_ds_kbd_set_visible(&p->kbd, true);
        lv_obj_update_layout(p->chat_list);
        lv_obj_scroll_to_y(p->chat_list, LV_COORD_MAX, LV_ANIM_OFF);
    } else {
        lv_obj_set_size(p->chat_list, 374, 360);
        lv_obj_set_pos(p->chat_list, 18, 54);
        lv_obj_set_style_pad_row(p->chat_list, 10, 0);
        lv_obj_set_style_pad_top(p->chat_list, 4, 0);
        lv_obj_set_style_pad_bottom(p->chat_list, 6, 0);
        for (uint8_t i = 0; i < CPET_CHAT_MAX_MSGS; i++) {
            lv_obj_set_style_pad_top(p->bubble_cards[i], 9, 0);
            lv_obj_set_style_pad_bottom(p->bubble_cards[i], 9, 0);
            lv_obj_set_style_pad_row(p->bubble_cards[i], 3, 0);
        }
        lv_obj_clear_flag(p->voice_bar.root, LV_OBJ_FLAG_HIDDEN);
        cpet_ds_kbd_set_visible(&p->kbd, false);
    }
}

static void on_kbd_toggle_click(lv_event_t *e)
{
    cpet_page_companion_t *p = (cpet_page_companion_t *)lv_event_get_user_data(e);
    if (!p) return;
    p->typing_override = true;
    p->local_typing = !p->local_typing;
    apply_typing_layout(p, p->local_typing);
}

static void on_companion_kbd_toggle(bool visible, void *ud)
{
    cpet_page_companion_t *p = (cpet_page_companion_t *)ud;
    if (!p) return;
    p->typing_override = true;
    p->local_typing = visible;
    apply_typing_layout(p, visible);
}

static void on_companion_kbd_submit(const char *text, void *ud)
{
    cpet_page_companion_t *p = (cpet_page_companion_t *)ud;
    if (!p || !text || !text[0]) return;
    if (p->cbs && p->cbs->on_companion_send_text) {
        p->cbs->on_companion_send_text(text, p->cbs->user_data);
    }
}

static void build_keyboard_overlay(cpet_page_companion_t *p)
{
    static const char *const kQuick[4] = { "你好", "帮我", "天气", "音乐" };
    cpet_ds_create_kbd_overlay(
        p->root, "输入拼音...|", kQuick,
        on_companion_kbd_submit, on_companion_kbd_toggle, p, &p->kbd);
}

cpet_page_companion_t *cpet_page_companion_create(lv_obj_t *parent, const cpet_ui_callbacks_t *cbs)
{
    cpet_page_companion_t *p = (cpet_page_companion_t *)calloc(1, sizeof(*p));
    p->cbs = cbs;

    p->root = lv_obj_create(parent);
    cpet_ds_make_container(p->root);
    lv_obj_set_size(p->root, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(p->root, lv_color_hex(CPET_COL_BG), 0);
    lv_obj_set_style_bg_opa(p->root, LV_OPA_COVER, 0);

    /* 1. 顶部安全区标题栏 (x=64..346, y=16..46, w=282) */
    lv_obj_t *hdr = lv_obj_create(p->root);
    cpet_ds_make_container(hdr);
    lv_obj_set_size(hdr, CPET_TOPBAR_W, CPET_TOPBAR_H);
    lv_obj_set_pos(hdr, CPET_TOPBAR_X, CPET_TOPBAR_Y);

    lv_obj_t *lbl_title = lv_label_create(hdr);
    lv_obj_set_style_text_font(lbl_title, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(lbl_title, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(lbl_title, "陪伴对话");
    lv_obj_align(lbl_title, LV_ALIGN_LEFT_MID, 0, 0);

    /* 绿色共享记忆指示圆点 + 文字 */
    p->mem_dot = lv_obj_create(hdr);
    lv_obj_remove_style_all(p->mem_dot);
    lv_obj_set_size(p->mem_dot, 8, 8);
    lv_obj_set_style_radius(p->mem_dot, 4, 0);
    lv_obj_set_style_bg_color(p->mem_dot, lv_color_hex(CPET_COL_MINT), 0);
    lv_obj_set_style_bg_opa(p->mem_dot, LV_OPA_COVER, 0);
    lv_obj_align(p->mem_dot, LV_ALIGN_LEFT_MID, 88, 1);

    p->lbl_mem = lv_label_create(hdr);
    lv_obj_set_style_text_font(p->lbl_mem, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_mem, lv_color_hex(CPET_COL_MINT), 0);
    lv_label_set_text(p->lbl_mem, "记忆已同步");
    lv_obj_align(p->lbl_mem, LV_ALIGN_LEFT_MID, 100, 0);

    /* 分页指示点（第1页高亮） */
    cpet_ds_create_inline_dots(hdr, 2, 0, &p->dots);
    lv_obj_align(p->dots.root, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 2. 中部全宽气泡流 (y=54..414) */
    p->chat_list = lv_obj_create(p->root);
    lv_obj_remove_style_all(p->chat_list);
    lv_obj_set_size(p->chat_list, 374, 360);
    lv_obj_set_pos(p->chat_list, 18, 54);
    lv_obj_set_style_bg_opa(p->chat_list, LV_OPA_TRANSP, 0);
    lv_obj_set_scroll_dir(p->chat_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p->chat_list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(p->chat_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(p->chat_list, 10, 0);
    lv_obj_set_style_pad_top(p->chat_list, 4, 0);
    lv_obj_set_style_pad_bottom(p->chat_list, 6, 0);

    for (uint8_t i = 0; i < CPET_CHAT_MAX_MSGS; i++) {
        lv_obj_t *row = lv_obj_create(p->chat_list);
        cpet_ds_make_container(row);
        lv_obj_set_width(row, 374);
        lv_obj_set_height(row, LV_SIZE_CONTENT);

        lv_obj_t *card = lv_obj_create(row);
        lv_obj_remove_style_all(card);
        lv_obj_set_size(card, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_max_width(card, 318, 0);
        lv_obj_set_style_radius(card, 18, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_pad_left(card, 14, 0);
        lv_obj_set_style_pad_right(card, 14, 0);
        lv_obj_set_style_pad_top(card, 9, 0);
        lv_obj_set_style_pad_bottom(card, 9, 0);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(card, 3, 0);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *tag = lv_label_create(card);
        lv_obj_set_style_text_font(tag, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(tag, lv_color_hex(CPET_COL_CYAN), 0);
        lv_label_set_text(tag, "猫 · 共享记忆");

        lv_obj_t *lbl = lv_label_create(card);
        lv_obj_set_style_text_font(lbl, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_max_width(lbl, 288, 0);
        lv_label_set_text(lbl, "");

        p->bubble_rows[i] = row;
        p->bubble_cards[i] = card;
        p->bubble_tags[i] = tag;
        p->bubble_lbls[i] = lbl;
    }

    /* 3. 底部输入栏（语音主胶囊 + 键盘辅按钮） */
    cpet_ds_create_voice_bar(p->root, on_voice_event, on_kbd_toggle_click, p, &p->voice_bar);

    /* 4. 打字态软键盘浮层 */
    build_keyboard_overlay(p);

    return p;
}

void cpet_page_companion_update(cpet_page_companion_t *page, const cpet_ui_model_t *m)
{
    if (!page || !m) return;

    /* 共享记忆状态 */
    bool synced = m->memory_synced || m->ai_online;
    lv_obj_set_style_bg_color(page->mem_dot,
        lv_color_hex(synced ? CPET_COL_MINT : CPET_COL_AMBER), 0);
    lv_obj_set_style_text_color(page->lbl_mem,
        lv_color_hex(synced ? CPET_COL_MINT : CPET_COL_AMBER), 0);
    lv_label_set_text(page->lbl_mem, synced ? "记忆已同步" : "本地记忆");

    uint8_t count = m->companion_msg_count;
    const cpet_chat_msg_t *msgs = m->companion_msgs;
    if (count > CPET_CHAT_MAX_MSGS) count = CPET_CHAT_MAX_MSGS;

    for (uint8_t i = 0; i < CPET_CHAT_MAX_MSGS; i++) {
        if (i >= count) {
            lv_obj_add_flag(page->bubble_rows[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(page->bubble_rows[i], LV_OBJ_FLAG_HIDDEN);
        bool is_u = msgs[i].is_user;
        lv_obj_t *card = page->bubble_cards[i];
        lv_obj_t *tag = page->bubble_tags[i];
        lv_obj_t *lbl = page->bubble_lbls[i];

        if (is_u) {
            lv_obj_add_flag(tag, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_bg_color(card, lv_color_hex(CPET_COL_CYAN_DARK), 0);
            lv_obj_set_style_bg_grad_dir(card, LV_GRAD_DIR_NONE, 0);
            lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
            lv_obj_set_style_border_color(card, lv_color_hex(CPET_COL_CYAN), 0);
            lv_obj_set_style_border_opa(card, LV_OPA_50, 0);
            lv_obj_align(card, LV_ALIGN_RIGHT_MID, 0, 0);
        } else {
            char tag_buf[64];
            const char *pname = m->pet_name[0] ? m->pet_name : "猫";
            snprintf(tag_buf, sizeof(tag_buf), "%s · 共享记忆", pname);
            cpet_lvgl_sanitize_utf8(tag_buf, tag_buf, sizeof(tag_buf));
            lv_label_set_text(tag, tag_buf);
            lv_obj_clear_flag(tag, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_bg_color(card, lv_color_hex(CPET_COL_CARD), 0);
            lv_obj_set_style_bg_grad_dir(card, LV_GRAD_DIR_NONE, 0);
            lv_obj_set_style_bg_opa(card, LV_OPA_90, 0);
            lv_obj_set_style_border_color(card, lv_color_hex(CPET_COL_BORDER), 0);
            lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
            lv_obj_align(card, LV_ALIGN_LEFT_MID, 0, 0);
        }

        char clean_msg[256];
        cpet_lvgl_sanitize_utf8(clean_msg, msgs[i].text, sizeof(clean_msg));
        lv_label_set_text(lbl, clean_msg);
        /* 仅短文本自动窄宽度，长文本限制在 288px 换行 */
        lv_obj_set_width(lbl, strlen(clean_msg) > 36 ? 288 : LV_SIZE_CONTENT);
    }

    cpet_ds_kbd_sync_external(&page->kbd, m->typing_pinyin, m->typing_candidates);

    bool typing = page->typing_override ? page->local_typing : m->typing_mode;
    if (!page->typing_override || m->typing_mode) {
        typing = m->typing_mode;
    }
    apply_typing_layout(page, typing);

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
}
