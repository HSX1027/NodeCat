/**
 * @file ui_theme_ds.c
 * @brief Cyber-Cute OLED Design System 统一视觉构件与样式实现（CyberPet OS 2.0）
 */
#include "ui_theme_ds.h"
#include <stdio.h>
#include <string.h>

cpet_ds_styles_t g_cpet_ds;

void cpet_ds_init(void)
{
    if (g_cpet_ds.initialized) return;

    /* 深邃纯黑 AMOLED 屏幕底色 */
    lv_style_init(&g_cpet_ds.screen);
    lv_style_set_bg_color(&g_cpet_ds.screen, lv_color_hex(CPET_COL_BG));
    lv_style_set_bg_opa(&g_cpet_ds.screen, LV_OPA_COVER);
    lv_style_set_border_width(&g_cpet_ds.screen, 0);
    lv_style_set_pad_all(&g_cpet_ds.screen, 0);
    lv_style_set_text_color(&g_cpet_ds.screen, lv_color_hex(CPET_COL_TEXT_PRIMARY));
    lv_style_set_text_font(&g_cpet_ds.screen, CPET_FONT_20);

    /* 一级圆角卡片 #131A26 + 1px 微亮描边 #24344D */
    lv_style_init(&g_cpet_ds.card);
    lv_style_set_bg_color(&g_cpet_ds.card, lv_color_hex(CPET_COL_CARD));
    lv_style_set_bg_opa(&g_cpet_ds.card, LV_OPA_COVER);
    lv_style_set_radius(&g_cpet_ds.card, CPET_RADIUS_CARD);
    lv_style_set_border_color(&g_cpet_ds.card, lv_color_hex(CPET_COL_BORDER));
    lv_style_set_border_width(&g_cpet_ds.card, 1);
    lv_style_set_border_opa(&g_cpet_ds.card, LV_OPA_COVER);
    lv_style_set_pad_all(&g_cpet_ds.card, 14);

    /* 二级浮层卡片 #1B2638 */
    lv_style_init(&g_cpet_ds.card_elevated);
    lv_style_set_bg_color(&g_cpet_ds.card_elevated, lv_color_hex(CPET_COL_ELEVATED));
    lv_style_set_bg_opa(&g_cpet_ds.card_elevated, LV_OPA_COVER);
    lv_style_set_radius(&g_cpet_ds.card_elevated, CPET_RADIUS_BTN);
    lv_style_set_border_color(&g_cpet_ds.card_elevated, lv_color_hex(CPET_COL_BORDER));
    lv_style_set_border_width(&g_cpet_ds.card_elevated, 1);
    lv_style_set_pad_all(&g_cpet_ds.card_elevated, 10);

    /* 胶囊标签 */
    lv_style_init(&g_cpet_ds.pill);
    lv_style_set_radius(&g_cpet_ds.pill, CPET_RADIUS_PILL);
    lv_style_set_border_width(&g_cpet_ds.pill, 1);
    lv_style_set_border_opa(&g_cpet_ds.pill, LV_OPA_40);
    lv_style_set_pad_left(&g_cpet_ds.pill, 10);
    lv_style_set_pad_right(&g_cpet_ds.pill, 10);
    lv_style_set_pad_top(&g_cpet_ds.pill, 3);
    lv_style_set_pad_bottom(&g_cpet_ds.pill, 3);

    /* 主交互大按钮 */
    lv_style_init(&g_cpet_ds.btn_primary);
    lv_style_set_bg_color(&g_cpet_ds.btn_primary, lv_color_hex(CPET_COL_CYAN));
    lv_style_set_bg_opa(&g_cpet_ds.btn_primary, LV_OPA_COVER);
    lv_style_set_radius(&g_cpet_ds.btn_primary, CPET_RADIUS_BTN);
    lv_style_set_border_width(&g_cpet_ds.btn_primary, 1);
    lv_style_set_border_color(&g_cpet_ds.btn_primary, lv_color_hex(0x7DD3FC));
    lv_style_set_border_opa(&g_cpet_ds.btn_primary, LV_OPA_50);
    lv_style_set_shadow_width(&g_cpet_ds.btn_primary, 0);

    /* 次级按钮 */
    lv_style_init(&g_cpet_ds.btn_secondary);
    lv_style_set_bg_color(&g_cpet_ds.btn_secondary, lv_color_hex(CPET_COL_ELEVATED));
    lv_style_set_bg_opa(&g_cpet_ds.btn_secondary, LV_OPA_COVER);
    lv_style_set_radius(&g_cpet_ds.btn_secondary, CPET_RADIUS_BTN);
    lv_style_set_border_color(&g_cpet_ds.btn_secondary, lv_color_hex(CPET_COL_BORDER));
    lv_style_set_border_width(&g_cpet_ds.btn_secondary, 1);

    /* 危险/退出按钮 */
    lv_style_init(&g_cpet_ds.btn_danger);
    lv_style_set_bg_color(&g_cpet_ds.btn_danger, lv_color_hex(CPET_COL_CORAL));
    lv_style_set_bg_opa(&g_cpet_ds.btn_danger, LV_OPA_COVER);
    lv_style_set_radius(&g_cpet_ds.btn_danger, CPET_RADIUS_BTN);
    lv_style_set_border_width(&g_cpet_ds.btn_danger, 1);
    lv_style_set_border_color(&g_cpet_ds.btn_danger, lv_color_hex(0xFDA4AF));
    lv_style_set_border_opa(&g_cpet_ds.btn_danger, LV_OPA_50);
    lv_style_set_shadow_width(&g_cpet_ds.btn_danger, 0);

    /* 文本样式层 */
    lv_style_init(&g_cpet_ds.title_26);
    lv_style_set_text_font(&g_cpet_ds.title_26, CPET_FONT_26);
    lv_style_set_text_color(&g_cpet_ds.title_26, lv_color_hex(CPET_COL_TEXT_PRIMARY));

    lv_style_init(&g_cpet_ds.body_20);
    lv_style_set_text_font(&g_cpet_ds.body_20, CPET_FONT_20);
    lv_style_set_text_color(&g_cpet_ds.body_20, lv_color_hex(CPET_COL_TEXT_PRIMARY));

    lv_style_init(&g_cpet_ds.caption_16);
    lv_style_set_text_font(&g_cpet_ds.caption_16, CPET_FONT_16);
    lv_style_set_text_color(&g_cpet_ds.caption_16, lv_color_hex(CPET_COL_TEXT_SECOND));

    g_cpet_ds.initialized = true;
}

void cpet_ds_make_container(lv_obj_t *obj)
{
    lv_obj_remove_style_all(obj);
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

lv_obj_t *cpet_ds_create_card(lv_obj_t *parent, lv_coord_t w, lv_coord_t h)
{
    cpet_ds_init();
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_remove_style_all(card);
    lv_obj_add_style(card, &g_cpet_ds.card, 0);
    lv_obj_set_size(card, w, h);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    return card;
}

lv_obj_t *cpet_ds_create_glass_card(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, lv_opa_t bg_opa)
{
    cpet_ds_init();
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, w, h);
    lv_obj_set_style_radius(card, CPET_RADIUS_CARD, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(CPET_COL_GLASS), 0);
    lv_obj_set_style_bg_opa(card, bg_opa, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x475569), 0);
    lv_obj_set_style_border_opa(card, LV_OPA_60, 0);
    lv_obj_set_style_pad_all(card, 12, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    return card;
}

