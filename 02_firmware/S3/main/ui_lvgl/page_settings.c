/**
 * @file page_settings.c
 * @brief 系统设置（统一 ← 安全顶栏 + 手机级分组卡片：锁屏/PIN/息屏/AOD/壁纸库/立即锁屏/USB-MSC/配网热点）
 */
#include "ui_pages.h"
#include "ui_theme_ds.h"
#include "cpet_wallpapers.h"
#include "cpet_lvgl_alloc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct cpet_bt_row_ctx {
    struct cpet_page_settings *page;
    uint8_t idx;
} cpet_bt_row_ctx_t;

struct cpet_page_settings {
    lv_obj_t *root;
    cpet_app_header_t header;
    lv_obj_t *sw_lock;
    lv_obj_t *val_pin;
    lv_obj_t *val_screen_off;
    lv_obj_t *val_aod;
    lv_obj_t *val_wallpaper;
    lv_obj_t *val_ap;
    lv_obj_t *lbl_bt_status;
    lv_obj_t *pill_bt_disc;
    lv_obj_t *row_bt_saved;
    lv_obj_t *lbl_bt_saved_name;
    lv_obj_t *lbl_bt_saved_sub;
    lv_obj_t *pill_bt_saved_act;
    char      bt_saved_mac[18];
    bool      bt_saved_is_conn;
    lv_obj_t *pill_bt_scan;
    lv_obj_t *bt_rows[CPET_BT_MAX_DEVS];
    lv_obj_t *bt_row_names[CPET_BT_MAX_DEVS];
    lv_obj_t *bt_row_rssi[CPET_BT_MAX_DEVS];
    char      bt_bdas[CPET_BT_MAX_DEVS][18];
    cpet_bt_row_ctx_t bt_ctx[CPET_BT_MAX_DEVS];
    lv_obj_t *sw_bt_chime;
    lv_obj_t *btn_ai_perm[3];
    lv_obj_t *lbl_ai_perm_desc;
    cpet_bt_row_ctx_t ai_perm_ctx[3];
    lv_obj_t *lbl_wifi_status;
    lv_obj_t *btn_wifi_scan;
    lv_obj_t *btn_wifi_add;
    lv_obj_t *wifi_rows[CPET_WIFI_MAX_APS];
    lv_obj_t *wifi_row_ssids[CPET_WIFI_MAX_APS];
    lv_obj_t *wifi_row_infos[CPET_WIFI_MAX_APS];
    cpet_wifi_ap_t wifi_aps[CPET_WIFI_MAX_APS];
    cpet_bt_row_ctx_t wifi_ctx[CPET_WIFI_MAX_APS];
    cpet_kbd_overlay_t *kbd;
    uint8_t   wifi_kbd_step; /* 0=闲 1=输SSID 2=输密码 */
    char      pending_wifi_ssid[33];
    const cpet_ui_callbacks_t *cbs;
    cpet_nav_cb_t on_nav;
    void         *nav_ud;
};

static void on_back_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->on_nav) p->on_nav(CPET_OS_VIEW_DESKTOP, 0, p->nav_ud);
}

static void on_lock_sw(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_target(e);
    if (p && p->cbs && p->cbs->on_setting_toggle_lock) {
        p->cbs->on_setting_toggle_lock(lv_obj_has_state(sw, LV_STATE_CHECKED), p->cbs->user_data);
    }
}

static void on_pin_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_setting_config_pin) p->cbs->on_setting_config_pin(p->cbs->user_data);
}

static void on_screen_off_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_setting_cycle_screen_off) p->cbs->on_setting_cycle_screen_off(p->cbs->user_data);
}

static void on_aod_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_setting_cycle_aod) p->cbs->on_setting_cycle_aod(p->cbs->user_data);
}

static void on_wall_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (!p) return;
    if (p->on_nav) p->on_nav(CPET_OS_VIEW_WALLPAPER, 0, p->nav_ud);
    else if (p->cbs && p->cbs->on_setting_cycle_wallpaper) p->cbs->on_setting_cycle_wallpaper(p->cbs->user_data);
}

static void on_lock_now_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_setting_lock_now) p->cbs->on_setting_lock_now(p->cbs->user_data);
}

static void on_usb_msc_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_setting_enter_usb_msc) p->cbs->on_setting_enter_usb_msc(p->cbs->user_data);
}

static void on_prov_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_welcome_start_prov) p->cbs->on_welcome_start_prov(p->cbs->user_data);
}

static void on_restore_atv_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_welcome_restore_default) p->cbs->on_welcome_restore_default(p->cbs->user_data);
}

static void on_replay_oobe_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_setting_replay_oobe) p->cbs->on_setting_replay_oobe(p->cbs->user_data);
}

static void on_bt_scan_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_setting_bt_scan) p->cbs->on_setting_bt_scan(p->cbs->user_data);
}

static void on_bt_disc_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_setting_bt_disconnect) p->cbs->on_setting_bt_disconnect(p->cbs->user_data);
}

static void on_bt_saved_act_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (!p || !p->cbs) return;
    if (p->bt_saved_is_conn) {
        if (p->cbs->on_setting_bt_disconnect) p->cbs->on_setting_bt_disconnect(p->cbs->user_data);
    } else if (p->bt_saved_mac[0] && p->cbs->on_setting_bt_connect) {
        p->cbs->on_setting_bt_connect(p->bt_saved_mac, p->cbs->user_data);
    }
}

