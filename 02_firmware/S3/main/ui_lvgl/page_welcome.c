/**
 * @file page_welcome.c
 * @brief CyberPet OOBE 首次开机网络配置向导（默认开放网 Campus-Open + 独立热点切换）
 */
#include "ui_pages.h"
#include "ui_theme_ds.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct cpet_page_welcome {
    lv_obj_t *root;
    lv_obj_t *status_pill;
    lv_obj_t *lbl_mac;

    /* 概览视图（默认视图：默认网 Campus-Open 与独立热点双卡片 + 双按钮） */
    lv_obj_t *overview_box;
    lv_obj_t *card_campus_sub;
    lv_obj_t *card_hotspot_sub;
    lv_obj_t *btn_campus_enter;
    lv_obj_t *btn_open_hotspot;

    /* 独立热点切换/配网向导面板 */
    lv_obj_t *hotspot_box;
    lv_obj_t *btn_start_prov;
    lv_obj_t *lbl_start_prov;
    lv_obj_t *btn_restore_atv;
    lv_obj_t *lbl_prov_hint;

    /* 开机密码引导子面板 */
    lv_obj_t *pin_prompt_box;

    bool hotspot_expanded;
    bool pin_prompt_active;
    bool pending_use_campus;
    bool cached_pin_configured;
    const cpet_ui_callbacks_t *cbs;
};