lv_obj_t *cpet_ds_create_pill(lv_obj_t *parent, const char *text,
                              uint32_t fg_hex, uint32_t bg_hex, lv_opa_t bg_opa)
{
    cpet_ds_init();
    lv_obj_t *pill = lv_obj_create(parent);
    lv_obj_remove_style_all(pill);
    lv_obj_add_style(pill, &g_cpet_ds.pill, 0);
    lv_obj_set_size(pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(pill, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(pill, bg_opa, 0);
    lv_obj_set_style_border_color(pill, lv_color_hex(fg_hex), 0);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(pill, LV_OBJ_FLAG_EVENT_BUBBLE);

    lv_obj_t *lbl = lv_label_create(pill);
    lv_obj_set_style_text_font(lbl, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(fg_hex), 0);
    lv_label_set_text(lbl, text ? text : "");
    lv_obj_clear_flag(lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(lbl, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_center(lbl);
    return pill;
}

void cpet_lvgl_sanitize_utf8(char *dst, const char *src, size_t cap)
{
    if (!dst || cap == 0u) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }

    const uint8_t *s = (const uint8_t *)src;
    size_t i = 0u;
    size_t w = 0u;
    while (s[i] != '\0' && (w + 1u) < cap) {
        const uint8_t b0 = s[i];
        if (b0 < 0x80u) {
            dst[w++] = (char)b0;
            i += 1u;
        } else if ((b0 & 0xE0u) == 0xC0u) {
            const uint8_t b1 = s[i + 1u];
            if ((b1 & 0xC0u) != 0x80u) {
                i += 1u;
                continue;
            }
            const uint32_t cp = ((uint32_t)(b0 & 0x1Fu) << 6) | (uint32_t)(b1 & 0x3Fu);
            if (cp < 0x80u) {
                i += 2u;
                continue;
            }
            if ((w + 2u) >= cap) break;
            dst[w++] = (char)b0;
            dst[w++] = (char)b1;
            i += 2u;
        } else if ((b0 & 0xF0u) == 0xE0u) {
            const uint8_t b1 = s[i + 1u];
            if ((b1 & 0xC0u) != 0x80u) {
                i += 1u;
                continue;
            }
            const uint8_t b2 = s[i + 2u];
            if ((b2 & 0xC0u) != 0x80u) {
                i += 1u;
                continue;
            }
            const uint32_t cp = ((uint32_t)(b0 & 0x0Fu) << 12) |
                                ((uint32_t)(b1 & 0x3Fu) << 6) |
                                (uint32_t)(b2 & 0x3Fu);
            if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) {
                i += 3u;
                continue;
            }
            if ((cp >= 0xFE00u && cp <= 0xFE0Fu) ||
                (cp >= 0x200Bu && cp <= 0x200Du)) {
                i += 3u;
                continue;
            }
            if ((w + 3u) >= cap) break;
            dst[w++] = (char)b0;
            dst[w++] = (char)b1;
            dst[w++] = (char)b2;
            i += 3u;
        } else if ((b0 & 0xF8u) == 0xF0u) {
            const uint8_t b1 = s[i + 1u];
            const uint8_t b2 = (b1 != 0u) ? s[i + 2u] : 0u;
            const uint8_t b3 = (b2 != 0u) ? s[i + 3u] : 0u;
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
                i += 4u;
            } else {
                i += 1u;
            }
        } else {
            i += 1u;
        }
    }
    dst[w] = '\0';
}

void cpet_ds_update_pill(lv_obj_t *pill, const char *text, uint32_t fg_hex)
{
    if (!pill) return;
    lv_obj_set_style_border_color(pill, lv_color_hex(fg_hex), 0);
    lv_obj_t *lbl = lv_obj_get_child(pill, 0);
    if (lbl) {
        lv_obj_set_style_text_color(lbl, lv_color_hex(fg_hex), 0);
        if (text) {
            char clean[128];
            cpet_lvgl_sanitize_utf8(clean, text, sizeof(clean));
            lv_label_set_text(lbl, clean);
        }
    }
}

lv_obj_t *cpet_ds_create_button(lv_obj_t *parent, const char *text,
                                lv_coord_t w, lv_coord_t h,
                                uint32_t bg_hex, uint32_t fg_hex,
                                const lv_font_t *font, lv_obj_t **out_label)
{
    cpet_ds_init();
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_add_style(btn, &g_cpet_ds.btn_primary, 0);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_shadow_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_color(btn, lv_color_darken(lv_color_hex(bg_hex), LV_OPA_20), LV_STATE_PRESSED);
    if (bg_hex == CPET_COL_ELEVATED || bg_hex == CPET_COL_CARD || bg_hex == CPET_COL_GLASS) {
        lv_obj_set_style_shadow_opa(btn, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(btn, 1, 0);
        lv_obj_set_style_border_color(btn, lv_color_hex(CPET_COL_BORDER), 0);
    }

    lv_obj_t *lbl = lv_label_create(btn);
    lv_obj_set_style_text_font(lbl, font ? font : CPET_FONT_20, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(fg_hex), 0);
    lv_label_set_text(lbl, text ? text : "");
    lv_obj_center(lbl);
    if (out_label) *out_label = lbl;
    return btn;
}

/* ── 统一应用页安全区顶栏 (x=64..346, y=16..46) ── */
void cpet_ds_create_app_header(lv_obj_t *parent, const char *title,
                               const char *right_text, uint32_t right_col,
                               bool right_solid,
                               lv_event_cb_t on_back, lv_event_cb_t on_right, void *ud,
                               cpet_app_header_t *out)
{
    memset(out, 0, sizeof(*out));
    out->root = lv_obj_create(parent);
    cpet_ds_make_container(out->root);
    lv_obj_set_size(out->root, CPET_TOPBAR_W, CPET_TOPBAR_H);
    lv_obj_set_pos(out->root, CPET_TOPBAR_X, CPET_TOPBAR_Y);

    /* 返回按钮 (28x28 圆形) */
    out->btn_back = cpet_ds_create_button(
        out->root, CPET_ICON_CHEVRON_LEFT, 28, 28,
        CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, CPET_FONT_ICON_20, NULL);
    lv_obj_set_style_radius(out->btn_back, CPET_RADIUS_PILL, 0);
    lv_obj_align(out->btn_back, LV_ALIGN_LEFT_MID, 0, 0);
    if (on_back) {
        lv_obj_add_event_cb(out->btn_back, on_back, LV_EVENT_CLICKED, ud);
    }

    /* 标题 */
    out->lbl_title = lv_label_create(out->root);
    lv_obj_set_style_text_font(out->lbl_title, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(out->lbl_title, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_long_mode(out->lbl_title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(out->lbl_title, right_text ? 148 : 240);
    lv_label_set_text(out->lbl_title, title ? title : "");
    lv_obj_align(out->lbl_title, LV_ALIGN_LEFT_MID, 36, 0);

    /* 右侧胶囊或操作按钮 */
    if (right_text && right_text[0]) {
        if (right_solid) {
            out->right_pill = cpet_ds_create_button(
                out->root, right_text, LV_SIZE_CONTENT, 26,
                right_col, CPET_COL_BG, CPET_FONT_16, NULL);
            lv_obj_set_style_radius(out->right_pill, CPET_RADIUS_PILL, 0);
            lv_obj_set_style_pad_left(out->right_pill, 12, 0);
            lv_obj_set_style_pad_right(out->right_pill, 12, 0);
        } else {
            out->right_pill = cpet_ds_create_pill(
                out->root, right_text, right_col, right_col, LV_OPA_20);
        }
        lv_obj_align(out->right_pill, LV_ALIGN_RIGHT_MID, 0, 0);
        if (on_right) {
            lv_obj_add_flag(out->right_pill, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(out->right_pill, on_right, LV_EVENT_CLICKED, ud);
        }
    }
}

/* ── 内联分页点（用于顶部安全区栏） ── */
void cpet_ds_create_inline_dots(lv_obj_t *parent, uint8_t count, uint8_t active_idx, cpet_page_dots_t *out)
{
    memset(out, 0, sizeof(*out));
    if (count > CPET_PAGE_COUNT) count = CPET_PAGE_COUNT;
    out->count = count;

    out->root = lv_obj_create(parent);
    cpet_ds_make_container(out->root);
    lv_obj_set_size(out->root, LV_SIZE_CONTENT, 12);
    lv_obj_set_flex_flow(out->root, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(out->root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(out->root, 5, 0);

    for (uint8_t i = 0; i < count; i++) {
        lv_obj_t *d = lv_obj_create(out->root);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, 6, 6);
        lv_obj_set_style_radius(d, CPET_RADIUS_PILL, 0);
        lv_obj_set_style_bg_color(d, lv_color_hex(CPET_COL_TEXT_MUTED), 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_60, 0);
        out->dots[i] = d;
    }
    cpet_ds_update_page_dots(out, active_idx);
}

/* ── 顶部状态栏（缩进至安全区 x=64..346, y=16..46） ── */
void cpet_ds_create_status_bar(lv_obj_t *parent, cpet_status_bar_t *out)
{
    memset(out, 0, sizeof(*out));
    out->root = lv_obj_create(parent);
    cpet_ds_make_container(out->root);
    lv_obj_set_size(out->root, CPET_TOPBAR_W, CPET_TOPBAR_H);
    lv_obj_set_pos(out->root, CPET_TOPBAR_X, CPET_TOPBAR_Y);

    out->lbl_time = lv_label_create(out->root);
    lv_obj_set_style_text_font(out->lbl_time, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(out->lbl_time, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(out->lbl_time, "17:30");
    lv_obj_align(out->lbl_time, LV_ALIGN_LEFT_MID, 0, 0);

    /* 右侧状态组 */
    lv_obj_t *right = lv_obj_create(out->root);
    cpet_ds_make_container(right);
    lv_obj_set_size(right, 154, CPET_TOPBAR_H);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, 5, 0);
    lv_obj_align(right, LV_ALIGN_RIGHT_MID, 0, 0);

    out->lbl_wifi = lv_label_create(right);
    lv_obj_set_style_text_font(out->lbl_wifi, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(out->lbl_wifi, lv_color_hex(CPET_COL_CYAN), 0);
    lv_label_set_text(out->lbl_wifi, CPET_ICON_WIFI);

    out->lbl_bt = lv_label_create(right);
    lv_obj_set_style_text_font(out->lbl_bt, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(out->lbl_bt, lv_color_hex(CPET_COL_PURPLE), 0);
    lv_label_set_text(out->lbl_bt, CPET_ICON_BLUETOOTH);

    out->lbl_bat = lv_label_create(right);
    lv_obj_set_style_text_font(out->lbl_bat, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(out->lbl_bat, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(out->lbl_bat, "86%");

    lv_obj_t *bat_box = lv_obj_create(right);
    lv_obj_remove_style_all(bat_box);
    lv_obj_set_size(bat_box, 24, 12);
    lv_obj_set_style_radius(bat_box, 4, 0);
    lv_obj_set_style_border_width(bat_box, 1, 0);
    lv_obj_set_style_border_color(bat_box, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_obj_set_style_bg_opa(bat_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(bat_box, 2, 0);
    lv_obj_clear_flag(bat_box, LV_OBJ_FLAG_SCROLLABLE);

    out->bat_fill = lv_obj_create(bat_box);
    lv_obj_remove_style_all(out->bat_fill);
    lv_obj_set_size(out->bat_fill, 15, 6);
    lv_obj_set_style_radius(out->bat_fill, 2, 0);
    lv_obj_set_style_bg_color(out->bat_fill, lv_color_hex(CPET_COL_MINT), 0);
    lv_obj_set_style_bg_opa(out->bat_fill, LV_OPA_COVER, 0);
    lv_obj_align(out->bat_fill, LV_ALIGN_LEFT_MID, 0, 0);
}

void cpet_ds_update_status_bar(cpet_status_bar_t *bar, const cpet_ui_model_t *m)
{
    if (!bar || !m) return;
    lv_label_set_text(bar->lbl_time, m->time_str[0] ? m->time_str : "--:--");

    lv_obj_set_style_text_color(bar->lbl_wifi,
        lv_color_hex(m->wifi_connected ? CPET_COL_CYAN : 0x475569), 0);
    lv_obj_set_style_text_color(bar->lbl_bt,
        lv_color_hex(m->bt_connected ? CPET_COL_MINT : 0x475569), 0);

    char bat_buf[16];
    snprintf(bat_buf, sizeof(bat_buf), "%u%%", (unsigned)m->battery_pct);
    lv_label_set_text(bar->lbl_bat, bat_buf);

    lv_coord_t fill_w = (lv_coord_t)((18 * (m->battery_pct > 100 ? 100 : m->battery_pct)) / 100);
    if (fill_w < 2) fill_w = 2;
    lv_obj_set_width(bar->bat_fill, fill_w);

    uint32_t bat_col = CPET_COL_MINT;
    if (m->charging) bat_col = CPET_COL_CYAN;
    else if (m->battery_pct <= 20) bat_col = CPET_COL_CORAL;
    else if (m->battery_pct <= 40) bat_col = CPET_COL_AMBER;
    lv_obj_set_style_bg_color(bar->bat_fill, lv_color_hex(bat_col), 0);
}

/* ── 底部页码圆点指示器 ── */
void cpet_ds_create_page_dots(lv_obj_t *parent, uint8_t count, cpet_page_dots_t *out)
{
    memset(out, 0, sizeof(*out));
    if (count > CPET_PAGE_COUNT) count = CPET_PAGE_COUNT;
    out->count = count;

    out->root = lv_obj_create(parent);
    cpet_ds_make_container(out->root);
    lv_obj_set_size(out->root, CPET_SCREEN_W, 24);
    lv_obj_align(out->root, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_flex_flow(out->root, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(out->root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(out->root, 8, 0);

    for (uint8_t i = 0; i < count; i++) {
        lv_obj_t *d = lv_obj_create(out->root);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, 6, 6);
        lv_obj_set_style_radius(d, CPET_RADIUS_PILL, 0);
        lv_obj_set_style_bg_color(d, lv_color_hex(CPET_COL_TEXT_MUTED), 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_60, 0);
        out->dots[i] = d;
    }
    cpet_ds_update_page_dots(out, 0);
}

void cpet_ds_update_page_dots(cpet_page_dots_t *dots, uint8_t active_idx)
{
    if (!dots) return;
    for (uint8_t i = 0; i < dots->count; i++) {
        if (!dots->dots[i]) continue;
        if (i == active_idx) {
            lv_obj_set_size(dots->dots[i], 18, 6);
            lv_obj_set_style_bg_color(dots->dots[i], lv_color_hex(CPET_COL_CYAN), 0);
            lv_obj_set_style_bg_opa(dots->dots[i], LV_OPA_COVER, 0);
        } else {
            lv_obj_set_size(dots->dots[i], 6, 6);
            lv_obj_set_style_bg_color(dots->dots[i], lv_color_hex(CPET_COL_TEXT_MUTED), 0);
            lv_obj_set_style_bg_opa(dots->dots[i], LV_OPA_50, 0);
        }
    }
}

/* ── 底部安全区「按住说话 + 键盘」输入栏 (x=68..342, y=424..472) ── */
void cpet_ds_create_voice_bar(lv_obj_t *parent,
                              lv_event_cb_t on_voice,
                              lv_event_cb_t on_kbd,
                              void *ud,
                              cpet_voice_bar_t *out)
{
    memset(out, 0, sizeof(*out));
    out->root = lv_obj_create(parent);
    cpet_ds_make_container(out->root);
    lv_obj_clear_flag(out->root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(out->root, 274, 48);
    lv_obj_set_pos(out->root, 68, 424);

    /* 主胶囊：按住说话（矢量麦克风图标 + 文字） */
    out->btn_voice = lv_btn_create(out->root);
    lv_obj_remove_style_all(out->btn_voice);
    lv_obj_add_flag(out->btn_voice, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
    lv_obj_clear_flag(out->btn_voice, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(out->btn_voice, 214, 48);
    lv_obj_set_pos(out->btn_voice, 0, 0);
    lv_obj_set_style_radius(out->btn_voice, 24, 0);
    lv_obj_set_style_bg_color(out->btn_voice, lv_color_hex(CPET_COL_CYAN_DARK), 0);
    lv_obj_set_style_bg_opa(out->btn_voice, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(out->btn_voice, 1, 0);
    lv_obj_set_style_border_color(out->btn_voice, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_border_opa(out->btn_voice, LV_OPA_80, 0);
    lv_obj_set_style_shadow_width(out->btn_voice, 0, 0);
    lv_obj_set_style_bg_color(out->btn_voice, lv_color_hex(0x165E83), LV_STATE_PRESSED);

    lv_obj_t *row = lv_obj_create(out->btn_voice);
    cpet_ds_make_container(row);
    lv_obj_set_size(row, LV_SIZE_CONTENT, 24);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_center(row);

    /* Lucide 2px 线框麦克风图标 */
    lv_obj_t *mic = lv_label_create(row);
    lv_obj_set_style_text_font(mic, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(mic, lv_color_hex(CPET_COL_CYAN), 0);
    lv_label_set_text(mic, CPET_ICON_MIC);
    lv_obj_clear_flag(mic, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(mic, LV_OBJ_FLAG_EVENT_BUBBLE);

    lv_obj_t *vlbl = lv_label_create(row);
    lv_obj_set_style_text_font(vlbl, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(vlbl, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(vlbl, "按住说话");
    lv_obj_clear_flag(vlbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(vlbl, LV_OBJ_FLAG_EVENT_BUBBLE);

    out->icon_voice = mic;
    out->lbl_voice  = vlbl;
    if (on_voice) {
        lv_obj_add_event_cb(out->btn_voice, on_voice, LV_EVENT_ALL, ud);
    }

    /* 辅按钮：键盘 */
    out->btn_kbd = cpet_ds_create_button(
        out->root, CPET_ICON_KEYBOARD, 50, 48,
        CPET_COL_ELEVATED, CPET_COL_TEXT_SECOND, CPET_FONT_ICON_20, NULL);
    lv_obj_set_style_radius(out->btn_kbd, 24, 0);
    lv_obj_set_pos(out->btn_kbd, 224, 0);
    if (on_kbd) {
        lv_obj_add_event_cb(out->btn_kbd, on_kbd, LV_EVENT_CLICKED, ud);
    }
}

void cpet_ds_voice_bar_set_listening(cpet_voice_bar_t *bar, bool listening)
{
    if (!bar || !bar->btn_voice) return;
    if (listening) {
        if (bar->lbl_voice) lv_label_set_text(bar->lbl_voice, "聆听中 · 松开发送");
        lv_obj_set_style_bg_color(bar->btn_voice, lv_color_hex(0x165E83), 0);
        lv_obj_set_style_border_width(bar->btn_voice, 2, 0);
        lv_obj_set_style_border_color(bar->btn_voice, lv_color_hex(0x7DD3FC), 0);
        lv_obj_set_style_border_opa(bar->btn_voice, LV_OPA_COVER, 0);
        lv_obj_set_style_shadow_opa(bar->btn_voice, LV_OPA_50, 0);
        if (bar->icon_voice) {
            lv_obj_set_style_text_color(bar->icon_voice, lv_color_hex(0x7DD3FC), 0);
        }
    } else {
        if (bar->lbl_voice) lv_label_set_text(bar->lbl_voice, "按住说话");
        lv_obj_set_style_bg_color(bar->btn_voice, lv_color_hex(CPET_COL_CYAN_DARK), 0);
        lv_obj_set_style_border_width(bar->btn_voice, 1, 0);
        lv_obj_set_style_border_color(bar->btn_voice, lv_color_hex(CPET_COL_CYAN), 0);
        lv_obj_set_style_border_opa(bar->btn_voice, LV_OPA_80, 0);
        lv_obj_set_style_shadow_opa(bar->btn_voice, LV_OPA_20, 0);
        if (bar->icon_voice) {
            lv_obj_set_style_text_color(bar->icon_voice, lv_color_hex(CPET_COL_CYAN), 0);
        }
    }
}

/* ── 赛博电子宠物矢量表情组件 ── */
static lv_obj_t *make_round_rect(lv_obj_t *parent, lv_coord_t w, lv_coord_t h,
                                 lv_coord_t r, uint32_t col, lv_opa_t opa)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, r, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(col), 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *make_smile_arc(lv_obj_t *parent, lv_coord_t size)
{
    lv_obj_t *arc = lv_arc_create(parent);
    lv_obj_remove_style_all(arc);
    lv_obj_set_size(arc, size, size);
    lv_arc_set_bg_angles(arc, 20, 160);
    lv_arc_set_angles(arc, 20, 160);
    lv_arc_set_value(arc, 100);
    lv_obj_set_style_arc_color(arc, lv_color_hex(CPET_COL_TEXT_PRIMARY), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(arc, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    return arc;
}

void cpet_ds_create_pet_face(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, cpet_pet_face_t *out)
{
    memset(out, 0, sizeof(*out));
    out->root = lv_obj_create(parent);
    cpet_ds_make_container(out->root);
    lv_obj_set_size(out->root, w, h);

    lv_obj_t *halo = make_round_rect(out->root, 236, 176, 88, 0x0E1B2E, LV_OPA_50);
    lv_obj_set_style_border_width(halo, 1, 0);
    lv_obj_set_style_border_color(halo, lv_color_hex(0x1E3A5F), 0);
    lv_obj_set_style_border_opa(halo, LV_OPA_60, 0);
    lv_obj_align(halo, LV_ALIGN_CENTER, 0, 8);

    out->headphone_band = lv_arc_create(out->root);
    lv_obj_remove_style_all(out->headphone_band);
    lv_obj_set_size(out->headphone_band, 250, 250);
    lv_arc_set_bg_angles(out->headphone_band, 192, 348);
    lv_arc_set_angles(out->headphone_band, 192, 348);
    lv_obj_set_style_arc_color(out->headphone_band, lv_color_hex(CPET_COL_PURPLE), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(out->headphone_band, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(out->headphone_band, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(out->headphone_band, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_remove_style(out->headphone_band, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(out->headphone_band, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(out->headphone_band, LV_ALIGN_CENTER, 0, 34);

    out->ear_cup_l = make_round_rect(out->root, 22, 54, 11, CPET_COL_ELEVATED, LV_OPA_COVER);
    lv_obj_set_style_border_width(out->ear_cup_l, 2, 0);
    lv_obj_set_style_border_color(out->ear_cup_l, lv_color_hex(CPET_COL_PURPLE), 0);
    lv_obj_align(out->ear_cup_l, LV_ALIGN_CENTER, -124, 8);
    lv_obj_t *led_l = make_round_rect(out->ear_cup_l, 6, 18, 3, CPET_COL_CYAN, LV_OPA_COVER);
    lv_obj_center(led_l);

    out->ear_cup_r = make_round_rect(out->root, 22, 54, 11, CPET_COL_ELEVATED, LV_OPA_COVER);
    lv_obj_set_style_border_width(out->ear_cup_r, 2, 0);
    lv_obj_set_style_border_color(out->ear_cup_r, lv_color_hex(CPET_COL_PURPLE), 0);
    lv_obj_align(out->ear_cup_r, LV_ALIGN_CENTER, 124, 8);
    lv_obj_t *led_r = make_round_rect(out->ear_cup_r, 6, 18, 3, CPET_COL_CYAN, LV_OPA_COVER);
    lv_obj_center(led_r);

    out->eye_l_glow = make_round_rect(out->root, 68, 78, 34, CPET_COL_CYAN, LV_OPA_20);
    lv_obj_align(out->eye_l_glow, LV_ALIGN_CENTER, -54, -4);

    out->eye_l_pupil = make_round_rect(out->root, 52, 62, 26, CPET_COL_CYAN, LV_OPA_COVER);
    lv_obj_set_style_bg_grad_color(out->eye_l_pupil, lv_color_hex(0x0284C7), 0);
    lv_obj_set_style_bg_grad_dir(out->eye_l_pupil, LV_GRAD_DIR_VER, 0);
    lv_obj_align(out->eye_l_pupil, LV_ALIGN_CENTER, -54, -4);

    out->eye_l_spec1 = make_round_rect(out->eye_l_pupil, 14, 14, 7, 0xFFFFFF, LV_OPA_COVER);
    lv_obj_align(out->eye_l_spec1, LV_ALIGN_TOP_LEFT, 10, 10);
    out->eye_l_spec2 = make_round_rect(out->eye_l_pupil, 6, 6, 3, 0xFFFFFF, LV_OPA_80);
    lv_obj_align(out->eye_l_spec2, LV_ALIGN_BOTTOM_RIGHT, -11, -12);

    out->eye_r_glow = make_round_rect(out->root, 68, 78, 34, CPET_COL_CYAN, LV_OPA_20);
    lv_obj_align(out->eye_r_glow, LV_ALIGN_CENTER, 54, -4);

    out->eye_r_pupil = make_round_rect(out->root, 52, 62, 26, CPET_COL_CYAN, LV_OPA_COVER);
    lv_obj_set_style_bg_grad_color(out->eye_r_pupil, lv_color_hex(0x0284C7), 0);
    lv_obj_set_style_bg_grad_dir(out->eye_r_pupil, LV_GRAD_DIR_VER, 0);
    lv_obj_align(out->eye_r_pupil, LV_ALIGN_CENTER, 54, -4);

    out->eye_r_spec1 = make_round_rect(out->eye_r_pupil, 14, 14, 7, 0xFFFFFF, LV_OPA_COVER);
    lv_obj_align(out->eye_r_spec1, LV_ALIGN_TOP_LEFT, 10, 10);
    out->eye_r_spec2 = make_round_rect(out->eye_r_pupil, 6, 6, 3, 0xFFFFFF, LV_OPA_80);
    lv_obj_align(out->eye_r_spec2, LV_ALIGN_BOTTOM_RIGHT, -11, -12);

    out->blush_l = make_round_rect(out->root, 30, 14, 7, CPET_COL_CORAL, LV_OPA_30);
    lv_obj_align(out->blush_l, LV_ALIGN_CENTER, -76, 36);
    out->blush_r = make_round_rect(out->root, 30, 14, 7, CPET_COL_CORAL, LV_OPA_30);
    lv_obj_align(out->blush_r, LV_ALIGN_CENTER, 76, 36);

    out->nose = make_round_rect(out->root, 10, 7, 4, 0xF8FAFC, LV_OPA_90);
    lv_obj_align(out->nose, LV_ALIGN_CENTER, 0, 28);

    out->mouth_l = make_smile_arc(out->root, 24);
    lv_obj_align(out->mouth_l, LV_ALIGN_CENTER, -11, 36);
    out->mouth_r = make_smile_arc(out->root, 24);
    lv_obj_align(out->mouth_r, LV_ALIGN_CENTER, 11, 36);
}

void cpet_ds_update_pet_face(cpet_pet_face_t *face, cpet_pet_mood_t mood, bool show_headphones)
{
    if (!face || !face->root) return;

    if (show_headphones) {
        lv_obj_clear_flag(face->headphone_band, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(face->ear_cup_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(face->ear_cup_r, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(face->headphone_band, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(face->ear_cup_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(face->ear_cup_r, LV_OBJ_FLAG_HIDDEN);
    }

    uint32_t eye_col = CPET_COL_CYAN;
    uint32_t grad_col = 0x0284C7;
    lv_coord_t l_h = 62, r_h = 62;

    switch (mood) {
        case CPET_MOOD_LISTENING:
            eye_col = CPET_COL_CYAN;
            grad_col = CPET_COL_PURPLE;
            l_h = 56; r_h = 56;
            break;
        case CPET_MOOD_THINKING:
            eye_col = CPET_COL_PURPLE;
            grad_col = 0x6D28D9;
            l_h = 60; r_h = 46;
            break;
        case CPET_MOOD_SLEEPY:
            eye_col = CPET_COL_TEXT_SECOND;
            grad_col = CPET_COL_BORDER;
            l_h = 12; r_h = 12;
            break;
        case CPET_MOOD_CURIOUS:
            eye_col = CPET_COL_MINT;
            grad_col = 0x059669;
            l_h = 64; r_h = 54;
            break;
        case CPET_MOOD_HAPPY:
        default:
            break;
    }

    lv_obj_set_height(face->eye_l_pupil, l_h);
    lv_obj_set_height(face->eye_r_pupil, r_h);
    lv_obj_set_style_bg_color(face->eye_l_glow, lv_color_hex(eye_col), 0);
    lv_obj_set_style_bg_color(face->eye_r_glow, lv_color_hex(eye_col), 0);
    lv_obj_set_style_bg_color(face->eye_l_pupil, lv_color_hex(eye_col), 0);
    lv_obj_set_style_bg_grad_color(face->eye_l_pupil, lv_color_hex(grad_col), 0);
    lv_obj_set_style_bg_color(face->eye_r_pupil, lv_color_hex(eye_col), 0);
    lv_obj_set_style_bg_grad_color(face->eye_r_pupil, lv_color_hex(grad_col), 0);

    bool sleepy = (mood == CPET_MOOD_SLEEPY);
    if (sleepy) {
        lv_obj_add_flag(face->eye_l_spec1, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(face->eye_l_spec2, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(face->eye_r_spec1, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(face->eye_r_spec2, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(face->eye_l_spec1, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(face->eye_l_spec2, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(face->eye_r_spec1, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(face->eye_r_spec2, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ── 共享紧凑深色拼音+英文+数字符号软键盘浮层 ── */
static const char kDsAlphaLower[26] = {
    'q','w','e','r','t','y','u','i','o','p',
    'a','s','d','f','g','h','j','k','l',
    'z','x','c','v','b','n','m'
};
static const char kDsNumSymMap[26] = {
    '1','2','3','4','5','6','7','8','9','0',
    '?','!',',','.',':','-','+','/','@',
    '(',')','"','\'',';','_','~'
};

static void ds_kbd_utf8_pop_last(char *buf)
{
    size_t len = strlen(buf);
    while (len > 0) {
        unsigned char c = (unsigned char)buf[len - 1];
        buf[--len] = '\0';
        if ((c & 0xC0u) != 0x80u) break;
    }
}

static void ds_kbd_append_bounded(char *dst, size_t cap, const char *src)
{
    if (!dst || !src || cap == 0) return;
    size_t cur = strlen(dst);
    size_t add = strlen(src);
    if (cur + add >= cap) return;
    memcpy(dst + cur, src, add + 1);
}

static void ds_kbd_update_preview(cpet_kbd_overlay_t *k)
{
    if (!k || !k->lbl_pinyin) return;
    char disp[184];
    const char *py_disp = k->pinyin_seg[0] ? k->pinyin_seg : k->pinyin_buf;
    if (k->compose_buf[0] && py_disp[0]) {
        snprintf(disp, sizeof(disp), "%s %s|", k->compose_buf, py_disp);
    } else if (k->compose_buf[0]) {
        snprintf(disp, sizeof(disp), "%s|", k->compose_buf);
    } else if (py_disp[0]) {
        snprintf(disp, sizeof(disp), "%s|", py_disp);
    } else {
        snprintf(disp, sizeof(disp), "%s", k->placeholder ? k->placeholder : "输入拼音...|");
    }
    char clean_disp[sizeof(disp)];
    cpet_lvgl_sanitize_utf8(clean_disp, disp, sizeof(clean_disp));
    lv_label_set_text(k->lbl_pinyin, clean_disp);
}

static void ds_kbd_set_cands_from_result(cpet_kbd_overlay_t *k, const pinyin_result_t *res, bool show_fallback)
{
    static const char *const kDefQuick[4] = { "你好", "帮我", "天气", "音乐" };
    uint8_t cnt = 0;
    if (res && res->count > 0) {
        for (size_t i = 0; i < res->count && cnt < 4; ++i) {
            snprintf(k->cand_words[cnt], sizeof(k->cand_words[cnt]), "%s", res->items[i].word);
            k->cand_matched_chars[cnt] = res->items[i].matched_chars;
            ++cnt;
        }
    } else if (show_fallback) {
        for (int i = 0; i < 4; ++i) {
            const char *qw = (k->quick_words[i] && k->quick_words[i][0]) ? k->quick_words[i] : kDefQuick[i];
            snprintf(k->cand_words[i], sizeof(k->cand_words[i]), "%s", qw);
            k->cand_matched_chars[i] = 0;
        }
        cnt = 4;
    }
    k->cand_count = cnt;
    for (int i = 0; i < 4; ++i) {
        if (i < (int)cnt) {
            char lbl_txt[32];
            char clean_lbl[32];
            snprintf(lbl_txt, sizeof(lbl_txt), "%d %s", i + 1, k->cand_words[i]);
            cpet_lvgl_sanitize_utf8(clean_lbl, lbl_txt, sizeof(clean_lbl));
            lv_label_set_text(k->cand_lbls[i], clean_lbl);
            lv_obj_clear_flag(k->cand_btns[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            k->cand_words[i][0] = '\0';
            k->cand_matched_chars[i] = 0;
            lv_obj_add_flag(k->cand_btns[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void ds_kbd_refresh_candidates(cpet_kbd_overlay_t *k, const char *last_word)
{
    if (!k) return;
    pinyin_result_t res;
    memset(&res, 0, sizeof(res));
    if (k->pinyin_buf[0]) {
        pinyin_engine_query_alpha(k->pinyin_buf, &res, k->pinyin_seg, sizeof(k->pinyin_seg));
        ds_kbd_set_cands_from_result(k, &res, false);
    } else if (last_word && last_word[0]) {
        k->pinyin_seg[0] = '\0';
        pinyin_engine_predict_next(last_word, &res);
        ds_kbd_set_cands_from_result(k, &res, true);
    } else {
        k->pinyin_seg[0] = '\0';
        ds_kbd_set_cands_from_result(k, NULL, true);
    }
}

static void ds_kbd_commit_candidate(cpet_kbd_overlay_t *k, uint8_t cand_idx)
{
    if (!k || cand_idx >= 4 || !k->cand_words[cand_idx][0]) return;
    char chosen[PINYIN_WORD_MAX];
    snprintf(chosen, sizeof(chosen), "%s", k->cand_words[cand_idx]);
    ds_kbd_append_bounded(k->compose_buf, sizeof(k->compose_buf), chosen);
    pinyin_engine_boost_word(chosen);

    const uint8_t consume = k->cand_matched_chars[cand_idx];
    const size_t plen = strlen(k->pinyin_buf);
    if (consume == 0 || consume >= plen) {
        k->pinyin_buf[0] = '\0';
        k->pinyin_seg[0] = '\0';
    } else {
        memmove(k->pinyin_buf, k->pinyin_buf + consume, plen - consume + 1);
    }
    ds_kbd_refresh_candidates(k, k->pinyin_buf[0] ? NULL : chosen);
}

static void ds_kbd_apply_mode(cpet_kbd_overlay_t *k)
{
    if (!k) return;
    for (int i = 0; i < 26; ++i) {
        if (!k->alpha_lbls[i]) continue;
        char ch = k->num_mode ? kDsNumSymMap[i] : (char)(kDsAlphaLower[i] - 32);
        char txt[2] = { ch, '\0' };
        lv_label_set_text(k->alpha_lbls[i], txt);
    }
    if (k->btn_aa) {
        const uint32_t col = (!k->num_mode && k->shift_upper) ? CPET_COL_CYAN : CPET_COL_TEXT_SECOND;
        lv_obj_set_style_border_color(k->btn_aa, lv_color_hex((!k->num_mode && k->shift_upper) ? CPET_COL_CYAN : CPET_COL_BORDER), 0);
        lv_obj_t *lbl = lv_obj_get_child(k->btn_aa, 0);
        if (lbl) {
            lv_obj_set_style_text_color(lbl, lv_color_hex(col), 0);
            lv_label_set_text(lbl, (!k->num_mode && k->shift_upper) ? "ABC" : "Aa");
        }
    }
    if (k->btn_123) {
        lv_obj_set_style_border_color(k->btn_123, lv_color_hex(k->num_mode ? CPET_COL_CYAN : CPET_COL_BORDER), 0);
        lv_obj_t *lbl = lv_obj_get_child(k->btn_123, 0);
        if (lbl) {
            lv_obj_set_style_text_color(lbl, lv_color_hex(k->num_mode ? CPET_COL_CYAN : CPET_COL_TEXT_SECOND), 0);
            lv_label_set_text(lbl, k->num_mode ? "abc" : "123");
        }
    }
}

static void on_ds_kbd_cand_click(lv_event_t *e)
{
    cpet_kbd_cand_ctx_t *ctx = (cpet_kbd_cand_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->kbd || ctx->idx >= 4) return;
    ds_kbd_commit_candidate(ctx->kbd, ctx->idx);
    ds_kbd_update_preview(ctx->kbd);
}

static void on_ds_kbd_aa_click(lv_event_t *e)
{
    cpet_kbd_overlay_t *k = (cpet_kbd_overlay_t *)lv_event_get_user_data(e);
    if (!k) return;
    if (k->num_mode) k->num_mode = false;
    else k->shift_upper = !k->shift_upper;
    ds_kbd_apply_mode(k);
}

static void on_ds_kbd_123_click(lv_event_t *e)
{
    cpet_kbd_overlay_t *k = (cpet_kbd_overlay_t *)lv_event_get_user_data(e);
    if (!k) return;
    k->num_mode = !k->num_mode;
    ds_kbd_apply_mode(k);
}

static void on_ds_kbd_hide_click(lv_event_t *e)
{
    cpet_kbd_overlay_t *k = (cpet_kbd_overlay_t *)lv_event_get_user_data(e);
    if (!k) return;
    cpet_ds_kbd_set_visible(k, false);
    if (k->on_toggle) k->on_toggle(false, k->cb_ud);
}

static void on_ds_kbd_key_click(lv_event_t *e)
{
    static bool s_bk_long_fired = false;
    cpet_kbd_key_ctx_t *ctx = (cpet_kbd_key_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->kbd) return;
    const lv_event_code_t code = lv_event_get_code(e);
    cpet_kbd_overlay_t *k = ctx->kbd;
    if (ctx->idx == -1) {
        if (code == LV_EVENT_LONG_PRESSED_REPEAT) {
            s_bk_long_fired = true;
        } else if (code == LV_EVENT_CLICKED && s_bk_long_fired) {
            s_bk_long_fired = false;
            return;
        }
        size_t plen = strlen(k->pinyin_buf);
        if (plen > 0) {
            k->pinyin_buf[plen - 1] = '\0';
            ds_kbd_refresh_candidates(k, NULL);
        } else {
            ds_kbd_utf8_pop_last(k->compose_buf);
        }
    } else if (ctx->idx == -2) {
        if (!k->num_mode && k->pinyin_buf[0] && k->cand_count > 0 && k->cand_words[0][0]) {
            ds_kbd_commit_candidate(k, 0);
        } else {
            ds_kbd_append_bounded(k->compose_buf, sizeof(k->compose_buf), " ");
        }
    } else if (ctx->idx >= 0 && ctx->idx < 26) {
        if (k->num_mode) {
            char s[2] = { kDsNumSymMap[ctx->idx], '\0' };
            ds_kbd_append_bounded(k->compose_buf, sizeof(k->compose_buf), s);
        } else if (k->shift_upper) {
            char s[2] = { (char)(kDsAlphaLower[ctx->idx] - 32), '\0' };
            ds_kbd_append_bounded(k->compose_buf, sizeof(k->compose_buf), s);
        } else {
            size_t plen = strlen(k->pinyin_buf);
            if (plen + 1 < sizeof(k->pinyin_buf)) {
                k->pinyin_buf[plen] = kDsAlphaLower[ctx->idx];
                k->pinyin_buf[plen + 1] = '\0';
            }
            ds_kbd_refresh_candidates(k, NULL);
        }
    }
    ds_kbd_update_preview(k);
}

static void on_ds_kbd_send_click(lv_event_t *e)
{
    cpet_kbd_overlay_t *k = (cpet_kbd_overlay_t *)lv_event_get_user_data(e);
    if (!k) return;
    char send_buf[160];
    snprintf(send_buf, sizeof(send_buf), "%s%s", k->compose_buf, k->pinyin_buf);
    k->compose_buf[0] = '\0';
    k->pinyin_buf[0] = '\0';
    k->pinyin_seg[0] = '\0';
    k->num_mode = false;
    k->shift_upper = false;
    ds_kbd_apply_mode(k);
    ds_kbd_refresh_candidates(k, NULL);
    ds_kbd_update_preview(k);
    cpet_ds_kbd_set_visible(k, false);
    if (k->on_toggle) k->on_toggle(false, k->cb_ud);
    if (send_buf[0] && k->on_submit) {
        k->on_submit(send_buf, k->cb_ud);
    }
}

static lv_obj_t *ds_make_kbd_key(lv_obj_t *parent, const char *txt,
                                  lv_coord_t x, lv_coord_t y,
                                  lv_coord_t w, lv_coord_t h,
                                  uint32_t bg_hex, uint32_t fg_hex,
                                  lv_event_cb_t cb, void *ud)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(CPET_COL_BORDER), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(CPET_COL_CYAN_DARK), LV_STATE_PRESSED);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_obj_set_style_text_font(lbl, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(fg_hex), 0);
    lv_label_set_text(lbl, txt);
    lv_obj_center(lbl);
    if (cb) lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);
    return btn;
}

void cpet_ds_create_kbd_overlay(lv_obj_t *parent,
                                const char *placeholder,
                                const char *const quick_words[4],
                                cpet_kbd_submit_cb_t on_submit,
                                cpet_kbd_toggle_cb_t on_toggle,
                                void *ud,
                                cpet_kbd_overlay_t *out)
{
    if (!parent || !out) return;
    memset(out, 0, sizeof(*out));
    out->placeholder = placeholder ? placeholder : "输入拼音...|";
    if (quick_words) {
        for (int i = 0; i < 4; ++i) out->quick_words[i] = quick_words[i];
    }
    out->on_submit = on_submit;
    out->on_toggle = on_toggle;
    out->cb_ud = ud;

    out->panel = lv_obj_create(parent);
    lv_obj_remove_style_all(out->panel);
    lv_obj_set_size(out->panel, CPET_SCREEN_W, 270);
    lv_obj_set_pos(out->panel, 0, 232);
    lv_obj_set_style_bg_color(out->panel, lv_color_hex(0x0B101A), 0);
    lv_obj_set_style_bg_opa(out->panel, LV_OPA_90, 0);
    lv_obj_set_style_border_width(out->panel, 1, 0);
    lv_obj_set_style_border_color(out->panel, lv_color_hex(CPET_COL_BORDER), 0);
    lv_obj_set_style_border_side(out->panel, LV_BORDER_SIDE_TOP, 0);
    lv_obj_clear_flag(out->panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *preview = lv_obj_create(out->panel);
    lv_obj_remove_style_all(preview);
    lv_obj_set_size(preview, 374, 34);
    lv_obj_set_pos(preview, 18, 5);
    lv_obj_set_style_radius(preview, 14, 0);
    lv_obj_set_style_bg_color(preview, lv_color_hex(CPET_COL_CARD), 0);
    lv_obj_set_style_bg_opa(preview, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(preview, 1, 0);
    lv_obj_set_style_border_color(preview, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_border_opa(preview, LV_OPA_70, 0);
    lv_obj_clear_flag(preview, LV_OBJ_FLAG_SCROLLABLE);

    out->lbl_pinyin = lv_label_create(preview);
    lv_obj_set_style_text_font(out->lbl_pinyin, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(out->lbl_pinyin, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_long_mode(out->lbl_pinyin, LV_LABEL_LONG_DOT);
    lv_obj_set_width(out->lbl_pinyin, 316);
    lv_label_set_text(out->lbl_pinyin, out->placeholder);
    lv_obj_align(out->lbl_pinyin, LV_ALIGN_LEFT_MID, 12, 0);

    lv_obj_t *btn_hide = ds_make_kbd_key(
        preview, CPET_ICON_CHEVRON_DOWN, 336, 3, 32, 28,
        CPET_COL_ELEVATED, CPET_COL_TEXT_SECOND, on_ds_kbd_hide_click, out);
    lv_obj_set_style_text_font(lv_obj_get_child(btn_hide, 0), CPET_FONT_ICON_20, 0);
    lv_obj_set_style_radius(btn_hide, 13, 0);

    lv_obj_t *cand_bar = lv_obj_create(out->panel);
    cpet_ds_make_container(cand_bar);
    lv_obj_set_size(cand_bar, 374, 30);
    lv_obj_set_pos(cand_bar, 18, 41);
    lv_obj_set_flex_flow(cand_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cand_bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(cand_bar, 6, 0);

    for (int i = 0; i < 4; i++) {
        lv_obj_t *cb = lv_btn_create(cand_bar);
        lv_obj_remove_style_all(cb);
        lv_obj_set_size(cb, LV_SIZE_CONTENT, 28);
        lv_obj_set_style_radius(cb, 14, 0);
        lv_obj_set_style_pad_left(cb, 10, 0);
        lv_obj_set_style_pad_right(cb, 10, 0);
        lv_obj_set_style_bg_color(cb, lv_color_hex(i == 0 ? CPET_COL_CYAN_DARK : CPET_COL_ELEVATED), 0);
        lv_obj_set_style_bg_opa(cb, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(cb, 1, 0);
        lv_obj_set_style_border_color(cb, lv_color_hex(i == 0 ? CPET_COL_CYAN : CPET_COL_BORDER), 0);
        lv_obj_t *cl = lv_label_create(cb);
        lv_obj_set_style_text_font(cl, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(cl, lv_color_hex(i == 0 ? CPET_COL_CYAN : CPET_COL_TEXT_PRIMARY), 0);
        lv_label_set_text(cl, "");
        lv_obj_center(cl);
        out->cand_ctx[i].kbd = out;
        out->cand_ctx[i].idx = (uint8_t)i;
        lv_obj_add_event_cb(cb, on_ds_kbd_cand_click, LV_EVENT_CLICKED, &out->cand_ctx[i]);
        out->cand_btns[i] = cb;
        out->cand_lbls[i] = cl;
    }
    ds_kbd_refresh_candidates(out, NULL);

    uint8_t kidx = 0;
    for (int i = 0; i < 10; i++) {
        char txt[2] = { (char)(kDsAlphaLower[i] - 32), '\0' };
        cpet_kbd_key_ctx_t *ctx = &out->key_ctx[kidx++];
        ctx->kbd = out; ctx->idx = (int8_t)i;
        out->alpha_btns[i] = ds_make_kbd_key(out->panel, txt, 11 + i * 39, 74, 36, 39, CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, on_ds_kbd_key_click, ctx);
        out->alpha_lbls[i] = lv_obj_get_child(out->alpha_btns[i], 0);
    }
    for (int i = 0; i < 9; i++) {
        int slot = 10 + i;
        char txt[2] = { (char)(kDsAlphaLower[slot] - 32), '\0' };
        cpet_kbd_key_ctx_t *ctx = &out->key_ctx[kidx++];
        ctx->kbd = out; ctx->idx = (int8_t)slot;
        out->alpha_btns[slot] = ds_make_kbd_key(out->panel, txt, 30 + i * 39, 117, 36, 39, CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, on_ds_kbd_key_click, ctx);
        out->alpha_lbls[slot] = lv_obj_get_child(out->alpha_btns[slot], 0);
    }
    out->btn_aa = ds_make_kbd_key(out->panel, "Aa", 16, 160, 44, 40, CPET_COL_CARD, CPET_COL_TEXT_SECOND, on_ds_kbd_aa_click, out);
    for (int i = 0; i < 7; i++) {
        int slot = 19 + i;
        char txt[2] = { (char)(kDsAlphaLower[slot] - 32), '\0' };
        cpet_kbd_key_ctx_t *ctx = &out->key_ctx[kidx++];
        ctx->kbd = out; ctx->idx = (int8_t)slot;
        out->alpha_btns[slot] = ds_make_kbd_key(out->panel, txt, 64 + i * 38, 160, 35, 40, CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, on_ds_kbd_key_click, ctx);
        out->alpha_lbls[slot] = lv_obj_get_child(out->alpha_btns[slot], 0);
    }
    cpet_kbd_key_ctx_t *bk_ctx = &out->key_ctx[kidx++];
    bk_ctx->kbd = out; bk_ctx->idx = -1;
    lv_obj_t *btn_bk = ds_make_kbd_key(out->panel, CPET_ICON_BACKSPACE, 331, 160, 62, 40, CPET_COL_CARD, CPET_COL_TEXT_SECOND, on_ds_kbd_key_click, bk_ctx);
    lv_obj_set_style_text_font(lv_obj_get_child(btn_bk, 0), CPET_FONT_ICON_20, 0);
    lv_obj_set_ext_click_area(btn_bk, 8);
    lv_obj_add_event_cb(btn_bk, on_ds_kbd_key_click, LV_EVENT_LONG_PRESSED_REPEAT, bk_ctx);

    /* 底行收缩进 R=112 安全区 (x=66..344, y_screen=436..476, 距弧边 >=25px) */
    out->btn_123 = ds_make_kbd_key(out->panel, "123", 66, 204, 58, 40, CPET_COL_CARD, CPET_COL_TEXT_SECOND, on_ds_kbd_123_click, out);
    cpet_kbd_key_ctx_t *sp_ctx = &out->key_ctx[kidx++];
    sp_ctx->kbd = out; sp_ctx->idx = -2;
    ds_make_kbd_key(out->panel, "空格", 130, 204, 138, 40, CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, on_ds_kbd_key_click, sp_ctx);
    lv_obj_t *btn_send = ds_make_kbd_key(out->panel, "发送", 274, 204, 70, 40,
                                         CPET_COL_CYAN, CPET_COL_BG, on_ds_kbd_send_click, out);
    lv_obj_set_style_border_width(btn_send, 0, 0);

    lv_obj_add_flag(out->panel, LV_OBJ_FLAG_HIDDEN);
}

void cpet_ds_kbd_set_visible(cpet_kbd_overlay_t *kbd, bool visible)
{
    if (!kbd || !kbd->panel) return;
    kbd->visible = visible;
    if (visible) lv_obj_clear_flag(kbd->panel, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(kbd->panel, LV_OBJ_FLAG_HIDDEN);
}

void cpet_ds_kbd_prepare(cpet_kbd_overlay_t *kbd, const char *placeholder, bool num_mode)
{
    if (!kbd) return;
    if (placeholder) kbd->placeholder = placeholder;
    kbd->compose_buf[0] = '\0';
    kbd->pinyin_buf[0] = '\0';
    kbd->pinyin_seg[0] = '\0';
    kbd->num_mode = num_mode;
    kbd->shift_upper = false;
    ds_kbd_apply_mode(kbd);
    ds_kbd_refresh_candidates(kbd, NULL);
    ds_kbd_update_preview(kbd);
}

void cpet_ds_kbd_sync_external(cpet_kbd_overlay_t *kbd,
                               const char *pinyin,
                               const char candidates[4][16])
{
    if (!kbd || kbd->visible) return;
    if (pinyin && pinyin[0]) {
        snprintf(kbd->pinyin_buf, sizeof(kbd->pinyin_buf), "%s", pinyin);
        ds_kbd_update_preview(kbd);
    }
    if (candidates) {
        for (int i = 0; i < 4; i++) {
            if (candidates[i][0]) {
                char clean_cand[48];
                cpet_lvgl_sanitize_utf8(clean_cand, candidates[i], sizeof(clean_cand));
                lv_label_set_text(kbd->cand_lbls[i], clean_cand);
            }
        }
    }
}