static void on_bt_dev_click(lv_event_t *e)
{
    cpet_bt_row_ctx_t *ctx = (cpet_bt_row_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->page || ctx->idx >= CPET_BT_MAX_DEVS) return;
    cpet_page_settings_t *p = ctx->page;
    const char *bda = p->bt_bdas[ctx->idx];
    if (bda[0] && p->cbs && p->cbs->on_setting_bt_connect) {
        p->cbs->on_setting_bt_connect(bda, p->cbs->user_data);
    }
}

static void on_bt_chime_sw(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_target(e);
    if (p && p->cbs && p->cbs->on_setting_bt_toggle_chime) {
        p->cbs->on_setting_bt_toggle_chime(lv_obj_has_state(sw, LV_STATE_CHECKED), p->cbs->user_data);
    }
}

static void on_bt_test_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_setting_bt_test_chime) p->cbs->on_setting_bt_test_chime(p->cbs->user_data);
}

static void on_ai_perm_click(lv_event_t *e)
{
    cpet_bt_row_ctx_t *ctx = (cpet_bt_row_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->page || ctx->idx > 2) return;
    cpet_page_settings_t *p = ctx->page;
    if (p->cbs && p->cbs->on_setting_set_ai_perm) {
        p->cbs->on_setting_set_ai_perm(ctx->idx, p->cbs->user_data);
    }
}

static void on_wifi_kbd_toggle(bool visible, void *ud)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)ud;
    if (!p) return;
    if (!visible) p->wifi_kbd_step = 0;
}

static void on_wifi_kbd_submit(const char *text, void *ud)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)ud;
    if (!p || !text || !text[0]) {
        if (p) p->wifi_kbd_step = 0;
        return;
    }
    if (p->wifi_kbd_step == 1) {
        snprintf(p->pending_wifi_ssid, sizeof(p->pending_wifi_ssid), "%s", text);
        p->wifi_kbd_step = 2;
        cpet_ds_kbd_prepare(p->kbd, "输入密码(免密请点免密)|", false);
        cpet_ds_kbd_set_visible(p->kbd, true);
        lv_obj_move_foreground(p->kbd->panel);
        return;
    }
    if (p->wifi_kbd_step == 2) {
        const char *pass = (strcmp(text, "免密") == 0) ? "" : text;
        p->wifi_kbd_step = 0;
        if (p->pending_wifi_ssid[0] && p->cbs && p->cbs->on_setting_wifi_connect) {
            p->cbs->on_setting_wifi_connect(p->pending_wifi_ssid, pass, p->cbs->user_data);
        }
        return;
    }
    p->wifi_kbd_step = 0;
}

static void settings_open_wifi_kbd(cpet_page_settings_t *p, uint8_t step, const char *placeholder)
{
    if (!p) return;
    if (!p->kbd) {
        p->kbd = (cpet_kbd_overlay_t *)calloc(1, sizeof(cpet_kbd_overlay_t));
        if (!p->kbd) return;
        static const char *const kWifiQuick[4] = { "免密", "Campus-Open", "12345678", "88888888" };
        cpet_ds_create_kbd_overlay(
            p->root, placeholder, kWifiQuick,
            on_wifi_kbd_submit, on_wifi_kbd_toggle, p, p->kbd);
    }
    p->wifi_kbd_step = step;
    cpet_ds_kbd_prepare(p->kbd, placeholder, false);
    cpet_ds_kbd_set_visible(p->kbd, true);
    lv_obj_move_foreground(p->kbd->panel);
}

static void on_wifi_scan_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_setting_wifi_scan) {
        p->cbs->on_setting_wifi_scan(p->cbs->user_data);
    }
}

static void on_wifi_add_click(lv_event_t *e)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)lv_event_get_user_data(e);
    if (!p) return;
    p->pending_wifi_ssid[0] = '\0';
    settings_open_wifi_kbd(p, 1, "输入 Wi-Fi 名称 (SSID)|");
}

static void on_wifi_ap_click(lv_event_t *e)
{
    cpet_bt_row_ctx_t *ctx = (cpet_bt_row_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->page || ctx->idx >= CPET_WIFI_MAX_APS) return;
    cpet_page_settings_t *p = ctx->page;
    const cpet_wifi_ap_t *ap = &p->wifi_aps[ctx->idx];
    if (!ap->ssid[0]) return;
    if (ap->open) {
        if (p->cbs && p->cbs->on_setting_wifi_connect) {
            p->cbs->on_setting_wifi_connect(ap->ssid, "", p->cbs->user_data);
        }
        return;
    }
    snprintf(p->pending_wifi_ssid, sizeof(p->pending_wifi_ssid), "%s", ap->ssid);
    settings_open_wifi_kbd(p, 2, "输入 Wi-Fi 密码|");
}