static void sync_welcome_subview(cpet_page_welcome_t *p)
{
    if (!p) return;
    lv_obj_add_flag(p->overview_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->hotspot_box, LV_OBJ_FLAG_HIDDEN);
    if (p->pin_prompt_box) {
        lv_obj_add_flag(p->pin_prompt_box, LV_OBJ_FLAG_HIDDEN);
    }
    if (p->pin_prompt_active && p->pin_prompt_box) {
        lv_obj_clear_flag(p->pin_prompt_box, LV_OBJ_FLAG_HIDDEN);
    } else if (p->hotspot_expanded) {
        lv_obj_clear_flag(p->hotspot_box, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(p->overview_box, LV_OBJ_FLAG_HIDDEN);
    }
}

static void set_hotspot_mode(cpet_page_welcome_t *p, bool expanded)
{
    if (!p) return;
    p->hotspot_expanded = expanded;
    p->pin_prompt_active = false;
    sync_welcome_subview(p);
}

static void finish_enter_system(cpet_page_welcome_t *p, bool use_campus)
{
    if (!p || !p->cbs) return;
    if (use_campus) {
        if (p->cbs->on_welcome_use_campus) {
            p->cbs->on_welcome_use_campus(p->cbs->user_data);
        } else if (p->cbs->on_welcome_enter) {
            p->cbs->on_welcome_enter(p->cbs->user_data);
        }
    } else {
        if (p->cbs->on_welcome_enter) {
            p->cbs->on_welcome_enter(p->cbs->user_data);
        } else if (p->cbs->on_welcome_use_campus) {
            p->cbs->on_welcome_use_campus(p->cbs->user_data);
        }
    }
}

static void on_use_campus_click(lv_event_t *e)
{
    cpet_page_welcome_t *p = (cpet_page_welcome_t *)lv_event_get_user_data(e);
    if (!p || !p->cbs) return;
    if (!p->cached_pin_configured && p->cbs->on_welcome_config_pin) {
        p->pending_use_campus = true;
        p->pin_prompt_active = true;
        sync_welcome_subview(p);
        return;
    }
    finish_enter_system(p, true);
}

static void on_enter_direct_click(lv_event_t *e)
{
    cpet_page_welcome_t *p = (cpet_page_welcome_t *)lv_event_get_user_data(e);
    if (!p || !p->cbs) return;
    if (!p->cached_pin_configured && p->cbs->on_welcome_config_pin) {
        p->pending_use_campus = false;
        p->pin_prompt_active = true;
        sync_welcome_subview(p);
        return;
    }
    finish_enter_system(p, false);
}

static void on_pin_setup_oobe_click(lv_event_t *e)
{
    cpet_page_welcome_t *p = (cpet_page_welcome_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_welcome_config_pin) {
        p->cbs->on_welcome_config_pin(p->pending_use_campus, p->cbs->user_data);
    }
}

static void on_pin_skip_oobe_click(lv_event_t *e)
{
    cpet_page_welcome_t *p = (cpet_page_welcome_t *)lv_event_get_user_data(e);
    if (!p) return;
    p->pin_prompt_active = false;
    sync_welcome_subview(p);
    finish_enter_system(p, p->pending_use_campus);
}

static void on_pin_back_oobe_click(lv_event_t *e)
{
    cpet_page_welcome_t *p = (cpet_page_welcome_t *)lv_event_get_user_data(e);
    if (!p) return;
    p->pin_prompt_active = false;
    sync_welcome_subview(p);
}

static void on_expand_hotspot_click(lv_event_t *e)
{
    cpet_page_welcome_t *p = (cpet_page_welcome_t *)lv_event_get_user_data(e);
    set_hotspot_mode(p, true);
}

static void on_back_overview_click(lv_event_t *e)
{
    cpet_page_welcome_t *p = (cpet_page_welcome_t *)lv_event_get_user_data(e);
    set_hotspot_mode(p, false);
}

static void on_start_prov_click(lv_event_t *e)
{
    cpet_page_welcome_t *p = (cpet_page_welcome_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_welcome_start_prov) {
        p->cbs->on_welcome_start_prov(p->cbs->user_data);
    }
}

static void on_restore_atv_click(lv_event_t *e)
{
    cpet_page_welcome_t *p = (cpet_page_welcome_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_welcome_restore_default) {
        p->cbs->on_welcome_restore_default(p->cbs->user_data);
    }
}

static lv_obj_t *create_oobe_card(lv_obj_t *parent, const char *icon_sym,
                                  uint32_t accent_hex, const char *title,
                                  const char *sub, lv_obj_t **out_sub)
{
    lv_obj_t *card = cpet_ds_create_card(parent, CPET_CARD_W, 88);
    lv_obj_set_style_radius(card, 20, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_border_opa(card, LV_OPA_50, 0);
    lv_obj_set_style_pad_left(card, 14, 0);
    lv_obj_set_style_pad_right(card, 14, 0);
    lv_obj_set_style_pad_top(card, 10, 0);
    lv_obj_set_style_pad_bottom(card, 10, 0);

    lv_obj_t *badge = lv_obj_create(card);
    lv_obj_remove_style_all(badge);
    lv_obj_set_size(badge, 44, 44);
    lv_obj_set_style_radius(badge, 14, 0);
    lv_obj_set_style_bg_color(badge, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_20, 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_border_color(badge, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_border_opa(badge, LV_OPA_60, 0);
    lv_obj_align(badge, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *ic = lv_label_create(badge);
    lv_obj_set_style_text_font(ic, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(ic, lv_color_hex(accent_hex), 0);
    lv_label_set_text(ic, icon_sym);
    lv_obj_center(ic);

    lv_obj_t *lbl_t = lv_label_create(card);
    lv_obj_set_style_text_font(lbl_t, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(lbl_t, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(lbl_t, title);
    lv_obj_set_pos(lbl_t, 56, 2);

    lv_obj_t *lbl_s = lv_label_create(card);
    lv_obj_set_style_text_font(lbl_s, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(lbl_s, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_obj_set_width(lbl_s, 276);
    lv_label_set_long_mode(lbl_s, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_s, sub);
    lv_obj_set_pos(lbl_s, 56, 30);
    if (out_sub) *out_sub = lbl_s;

    return card;
}

cpet_page_welcome_t *cpet_page_welcome_create(lv_obj_t *parent, const cpet_ui_callbacks_t *cbs)
{
    cpet_page_welcome_t *p = (cpet_page_welcome_t *)calloc(1, sizeof(*p));
    p->cbs = cbs;

    p->root = lv_obj_create(parent);
    cpet_ds_make_container(p->root);
    lv_obj_set_size(p->root, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(p->root, lv_color_hex(CPET_COL_BG), 0);
    lv_obj_set_style_bg_opa(p->root, LV_OPA_COVER, 0);

    /* ── 顶部 R=112 安全区标题与实时联网胶囊 ── */
    lv_obj_t *title = lv_label_create(p->root);
    lv_obj_set_style_text_font(title, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(title, "欢迎唤醒 CyberPet");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 22);

    p->status_pill = cpet_ds_create_pill(
        p->root, "当前网络: 默认网 Campus-Open", CPET_COL_CYAN, CPET_COL_CYAN, LV_OPA_20);
    lv_obj_align(p->status_pill, LV_ALIGN_TOP_MID, 0, 52);

    p->lbl_mac = lv_label_create(p->root);
    lv_obj_set_style_text_font(p->lbl_mac, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_mac, lv_color_hex(CPET_COL_TEXT_MUTED), 0);
    lv_label_set_text(p->lbl_mac, "首次开机配置 · 网络可随时切换");
    lv_obj_align(p->lbl_mac, LV_ALIGN_TOP_MID, 0, 82);

    /* ── 1. 默认网络说明与双按钮容器 (y=110..480) ── */
    p->overview_box = lv_obj_create(p->root);
    cpet_ds_make_container(p->overview_box);
    lv_obj_set_size(p->overview_box, CPET_SCREEN_W, 386);
    lv_obj_set_pos(p->overview_box, 0, 110);

    lv_obj_t *c1 = create_oobe_card(
        p->overview_box, CPET_ICON_WIFI, CPET_COL_MINT,
        "出厂默认开放网 (Campus-Open)",
        "默认免密连接开放网 Campus-Open，开机即可联网",
        &p->card_campus_sub);
    lv_obj_align(c1, LV_ALIGN_TOP_MID, 0, 0);

    lv_obj_t *c2 = create_oobe_card(
        p->overview_box, CPET_ICON_SETTINGS, CPET_COL_PURPLE,
        "可独立连接其他热点",
        "支持手机热点或 Wi-Fi，可随时一键恢复 Campus-Open",
        &p->card_hotspot_sub);
    lv_obj_align(c2, LV_ALIGN_TOP_MID, 0, 98);

    p->btn_campus_enter = cpet_ds_create_button(
        p->overview_box, "使用校园网，进入系统", 296, 50,
        CPET_COL_CYAN, CPET_COL_BG, CPET_FONT_20, NULL);
    lv_obj_set_style_radius(p->btn_campus_enter, 25, 0);
    lv_obj_align(p->btn_campus_enter, LV_ALIGN_TOP_MID, 0, 204);
    lv_obj_add_event_cb(p->btn_campus_enter, on_use_campus_click, LV_EVENT_CLICKED, p);

    p->btn_open_hotspot = cpet_ds_create_button(
        p->overview_box, "连接独立热点", 248, 44,
        CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, CPET_FONT_20, NULL);
    lv_obj_set_style_radius(p->btn_open_hotspot, 22, 0);
    lv_obj_set_style_border_color(p->btn_open_hotspot, lv_color_hex(CPET_COL_PURPLE), 0);
    lv_obj_set_style_border_opa(p->btn_open_hotspot, LV_OPA_70, 0);
    lv_obj_align(p->btn_open_hotspot, LV_ALIGN_TOP_MID, 0, 266);
    lv_obj_add_event_cb(p->btn_open_hotspot, on_expand_hotspot_click, LV_EVENT_CLICKED, p);

    lv_obj_t *hint = lv_label_create(p->overview_box);
    lv_obj_set_style_text_font(hint, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(CPET_COL_TEXT_MUTED), 0);
    lv_label_set_text(hint, "可在设置中随时切网或重播向导");
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 324);

    /* ── 2. 独立热点设置/配网抽屉 (hotspot_expanded=true 时显示) ── */
    p->hotspot_box = lv_obj_create(p->root);
    cpet_ds_make_container(p->hotspot_box);
    lv_obj_set_size(p->hotspot_box, CPET_SCREEN_W, 386);
    lv_obj_set_pos(p->hotspot_box, 0, 110);
    lv_obj_add_flag(p->hotspot_box, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *step_card = cpet_ds_create_card(p->hotspot_box, CPET_CARD_W, 134);
    lv_obj_set_style_radius(step_card, 20, 0);
    lv_obj_set_style_border_color(step_card, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_border_opa(step_card, LV_OPA_50, 0);
    lv_obj_set_style_pad_all(step_card, 14, 0);
    lv_obj_align(step_card, LV_ALIGN_TOP_MID, 0, 0);

    lv_obj_t *step_t = lv_label_create(step_card);
    lv_obj_set_style_text_font(step_t, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(step_t, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(step_t, "独立热点配网步骤");
    lv_obj_set_pos(step_t, 0, 0);

    p->lbl_prov_hint = lv_label_create(step_card);
    lv_obj_set_style_text_font(p->lbl_prov_hint, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_prov_hint, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_obj_set_width(p->lbl_prov_hint, CPET_CARD_W - 28);
    lv_label_set_long_mode(p->lbl_prov_hint, LV_LABEL_LONG_WRAP);
    lv_label_set_text(p->lbl_prov_hint,
        "1. 点下方开启 CyberPet-Setup 热点\n"
        "2. 手机连热点打开 192.168.4.1\n"
        "3. 填热点名/密码保存（或串口 WIFI）");
    lv_obj_set_pos(p->lbl_prov_hint, 0, 30);

    p->btn_start_prov = cpet_ds_create_button(
        p->hotspot_box, "开启配网热点 CyberPet-Setup", 322, 46,
        CPET_COL_AMBER, CPET_COL_BG, CPET_FONT_16, &p->lbl_start_prov);
    lv_obj_set_style_radius(p->btn_start_prov, 23, 0);
    lv_obj_align(p->btn_start_prov, LV_ALIGN_TOP_MID, 0, 146);
    lv_obj_add_event_cb(p->btn_start_prov, on_start_prov_click, LV_EVENT_CLICKED, p);

    p->btn_restore_atv = cpet_ds_create_button(
        p->hotspot_box, "恢复默认 Campus-Open", 304, 44,
        CPET_COL_ELEVATED, CPET_COL_MINT, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(p->btn_restore_atv, 22, 0);
    lv_obj_set_style_border_color(p->btn_restore_atv, lv_color_hex(CPET_COL_MINT), 0);
    lv_obj_set_style_border_opa(p->btn_restore_atv, LV_OPA_60, 0);
    lv_obj_align(p->btn_restore_atv, LV_ALIGN_TOP_MID, 0, 202);
    lv_obj_add_event_cb(p->btn_restore_atv, on_restore_atv_click, LV_EVENT_CLICKED, p);

    lv_obj_t *btn_back = cpet_ds_create_button(
        p->hotspot_box, "返回", 118, 44,
        CPET_COL_CARD, CPET_COL_TEXT_PRIMARY, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(btn_back, 22, 0);
    lv_obj_set_pos(btn_back, 52, 260);
    lv_obj_add_event_cb(btn_back, on_back_overview_click, LV_EVENT_CLICKED, p);

    lv_obj_t *btn_enter2 = cpet_ds_create_button(
        p->hotspot_box, "进入系统", 174, 44,
        CPET_COL_CYAN, CPET_COL_BG, CPET_FONT_20, NULL);
    lv_obj_set_style_radius(btn_enter2, 22, 0);
    lv_obj_set_pos(btn_enter2, 184, 260);
    lv_obj_add_event_cb(btn_enter2, on_enter_direct_click, LV_EVENT_CLICKED, p);

    /* ── 3. 开机锁屏密码引导子面板 (y=110..480) ── */
    p->pin_prompt_box = lv_obj_create(p->root);
    cpet_ds_make_container(p->pin_prompt_box);
    lv_obj_set_size(p->pin_prompt_box, CPET_SCREEN_W, 386);
    lv_obj_set_pos(p->pin_prompt_box, 0, 110);
    lv_obj_add_flag(p->pin_prompt_box, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *c_pin = create_oobe_card(
        p->pin_prompt_box, CPET_ICON_SETTINGS, CPET_COL_CYAN,
        "设置 6 位开机锁屏密码",
        "建议设置 6 位数字锁屏密码保护隐私，可随时在设置或串口修改",
        NULL);
    lv_obj_align(c_pin, LV_ALIGN_TOP_MID, 0, 0);

    lv_obj_t *btn_set_pin = cpet_ds_create_button(
        p->pin_prompt_box, "设置 6 位锁屏密码", 296, 50,
        CPET_COL_CYAN, CPET_COL_BG, CPET_FONT_20, NULL);
    lv_obj_set_style_radius(btn_set_pin, 25, 0);
    lv_obj_align(btn_set_pin, LV_ALIGN_TOP_MID, 0, 120);
    lv_obj_add_event_cb(btn_set_pin, on_pin_setup_oobe_click, LV_EVENT_CLICKED, p);

    lv_obj_t *btn_skip_pin = cpet_ds_create_button(
        p->pin_prompt_box, "暂不设置，直接进入", 296, 46,
        CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(btn_skip_pin, 23, 0);
    lv_obj_set_style_border_color(btn_skip_pin, lv_color_hex(CPET_COL_BORDER), 0);
    lv_obj_set_style_border_opa(btn_skip_pin, LV_OPA_70, 0);
    lv_obj_align(btn_skip_pin, LV_ALIGN_TOP_MID, 0, 184);
    lv_obj_add_event_cb(btn_skip_pin, on_pin_skip_oobe_click, LV_EVENT_CLICKED, p);

    lv_obj_t *btn_pin_back = cpet_ds_create_button(
        p->pin_prompt_box, "返回", 136, 42,
        CPET_COL_CARD, CPET_COL_TEXT_PRIMARY, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(btn_pin_back, 21, 0);
    lv_obj_align(btn_pin_back, LV_ALIGN_TOP_MID, 0, 244);
    lv_obj_add_event_cb(btn_pin_back, on_pin_back_oobe_click, LV_EVENT_CLICKED, p);

    return p;
}

void cpet_page_welcome_update(cpet_page_welcome_t *page, const cpet_ui_model_t *m)
{
    if (!page || !m) return;
    page->cached_pin_configured = m->pin_configured;
    if (m->show_welcome) {
        lv_obj_clear_flag(page->root, LV_OBJ_FLAG_HIDDEN);
    } else {
        page->pin_prompt_active = false;
        page->hotspot_expanded = false;
        sync_welcome_subview(page);
        lv_obj_add_flag(page->root, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    const char *ssid = m->wifi_active_ssid[0]
                           ? m->wifi_active_ssid
                           : (m->wifi_ssid[0] ? m->wifi_ssid : "Campus-Open");
    char pill_buf[64];
    uint32_t pill_col = CPET_COL_CYAN;
    if (m->wifi_prov_active) {
        snprintf(pill_buf, sizeof(pill_buf), "配网热点已开启: 192.168.4.1");
        pill_col = CPET_COL_AMBER;
    } else if (m->wifi_connected) {
        snprintf(pill_buf, sizeof(pill_buf), "当前网络: %s · 已联网", ssid);
        pill_col = CPET_COL_MINT;
    } else if (m->wifi_using_default || strcmp(ssid, "Campus-Open") == 0) {
        snprintf(pill_buf, sizeof(pill_buf), "当前网络: 默认网 Campus-Open · 连接中");
        pill_col = CPET_COL_CYAN;
    } else {
        snprintf(pill_buf, sizeof(pill_buf), "当前网络: %s · 连接中", ssid);
        pill_col = CPET_COL_PURPLE;
    }
    cpet_ds_update_pill(page->status_pill, pill_buf, pill_col);

    char id_buf[64];
    const char *id_str = m->oobe_mac_str[0]
                             ? m->oobe_mac_str
                             : (m->device_id[0] ? m->device_id : "CP-INIT");
    snprintf(id_buf, sizeof(id_buf), "设备: %s · 热点可随时切换", id_str);
    lv_label_set_text(page->lbl_mac, id_buf);

    if (page->lbl_start_prov) {
        lv_label_set_text(page->lbl_start_prov,
                          m->wifi_prov_active
                              ? "配网热点运行中 (192.168.4.1)"
                              : "开启配网热点 CyberPet-Setup");
    }
}

lv_obj_t *cpet_page_welcome_root(cpet_page_welcome_t *page)
{
    return page ? page->root : NULL;
}
