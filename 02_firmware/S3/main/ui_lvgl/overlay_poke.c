/**
 * @file overlay_poke.c
 * @brief 全局拍一拍弹窗浮层（支持 STAR / PAW / TEXT，4 秒自动隐藏，任意页面/锁屏可见）
 */
#include "ui_pages.h"
#include "ui_theme_ds.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct cpet_overlay_poke {
    lv_obj_t   *root;
    lv_obj_t   *row;
    lv_obj_t   *icon_box;
    lv_obj_t   *star_parts[5];
    lv_obj_t   *paw_parts[5];
    lv_obj_t   *text_col;
    lv_obj_t   *lbl_title;
    lv_obj_t   *lbl_body;
    lv_timer_t *hide_timer;
};

static void on_hide_timer(lv_timer_t *t)
{
    cpet_overlay_poke_t *ov = (cpet_overlay_poke_t *)t->user_data;
    if (!ov) return;
    /* repeat_count=1 的定时器在回调后会被 LVGL 自动释放，置空防止悬挂指针 */
    ov->hide_timer = NULL;
    if (ov->root) {
        lv_obj_add_flag(ov->root, LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_poke_card_click(lv_event_t *e)
{
    cpet_overlay_poke_t *ov = (cpet_overlay_poke_t *)lv_event_get_user_data(e);
    cpet_overlay_poke_hide(ov);
}

static lv_obj_t *make_shape(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                            lv_coord_t w, lv_coord_t h, lv_coord_t r)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, r, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(CPET_COL_MINT), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

cpet_overlay_poke_t *cpet_overlay_poke_create(lv_obj_t *parent)
{
    if (!parent) return NULL;
    cpet_ds_init();

    cpet_overlay_poke_t *ov = (cpet_overlay_poke_t *)calloc(1, sizeof(*ov));
    if (!ov) return NULL;

    ov->root = lv_obj_create(parent);
    lv_obj_remove_style_all(ov->root);
    lv_obj_set_size(ov->root, 316, 128);
    lv_obj_align(ov->root, LV_ALIGN_CENTER, 0, -16);
    lv_obj_set_style_radius(ov->root, 24, 0);
    lv_obj_set_style_bg_color(ov->root, lv_color_hex(CPET_COL_CARD), 0);
    lv_obj_set_style_bg_opa(ov->root, LV_OPA_90, 0);
    lv_obj_set_style_border_width(ov->root, 2, 0);
    lv_obj_set_style_border_color(ov->root, lv_color_hex(CPET_COL_MINT), 0);
    lv_obj_set_style_border_opa(ov->root, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(ov->root, 0, 0);
    lv_obj_set_style_pad_left(ov->root, 18, 0);
    lv_obj_set_style_pad_right(ov->root, 18, 0);
    lv_obj_set_style_pad_top(ov->root, 14, 0);
    lv_obj_set_style_pad_bottom(ov->root, 14, 0);
    lv_obj_clear_flag(ov->root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(ov->root, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(ov->root, on_poke_card_click, LV_EVENT_CLICKED, ov);

    ov->row = lv_obj_create(ov->root);
    cpet_ds_make_container(ov->row);
    lv_obj_set_size(ov->row, 280, 100);
    lv_obj_set_flex_flow(ov->row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ov->row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(ov->row, 14, 0);
    lv_obj_clear_flag(ov->row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(ov->row);

    /* 左侧图形徽章 (52x52)：支持纯矢量星芒或猫爪 */
    ov->icon_box = lv_obj_create(ov->row);
    lv_obj_remove_style_all(ov->icon_box);
    lv_obj_set_size(ov->icon_box, 52, 52);
    lv_obj_set_style_radius(ov->icon_box, 18, 0);
    lv_obj_set_style_bg_color(ov->icon_box, lv_color_hex(CPET_COL_ELEVATED), 0);
    lv_obj_set_style_bg_opa(ov->icon_box, LV_OPA_COVER, 0);
    lv_obj_clear_flag(ov->icon_box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    /* 星芒图形（十字光芒 + 核心菱柱 + 伴星点缀） */
    ov->star_parts[0] = make_shape(ov->icon_box, 23,  8,  6, 36, CPET_RADIUS_PILL);
    ov->star_parts[1] = make_shape(ov->icon_box,  8, 23, 36,  6, CPET_RADIUS_PILL);
    ov->star_parts[2] = make_shape(ov->icon_box, 19, 19, 14, 14, 5);
    ov->star_parts[3] = make_shape(ov->icon_box, 37, 10,  6,  6, CPET_RADIUS_PILL);
    ov->star_parts[4] = make_shape(ov->icon_box,  9, 36,  5,  5, CPET_RADIUS_PILL);

    /* 猫爪图形（4 趾豆 + 1 掌垫） */
    ov->paw_parts[0] = make_shape(ov->icon_box,  7, 15,  8, 10, CPET_RADIUS_PILL);
    ov->paw_parts[1] = make_shape(ov->icon_box, 16,  9,  8, 10, CPET_RADIUS_PILL);
    ov->paw_parts[2] = make_shape(ov->icon_box, 27,  9,  8, 10, CPET_RADIUS_PILL);
    ov->paw_parts[3] = make_shape(ov->icon_box, 36, 15,  8, 10, CPET_RADIUS_PILL);
    ov->paw_parts[4] = make_shape(ov->icon_box, 14, 24, 24, 18, 9);

    /* 右侧文字区 */
    ov->text_col = lv_obj_create(ov->row);
    cpet_ds_make_container(ov->text_col);
    lv_obj_set_size(ov->text_col, 210, 96);
    lv_obj_set_flex_flow(ov->text_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(ov->text_col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(ov->text_col, 6, 0);
    lv_obj_clear_flag(ov->text_col, LV_OBJ_FLAG_CLICKABLE);

    ov->lbl_title = lv_label_create(ov->text_col);
    lv_obj_set_width(ov->lbl_title, 208);
    lv_obj_set_style_text_font(ov->lbl_title, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(ov->lbl_title, lv_color_hex(CPET_COL_MINT), 0);
    lv_label_set_long_mode(ov->lbl_title, LV_LABEL_LONG_DOT);
    lv_label_set_text(ov->lbl_title, "收到拍一拍");

    ov->lbl_body = lv_label_create(ov->text_col);
    lv_obj_set_width(ov->lbl_body, 208);
    lv_obj_set_style_text_font(ov->lbl_body, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(ov->lbl_body, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_long_mode(ov->lbl_body, LV_LABEL_LONG_WRAP);
    lv_label_set_text(ov->lbl_body, "拍了拍你");

    return ov;
}

void cpet_overlay_poke_hide(cpet_overlay_poke_t *ov)
{
    if (!ov) return;
    if (ov->hide_timer) {
        lv_timer_del(ov->hide_timer);
        ov->hide_timer = NULL;
    }
    if (ov->root) {
        lv_obj_add_flag(ov->root, LV_OBJ_FLAG_HIDDEN);
    }
}

void cpet_overlay_poke_show(cpet_overlay_poke_t *ov,
                            const char *sender_name,
                            uint8_t screen_style,
                            uint32_t accent_rgb,
                            const char *custom_text)
{
    if (!ov || !ov->root) return;
    if (screen_style == CPET_POKE_UI_NONE) {
        cpet_overlay_poke_hide(ov);
        return;
    }

    const uint32_t rgb = accent_rgb & 0xFFFFFFu;
    const lv_color_t col = lv_color_hex(rgb ? rgb : CPET_COL_MINT);

    lv_obj_set_style_border_color(ov->root, col, 0);
    lv_obj_set_style_shadow_color(ov->root, col, 0);
    lv_obj_set_style_text_color(ov->lbl_title, col, 0);

    for (int i = 0; i < 5; i++) {
        lv_obj_set_style_bg_color(ov->star_parts[i], col, 0);
        lv_obj_set_style_bg_color(ov->paw_parts[i], col, 0);
    }

    if (screen_style == CPET_POKE_UI_TEXT) {
        lv_obj_add_flag(ov->icon_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(ov->text_col, 276);
        lv_obj_set_width(ov->lbl_title, 274);
        lv_obj_set_width(ov->lbl_body, 274);
    } else {
        lv_obj_clear_flag(ov->icon_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(ov->text_col, 210);
        lv_obj_set_width(ov->lbl_title, 208);
        lv_obj_set_width(ov->lbl_body, 208);
        const bool show_paw = (screen_style == CPET_POKE_UI_PAW);
        for (int i = 0; i < 5; i++) {
            if (show_paw) {
                lv_obj_add_flag(ov->star_parts[i], LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(ov->paw_parts[i], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_clear_flag(ov->star_parts[i], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(ov->paw_parts[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    const char *who = (sender_name && sender_name[0]) ? sender_name : "好友";
    char title_buf[72];
    char body_buf[80];
    if (custom_text && custom_text[0]) {
        snprintf(title_buf, sizeof(title_buf), "%s 拍了拍你", who);
        snprintf(body_buf, sizeof(body_buf), "%s", custom_text);
    } else {
        snprintf(title_buf, sizeof(title_buf), "收到拍一拍");
        snprintf(body_buf, sizeof(body_buf), "%s 拍了拍你", who);
    }
    cpet_lvgl_sanitize_utf8(title_buf, title_buf, sizeof(title_buf));
    cpet_lvgl_sanitize_utf8(body_buf, body_buf, sizeof(body_buf));
    lv_label_set_text(ov->lbl_title, title_buf);
    lv_label_set_text(ov->lbl_body, body_buf);

    lv_obj_clear_flag(ov->root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(ov->root);

    if (ov->hide_timer) {
        lv_timer_del(ov->hide_timer);
        ov->hide_timer = NULL;
    }
    ov->hide_timer = lv_timer_create(on_hide_timer, 4000, ov);
    if (ov->hide_timer) {
        lv_timer_set_repeat_count(ov->hide_timer, 1);
    }
}