static void apply_switch_style(lv_obj_t *sw)
{
    lv_obj_set_size(sw, 46, 24);
    lv_obj_set_style_radius(sw, CPET_RADIUS_PILL, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, lv_color_hex(CPET_COL_BORDER), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(sw, CPET_RADIUS_PILL, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sw, lv_color_hex(CPET_COL_BORDER), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sw, lv_color_hex(CPET_COL_CYAN), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_radius(sw, CPET_RADIUS_PILL, LV_PART_KNOB);
    lv_obj_set_style_bg_color(sw, lv_color_hex(CPET_COL_TEXT_PRIMARY), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sw, -3, LV_PART_KNOB);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
}

static lv_obj_t *create_setting_row(lv_obj_t *group_card, const char *label,
                                    bool with_divider, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *row = lv_obj_create(group_card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, CPET_CARD_W - 8, 48);
    lv_obj_set_style_bg_color(row, lv_color_hex(CPET_COL_ELEVATED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_pad_left(row, 14, 0);
    lv_obj_set_style_pad_right(row, 14, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    if (cb) {
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, ud);
    }

    lv_obj_t *lbl = lv_label_create(row);
    lv_obj_set_style_text_font(lbl, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(lbl, label);
    lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 0, 0);

    if (with_divider) {
        lv_obj_t *div = lv_obj_create(row);
        lv_obj_remove_style_all(div);
        lv_obj_set_size(div, CPET_CARD_W - 36, 1);
        lv_obj_set_style_bg_color(div, lv_color_hex(CPET_COL_BORDER), 0);
        lv_obj_set_style_bg_opa(div, LV_OPA_60, 0);
        lv_obj_clear_flag(div, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(div, LV_ALIGN_BOTTOM_MID, 0, 0);
    }
    return row;
}

static lv_obj_t *add_row_value_chevron(lv_obj_t *row, const char *init_text, uint32_t col_hex)
{
    lv_obj_t *box = lv_obj_create(row);
    cpet_ds_make_container(box);
    lv_obj_set_size(box, 170, 26);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(box, 2, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(box, LV_ALIGN_RIGHT_MID, 0, 0);

    lv_obj_t *val = lv_label_create(box);
    lv_obj_set_style_text_font(val, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(val, lv_color_hex(col_hex), 0);
    lv_label_set_text(val, init_text);

    lv_obj_t *ic = lv_label_create(box);
    lv_obj_set_style_text_font(ic, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(ic, lv_color_hex(col_hex), 0);
    lv_label_set_text(ic, CPET_ICON_CHEVRON_RIGHT);
    return val;
}

cpet_page_settings_t *cpet_page_settings_create(lv_obj_t *parent,
                                                const cpet_ui_callbacks_t *cbs,
                                                cpet_nav_cb_t on_nav,
                                                void *nav_ud)
{
    cpet_page_settings_t *p = (cpet_page_settings_t *)cpet_lv_malloc(sizeof(*p));
    if (!p) return NULL;
    memset(p, 0, sizeof(*p));
    p->cbs = cbs;
    p->on_nav = on_nav;
    p->nav_ud = nav_ud;

    p->root = lv_obj_create(parent);
    cpet_ds_make_container(p->root);
    lv_obj_set_size(p->root, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(p->root, lv_color_hex(CPET_COL_BG), 0);
    lv_obj_set_style_bg_opa(p->root, LV_OPA_COVER, 0);

    /* 1. 顶部安全导航栏 (x=64..346, y=16..46) */
    cpet_ds_create_app_header(
        p->root, "系统设置", "8 项设置", CPET_COL_CYAN, false,
        on_back_click, NULL, p, &p->header);

    /* 2. 竖向滚动分组区 (y=56..452) */
    lv_obj_t *scroll = lv_obj_create(p->root);
    lv_obj_remove_style_all(scroll);
    lv_obj_set_size(scroll, CPET_CARD_W, 396);
    lv_obj_set_pos(scroll, CPET_PAD_X, 56);
    lv_obj_set_style_bg_opa(scroll, LV_OPA_TRANSP, 0);
    lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(scroll, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(scroll, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scroll, 6, 0);
    lv_obj_set_style_pad_bottom(scroll, 14, 0);

    /* 分组 0：AI 权限模式 */
    lv_obj_t *g0_lbl = lv_label_create(scroll);
    lv_obj_set_style_text_font(g0_lbl, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(g0_lbl, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(g0_lbl, "  AI 权限");

    lv_obj_t *g0 = cpet_ds_create_card(scroll, CPET_CARD_W, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(g0, 24, 0);
    lv_obj_set_style_pad_all(g0, 10, 0);
    lv_obj_set_flex_flow(g0, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(g0, 8, 0);

    lv_obj_t *ai_btn_row = lv_obj_create(g0);
    cpet_ds_make_container(ai_btn_row);
    lv_obj_set_size(ai_btn_row, CPET_CARD_W - 20, 40);
    lv_obj_set_flex_flow(ai_btn_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ai_btn_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    static const char *const kPermNames[3] = { "极简", "标准", "创造" };
    for (uint8_t i = 0; i < 3; ++i) {
        p->ai_perm_ctx[i].page = p;
        p->ai_perm_ctx[i].idx = i;
        p->btn_ai_perm[i] = cpet_ds_create_button(
            ai_btn_row, kPermNames[i], 106, 36,
            CPET_COL_ELEVATED, CPET_COL_TEXT_SECOND, CPET_FONT_16, NULL);
        lv_obj_set_style_radius(p->btn_ai_perm[i], 18, 0);
        lv_obj_set_style_border_width(p->btn_ai_perm[i], 1, 0);
        lv_obj_set_style_border_color(p->btn_ai_perm[i], lv_color_hex(CPET_COL_BORDER), 0);
        lv_obj_set_style_shadow_opa(p->btn_ai_perm[i], LV_OPA_TRANSP, 0);
        lv_obj_add_event_cb(p->btn_ai_perm[i], on_ai_perm_click, LV_EVENT_CLICKED, &p->ai_perm_ctx[i]);
    }

    p->lbl_ai_perm_desc = lv_label_create(g0);
    lv_obj_set_style_text_font(p->lbl_ai_perm_desc, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_ai_perm_desc, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_obj_set_width(p->lbl_ai_perm_desc, CPET_CARD_W - 24);
    lv_label_set_long_mode(p->lbl_ai_perm_desc, LV_LABEL_LONG_DOT);
    lv_label_set_text(p->lbl_ai_perm_desc, "标准：日常自主，改配置需确认");

    /* 分组 1：安全与显示 */
    lv_obj_t *g1_lbl = lv_label_create(scroll);
    lv_obj_set_style_text_font(g1_lbl, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(g1_lbl, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(g1_lbl, "  安全与显示");

    lv_obj_t *g1 = cpet_ds_create_card(scroll, CPET_CARD_W, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(g1, 24, 0);
    lv_obj_set_style_pad_all(g1, 4, 0);
    lv_obj_set_flex_flow(g1, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g1, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *r_lock = create_setting_row(g1, "锁屏保护", true, NULL, NULL);
    p->sw_lock = lv_switch_create(r_lock);
    apply_switch_style(p->sw_lock);
    lv_obj_add_event_cb(p->sw_lock, on_lock_sw, LV_EVENT_VALUE_CHANGED, p);

    lv_obj_t *r_pin = create_setting_row(g1, "锁屏密码 (PIN)", true, on_pin_click, p);
    p->val_pin = add_row_value_chevron(r_pin, "已设 4 位", CPET_COL_CYAN);

    lv_obj_t *r_off = create_setting_row(g1, "息屏时长", true, on_screen_off_click, p);
    p->val_screen_off = add_row_value_chevron(r_off, "30 秒", CPET_COL_TEXT_SECOND);

    lv_obj_t *r_aod = create_setting_row(g1, "AOD 时长", true, on_aod_click, p);
    p->val_aod = add_row_value_chevron(r_aod, "5 分钟", CPET_COL_TEXT_SECOND);

    lv_obj_t *r_wall = create_setting_row(g1, "壁纸与锁屏", true, on_wall_click, p);
    p->val_wallpaper = add_row_value_chevron(r_wall, "星夜.jpg", CPET_COL_PURPLE);

    lv_obj_t *r_now = create_setting_row(g1, "立即锁屏", false, on_lock_now_click, p);
    lv_obj_t *btn_lock = cpet_ds_create_pill(r_now, "锁定", CPET_COL_CYAN, CPET_COL_CYAN, LV_OPA_20);
    lv_obj_align(btn_lock, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 分组 2：存储与配网 */
    lv_obj_t *g2_lbl = lv_label_create(scroll);
    lv_obj_set_style_text_font(g2_lbl, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(g2_lbl, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(g2_lbl, "  存储与配网");

    lv_obj_t *g2 = cpet_ds_create_card(scroll, CPET_CARD_W, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(g2, 24, 0);
    lv_obj_set_style_pad_all(g2, 4, 0);
    lv_obj_set_flex_flow(g2, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g2, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *r_usb = create_setting_row(g2, "", true, on_usb_msc_click, p);
    lv_obj_t *usb_row = lv_obj_create(r_usb);
    cpet_ds_make_container(usb_row);
    lv_obj_set_size(usb_row, LV_SIZE_CONTENT, 26);
    lv_obj_set_flex_flow(usb_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(usb_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(usb_row, 8, 0);
    lv_obj_clear_flag(usb_row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(usb_row, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *usb_ic = lv_label_create(usb_row);
    lv_obj_set_style_text_font(usb_ic, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(usb_ic, lv_color_hex(CPET_COL_AMBER), 0);
    lv_label_set_text(usb_ic, CPET_ICON_USB);

    lv_obj_t *usb_txt = lv_label_create(usb_row);
    lv_obj_set_style_text_font(usb_txt, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(usb_txt, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(usb_txt, "USB U 盘模式");

    lv_obj_t *pill_usb = cpet_ds_create_pill(r_usb, "进入传输", CPET_COL_AMBER, CPET_COL_AMBER, LV_OPA_20);
    lv_obj_align(pill_usb, LV_ALIGN_RIGHT_MID, 0, 0);

    lv_obj_t *r_ap = create_setting_row(g2, "配网热点", true, on_prov_click, p);
    p->val_ap = add_row_value_chevron(r_ap, "CyberPet-Setup", CPET_COL_MINT);

    lv_obj_t *r_atv = create_setting_row(g2, "默认校园网", true, on_restore_atv_click, p);
    lv_obj_t *pill_atv = cpet_ds_create_pill(r_atv, "恢复默认", CPET_COL_CYAN, CPET_COL_CYAN, LV_OPA_20);
    lv_obj_align(pill_atv, LV_ALIGN_RIGHT_MID, 0, 0);

    lv_obj_t *r_wifi_stat = create_setting_row(g2, "", true, NULL, NULL);
    lv_obj_set_height(r_wifi_stat, 36);
    p->lbl_wifi_status = lv_label_create(r_wifi_stat);
    lv_obj_set_style_text_font(p->lbl_wifi_status, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_wifi_status, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_obj_set_width(p->lbl_wifi_status, CPET_CARD_W - 36);
    lv_label_set_long_mode(p->lbl_wifi_status, LV_LABEL_LONG_DOT);
    lv_label_set_text(p->lbl_wifi_status, "Wi-Fi: 待扫描");
    lv_obj_align(p->lbl_wifi_status, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *r_wifi_act = lv_obj_create(g2);
    cpet_ds_make_container(r_wifi_act);
    lv_obj_set_size(r_wifi_act, CPET_CARD_W - 16, 48);
    lv_obj_set_style_pad_top(r_wifi_act, 4, 0);
    lv_obj_set_style_pad_bottom(r_wifi_act, 4, 0);
    lv_obj_set_flex_flow(r_wifi_act, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r_wifi_act, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    p->btn_wifi_scan = cpet_ds_create_button(
        r_wifi_act, "扫描 Wi-Fi", 168, 38,
        CPET_COL_CYAN_DARK, CPET_COL_CYAN, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(p->btn_wifi_scan, 19, 0);
    lv_obj_set_style_border_width(p->btn_wifi_scan, 1, 0);
    lv_obj_set_style_border_color(p->btn_wifi_scan, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_shadow_opa(p->btn_wifi_scan, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(p->btn_wifi_scan, on_wifi_scan_click, LV_EVENT_CLICKED, p);

    p->btn_wifi_add = cpet_ds_create_button(
        r_wifi_act, "+ 添加 Wi-Fi", 168, 38,
        CPET_COL_ELEVATED, CPET_COL_MINT, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(p->btn_wifi_add, 19, 0);
    lv_obj_set_style_border_width(p->btn_wifi_add, 1, 0);
    lv_obj_set_style_border_color(p->btn_wifi_add, lv_color_hex(CPET_COL_MINT), 0);
    lv_obj_set_style_shadow_opa(p->btn_wifi_add, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(p->btn_wifi_add, on_wifi_add_click, LV_EVENT_CLICKED, p);

    for (uint8_t i = 0; i < CPET_WIFI_MAX_APS; ++i) {
        p->wifi_ctx[i].page = p;
        p->wifi_ctx[i].idx = i;
        lv_obj_t *row = create_setting_row(g2, "", true, on_wifi_ap_click, &p->wifi_ctx[i]);
        lv_obj_set_height(row, 44);
        lv_obj_t *ss = lv_label_create(row);
        lv_obj_set_style_text_font(ss, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(ss, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
        lv_obj_set_width(ss, 200);
        lv_label_set_long_mode(ss, LV_LABEL_LONG_DOT);
        lv_label_set_text(ss, "");
        lv_obj_align(ss, LV_ALIGN_LEFT_MID, 0, 0);

        lv_obj_t *inf = lv_label_create(row);
        lv_obj_set_style_text_font(inf, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(inf, lv_color_hex(CPET_COL_CYAN), 0);
        lv_label_set_text(inf, "");
        lv_obj_align(inf, LV_ALIGN_RIGHT_MID, 0, 0);

        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        p->wifi_rows[i] = row;
        p->wifi_row_ssids[i] = ss;
        p->wifi_row_infos[i] = inf;
    }

    lv_obj_t *r_oobe = create_setting_row(g2, "重播开机向导", false, on_replay_oobe_click, p);
    lv_obj_t *pill_oobe = cpet_ds_create_pill(r_oobe, "重播向导", CPET_COL_PURPLE, CPET_COL_PURPLE, LV_OPA_20);
    lv_obj_align(pill_oobe, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 分组 3：蓝牙音频（A2DP 耳机与《欢乐颂》连机提示音） */
    lv_obj_t *g3_lbl = lv_label_create(scroll);
    lv_obj_set_style_text_font(g3_lbl, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(g3_lbl, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(g3_lbl, "  蓝牙音频");

    lv_obj_t *g3 = cpet_ds_create_card(scroll, CPET_CARD_W, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(g3, 24, 0);
    lv_obj_set_style_pad_all(g3, 4, 0);
    lv_obj_set_flex_flow(g3, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g3, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *r_bt_stat = create_setting_row(g3, "", true, NULL, NULL);
    p->lbl_bt_status = lv_label_create(r_bt_stat);
    lv_obj_set_style_text_font(p->lbl_bt_status, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_bt_status, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_obj_set_width(p->lbl_bt_status, 240);
    lv_label_set_long_mode(p->lbl_bt_status, LV_LABEL_LONG_DOT);
    lv_label_set_text(p->lbl_bt_status, "未连接耳机");
    lv_obj_align(p->lbl_bt_status, LV_ALIGN_LEFT_MID, 0, 0);

    p->pill_bt_disc = cpet_ds_create_pill(r_bt_stat, "断开", CPET_COL_CORAL, CPET_COL_CORAL, LV_OPA_20);
    lv_obj_align(p->pill_bt_disc, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_flag(p->pill_bt_disc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(p->pill_bt_disc, on_bt_disc_click, LV_EVENT_CLICKED, p);
    lv_obj_add_flag(p->pill_bt_disc, LV_OBJ_FLAG_HIDDEN);

    p->row_bt_saved = create_setting_row(g3, "", true, NULL, NULL);
    lv_obj_set_height(p->row_bt_saved, 56);
    p->lbl_bt_saved_name = lv_label_create(p->row_bt_saved);
    lv_obj_set_style_text_font(p->lbl_bt_saved_name, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_bt_saved_name, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_obj_set_width(p->lbl_bt_saved_name, 224);
    lv_label_set_long_mode(p->lbl_bt_saved_name, LV_LABEL_LONG_DOT);
    lv_label_set_text(p->lbl_bt_saved_name, "我的设备");
    lv_obj_align(p->lbl_bt_saved_name, LV_ALIGN_TOP_LEFT, 0, 7);

    p->lbl_bt_saved_sub = lv_label_create(p->row_bt_saved);
    lv_obj_set_style_text_font(p->lbl_bt_saved_sub, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_bt_saved_sub, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_obj_set_width(p->lbl_bt_saved_sub, 224);
    lv_label_set_long_mode(p->lbl_bt_saved_sub, LV_LABEL_LONG_DOT);
    lv_label_set_text(p->lbl_bt_saved_sub, "");
    lv_obj_align(p->lbl_bt_saved_sub, LV_ALIGN_BOTTOM_LEFT, 0, -7);

    p->pill_bt_saved_act = cpet_ds_create_button(
        p->row_bt_saved, "直连", 76, 34,
        CPET_COL_CYAN_DARK, CPET_COL_MINT, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(p->pill_bt_saved_act, 17, 0);
    lv_obj_set_style_border_width(p->pill_bt_saved_act, 1, 0);
    lv_obj_set_style_border_color(p->pill_bt_saved_act, lv_color_hex(CPET_COL_MINT), 0);
    lv_obj_set_style_shadow_opa(p->pill_bt_saved_act, LV_OPA_TRANSP, 0);
    lv_obj_align(p->pill_bt_saved_act, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(p->pill_bt_saved_act, on_bt_saved_act_click, LV_EVENT_CLICKED, p);
    lv_obj_add_flag(p->row_bt_saved, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *r_bt_scan = lv_obj_create(g3);
    cpet_ds_make_container(r_bt_scan);
    lv_obj_set_size(r_bt_scan, CPET_CARD_W - 8, 60);
    lv_obj_set_style_pad_top(r_bt_scan, 4, 0);
    lv_obj_set_style_pad_bottom(r_bt_scan, 6, 0);

    p->pill_bt_scan = cpet_ds_create_button(
        r_bt_scan, "开始扫描蓝牙耳机", CPET_CARD_W - 24, 50,
        CPET_COL_CYAN_DARK, CPET_COL_CYAN, CPET_FONT_20, NULL);
    lv_obj_set_style_radius(p->pill_bt_scan, 20, 0);
    lv_obj_set_style_border_width(p->pill_bt_scan, 1, 0);
    lv_obj_set_style_border_color(p->pill_bt_scan, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_border_opa(p->pill_bt_scan, LV_OPA_70, 0);
    lv_obj_set_style_shadow_opa(p->pill_bt_scan, LV_OPA_TRANSP, 0);
    lv_obj_align(p->pill_bt_scan, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_event_cb(p->pill_bt_scan, on_bt_scan_click, LV_EVENT_CLICKED, p);

    for (uint8_t i = 0; i < CPET_BT_MAX_DEVS; ++i) {
        p->bt_ctx[i].page = p;
        p->bt_ctx[i].idx = i;
        lv_obj_t *row = create_setting_row(g3, "", true, on_bt_dev_click, &p->bt_ctx[i]);
        lv_obj_t *nm = lv_label_create(row);
        lv_obj_set_style_text_font(nm, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(nm, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
        lv_obj_set_width(nm, 200);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_label_set_text(nm, "");
        lv_obj_align(nm, LV_ALIGN_LEFT_MID, 0, 0);

        lv_obj_t *rs = lv_label_create(row);
        lv_obj_set_style_text_font(rs, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(rs, lv_color_hex(CPET_COL_CYAN), 0);
        lv_label_set_text(rs, "");
        lv_obj_align(rs, LV_ALIGN_RIGHT_MID, 0, 0);

        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        p->bt_rows[i] = row;
        p->bt_row_names[i] = nm;
        p->bt_row_rssi[i] = rs;
    }

    lv_obj_t *r_bt_chime = create_setting_row(g3, "连机《欢乐颂》", true, NULL, NULL);
    p->sw_bt_chime = lv_switch_create(r_bt_chime);
    apply_switch_style(p->sw_bt_chime);
    lv_obj_add_event_cb(p->sw_bt_chime, on_bt_chime_sw, LV_EVENT_VALUE_CHANGED, p);

    lv_obj_t *r_bt_test = create_setting_row(g3, "试听提示音", false, on_bt_test_click, p);
    lv_obj_t *pill_test = cpet_ds_create_pill(r_bt_test, "试听", CPET_COL_MINT, CPET_COL_MINT, LV_OPA_20);
    lv_obj_align(pill_test, LV_ALIGN_RIGHT_MID, 0, 0);

    return p;
}

void cpet_page_settings_update(cpet_page_settings_t *page, const cpet_ui_model_t *m)
{
    if (!page || !m) return;

    if (m->lock_enabled) lv_obj_add_state(page->sw_lock, LV_STATE_CHECKED);
    else lv_obj_clear_state(page->sw_lock, LV_STATE_CHECKED);

    char buf[48];
    if (m->pin_configured) {
        snprintf(buf, sizeof(buf), "已设 %u 位", (unsigned)m->pin_length);
    } else {
        snprintf(buf, sizeof(buf), "未设置");
    }
    lv_label_set_text(page->val_pin, buf);

    snprintf(buf, sizeof(buf), "%s",
             m->screen_off_label[0] ? m->screen_off_label : "30 秒");
    lv_label_set_text(page->val_screen_off, buf);

    snprintf(buf, sizeof(buf), "%s",
             m->aod_dur_label[0] ? m->aod_dur_label : "5 分钟");
    lv_label_set_text(page->val_aod, buf);

    const char *wpn = m->wallpaper_name[0]
                          ? m->wallpaper_name
                          : cpet_wallpaper_get_title(m->wallpaper_dual_set ? m->desktop_wallpaper_idx : m->wallpaper_idx);
    snprintf(buf, sizeof(buf), "%s", wpn);
    lv_label_set_text(page->val_wallpaper, buf);

    lv_label_set_text(page->val_ap, m->ap_ssid[0] ? m->ap_ssid : "CyberPet-Setup");

    /* AI 权限模式高亮刷新 */
    {
        const uint8_t pm = (m->ai_perm_mode <= 2u) ? m->ai_perm_mode : 1u;
        static const uint32_t kPermCols[3] = { CPET_COL_MINT, CPET_COL_CYAN, CPET_COL_AMBER };
        static const char *const kPermDescs[3] = {
            "极简：仅允许只读传感/时间/位置/记忆",
            "标准：日常自主，改配置/自编程需确认",
            "创造：开放自编程与配网，禁改底层"
        };
        for (uint8_t i = 0; i < 3; ++i) {
            if (!page->btn_ai_perm[i]) continue;
            const bool active = (i == pm);
            const uint32_t fg = active ? kPermCols[i] : CPET_COL_TEXT_SECOND;
            const uint32_t bg = active ? CPET_COL_CYAN_DARK : CPET_COL_ELEVATED;
            const uint32_t bd = active ? kPermCols[i] : CPET_COL_BORDER;
            lv_obj_set_style_bg_color(page->btn_ai_perm[i], lv_color_hex(bg), 0);
            lv_obj_set_style_border_color(page->btn_ai_perm[i], lv_color_hex(bd), 0);
            lv_obj_t *bl = lv_obj_get_child(page->btn_ai_perm[i], 0);
            if (bl) lv_obj_set_style_text_color(bl, lv_color_hex(fg), 0);
        }
        if (page->lbl_ai_perm_desc) {
            lv_label_set_text(page->lbl_ai_perm_desc, kPermDescs[pm]);
        }
    }

    /* Wi-Fi 扫描与连接状态刷新 */
    if (page->lbl_wifi_status) {
        char wbuf[64];
        if (m->wifi_status_text[0]) {
            snprintf(wbuf, sizeof(wbuf), "%s", m->wifi_status_text);
            lv_obj_set_style_text_color(page->lbl_wifi_status,
                lv_color_hex(m->wifi_connected ? CPET_COL_MINT : CPET_COL_CYAN), 0);
        } else if (m->wifi_connected) {
            snprintf(wbuf, sizeof(wbuf), "Wi-Fi 已连: %s",
                     m->wifi_active_ssid[0] ? m->wifi_active_ssid : "已连接");
            lv_obj_set_style_text_color(page->lbl_wifi_status, lv_color_hex(CPET_COL_MINT), 0);
        } else {
            snprintf(wbuf, sizeof(wbuf), "Wi-Fi 未连接 (%s)",
                     m->wifi_active_ssid[0] ? m->wifi_active_ssid : "待配网");
            lv_obj_set_style_text_color(page->lbl_wifi_status, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
        }
        lv_label_set_text(page->lbl_wifi_status, wbuf);
    }
    if (page->btn_wifi_scan) {
        lv_obj_t *sl = lv_obj_get_child(page->btn_wifi_scan, 0);
        if (sl) lv_label_set_text(sl, m->wifi_scanning ? "扫描中..." : "扫描 Wi-Fi");
    }
    {
        uint8_t wcnt = (m->wifi_scan_count <= CPET_WIFI_MAX_APS) ? m->wifi_scan_count : CPET_WIFI_MAX_APS;
        for (uint8_t i = 0; i < CPET_WIFI_MAX_APS; ++i) {
            if (i < wcnt && m->wifi_scan_list[i].ssid[0]) {
                page->wifi_aps[i] = m->wifi_scan_list[i];
                lv_label_set_text(page->wifi_row_ssids[i], m->wifi_scan_list[i].ssid);
                snprintf(buf, sizeof(buf), "%d dBm %s",
                         (int)m->wifi_scan_list[i].rssi,
                         m->wifi_scan_list[i].open ? "免密" : "加密");
                lv_label_set_text(page->wifi_row_infos[i], buf);
                lv_obj_set_style_text_color(page->wifi_row_infos[i],
                    lv_color_hex(m->wifi_scan_list[i].open ? CPET_COL_MINT : CPET_COL_CYAN), 0);
                lv_obj_clear_flag(page->wifi_rows[i], LV_OBJ_FLAG_HIDDEN);
            } else {
                memset(&page->wifi_aps[i], 0, sizeof(page->wifi_aps[i]));
                lv_obj_add_flag(page->wifi_rows[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    /* 蓝牙音频组刷新 */
    if (m->bt_connected) {
        snprintf(buf, sizeof(buf), "已连: %s", m->bt_device[0] ? m->bt_device : "蓝牙耳机");
        lv_obj_set_style_text_color(page->lbl_bt_status, lv_color_hex(CPET_COL_MINT), 0);
        lv_obj_clear_flag(page->pill_bt_disc, LV_OBJ_FLAG_HIDDEN);
    } else if (m->bt_state == 1) {
        snprintf(buf, sizeof(buf), "%s", m->bt_status_text[0] ? m->bt_status_text : "正在扫描蓝牙耳机...");
        lv_obj_set_style_text_color(page->lbl_bt_status, lv_color_hex(CPET_COL_CYAN), 0);
        lv_obj_add_flag(page->pill_bt_disc, LV_OBJ_FLAG_HIDDEN);
    } else if (m->bt_state == 2) {
        snprintf(buf, sizeof(buf), "%s", m->bt_status_text[0] ? m->bt_status_text : "正在连接耳机...");
        lv_obj_set_style_text_color(page->lbl_bt_status, lv_color_hex(CPET_COL_CYAN), 0);
        lv_obj_clear_flag(page->pill_bt_disc, LV_OBJ_FLAG_HIDDEN);
    } else {
        snprintf(buf, sizeof(buf), "%s", m->bt_status_text[0] ? m->bt_status_text : "未连接耳机");
        lv_obj_set_style_text_color(page->lbl_bt_status, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
        lv_obj_add_flag(page->pill_bt_disc, LV_OBJ_FLAG_HIDDEN);
    }
    lv_label_set_text(page->lbl_bt_status, buf);

    if (page->row_bt_saved) {
        if (m->bt_saved_mac[0]) {
            snprintf(page->bt_saved_mac, sizeof(page->bt_saved_mac), "%s", m->bt_saved_mac);
            snprintf(buf, sizeof(buf), "我的设备: %s",
                     m->bt_saved_name[0] ? m->bt_saved_name : "蓝牙耳机");
            lv_label_set_text(page->lbl_bt_saved_name, buf);
            lv_label_set_text(page->lbl_bt_saved_sub, m->bt_saved_mac);
            page->bt_saved_is_conn = m->bt_connected;
            const bool conn_now = m->bt_connected;
            const bool connecting = (!conn_now && m->bt_state == 2);
            const uint32_t act_col = conn_now ? CPET_COL_CORAL : (connecting ? CPET_COL_AMBER : CPET_COL_MINT);
            const uint32_t act_bg  = conn_now ? CPET_COL_CARD : (connecting ? CPET_COL_CARD : CPET_COL_CYAN_DARK);
            const char *act_txt    = conn_now ? "断开" : (connecting ? "连接中" : "直连");
            lv_obj_set_style_bg_color(page->pill_bt_saved_act, lv_color_hex(act_bg), 0);
            lv_obj_set_style_border_color(page->pill_bt_saved_act, lv_color_hex(act_col), 0);
            lv_obj_t *albl = lv_obj_get_child(page->pill_bt_saved_act, 0);
            if (albl) {
                lv_obj_set_style_text_color(albl, lv_color_hex(act_col), 0);
                lv_label_set_text(albl, act_txt);
            }
            lv_obj_clear_flag(page->row_bt_saved, LV_OBJ_FLAG_HIDDEN);
        } else {
            page->bt_saved_mac[0] = '\0';
            page->bt_saved_is_conn = false;
            lv_obj_add_flag(page->row_bt_saved, LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (page->pill_bt_scan) {
        const bool scanning = (m->bt_state == 1);
        const uint32_t fg = scanning ? CPET_COL_AMBER : CPET_COL_CYAN;
        lv_obj_set_style_border_color(page->pill_bt_scan, lv_color_hex(fg), 0);
        lv_obj_t *lbl = lv_obj_get_child(page->pill_bt_scan, 0);
        if (lbl) {
            lv_obj_set_style_text_color(lbl, lv_color_hex(fg), 0);
            lv_label_set_text(lbl, scanning ? "正在扫描蓝牙耳机..." : "开始扫描蓝牙耳机");
        }
    }

    uint8_t cnt = (m->bt_scan_count <= CPET_BT_MAX_DEVS) ? m->bt_scan_count : CPET_BT_MAX_DEVS;
    for (uint8_t i = 0; i < CPET_BT_MAX_DEVS; ++i) {
        if (i < cnt) {
            memcpy(page->bt_bdas[i], m->bt_scan_list[i].bda, sizeof(page->bt_bdas[i]));
            page->bt_bdas[i][17] = '\0';
            lv_label_set_text(page->bt_row_names[i],
                              m->bt_scan_list[i].name[0] ? m->bt_scan_list[i].name : m->bt_scan_list[i].bda);
            snprintf(buf, sizeof(buf), "%d dBm 配对", (int)m->bt_scan_list[i].rssi);
            lv_label_set_text(page->bt_row_rssi[i], buf);
            lv_obj_clear_flag(page->bt_rows[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            page->bt_bdas[i][0] = '\0';
            lv_obj_add_flag(page->bt_rows[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (m->bt_chime_enabled) lv_obj_add_state(page->sw_bt_chime, LV_STATE_CHECKED);
    else lv_obj_clear_state(page->sw_bt_chime, LV_STATE_CHECKED);
}
