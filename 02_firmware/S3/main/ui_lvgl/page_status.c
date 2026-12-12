/**
 * @file page_status.c
 * @brief 设备状态页（统一 ← 安全顶栏 + 2x2 关键指标磁贴 + 系统详情卡片）
 */
#include "ui_pages.h"
#include "ui_theme_ds.h"
#include <stdio.h>
#include <stdlib.h>

struct cpet_page_status {
    lv_obj_t *root;
    cpet_app_header_t header;
    lv_obj_t *val_bat;
    lv_obj_t *sub_bat;
    lv_obj_t *val_tf;
    lv_obj_t *sub_tf;
    lv_obj_t *val_wifi;
    lv_obj_t *sub_wifi;
    lv_obj_t *val_bt;
    lv_obj_t *sub_bt;
    lv_obj_t *val_fw;
    lv_obj_t *val_arch;
    lv_obj_t *val_sensor;
    lv_obj_t *val_id;
    const cpet_ui_callbacks_t *cbs;
    cpet_nav_cb_t on_nav;
    void         *nav_ud;
};

static void on_back_click(lv_event_t *e)
{
    cpet_page_status_t *p = (cpet_page_status_t *)lv_event_get_user_data(e);
    if (p && p->on_nav) p->on_nav(CPET_OS_VIEW_DESKTOP, 0, p->nav_ud);
}

static lv_obj_t *create_metric_tile(lv_obj_t *parent, const char *sym, const lv_font_t *sym_font,
                                    const char *title, uint32_t col_hex,
                                    lv_obj_t **out_val, lv_obj_t **out_sub)
{
    lv_obj_t *card = cpet_ds_create_card(parent, 177, 84);
    lv_obj_set_style_radius(card, 20, 0);
    lv_obj_set_style_pad_all(card, 12, 0);

    lv_obj_t *hdr_row = lv_obj_create(card);
    cpet_ds_make_container(hdr_row);
    lv_obj_set_size(hdr_row, 152, 22);
    lv_obj_set_flex_flow(hdr_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hdr_row, 5, 0);
    lv_obj_set_pos(hdr_row, 0, -2);

    lv_obj_t *lbl_ic = lv_label_create(hdr_row);
    lv_obj_set_style_text_font(lbl_ic, sym_font ? sym_font : CPET_FONT_16, 0);
    lv_obj_set_style_text_color(lbl_ic, lv_color_hex(col_hex), 0);
    lv_label_set_text(lbl_ic, sym);

    lv_obj_t *lbl_t = lv_label_create(hdr_row);
    lv_obj_set_style_text_font(lbl_t, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(lbl_t, lv_color_hex(col_hex), 0);
    lv_label_set_text(lbl_t, title);

    lv_obj_t *lbl_v = lv_label_create(card);
    lv_obj_set_style_text_font(lbl_v, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(lbl_v, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_long_mode(lbl_v, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl_v, 150);
    lv_obj_set_pos(lbl_v, 0, 20);

    lv_obj_t *lbl_s = lv_label_create(card);
    lv_obj_set_style_text_font(lbl_s, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(lbl_s, lv_color_hex(CPET_COL_TEXT_MUTED), 0);
    lv_label_set_long_mode(lbl_s, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl_s, 150);
    lv_obj_set_pos(lbl_s, 0, 44);

    if (out_val) *out_val = lbl_v;
    if (out_sub) *out_sub = lbl_s;
    return card;
}

static lv_obj_t *create_kv_row(lv_obj_t *parent, const char *key, uint32_t val_col, bool divider)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, CPET_CARD_W - 32, 36);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *k = lv_label_create(row);
    lv_obj_set_style_text_font(k, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(k, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(k, key);
    lv_obj_align(k, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *v = lv_label_create(row);
    lv_obj_set_style_text_font(v, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(v, lv_color_hex(val_col), 0);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, 0, 0);

    if (divider) {
        lv_obj_t *div = lv_obj_create(parent);
        lv_obj_remove_style_all(div);
        lv_obj_set_size(div, CPET_CARD_W - 32, 1);
        lv_obj_set_style_bg_color(div, lv_color_hex(CPET_COL_BORDER), 0);
        lv_obj_set_style_bg_opa(div, LV_OPA_50, 0);
    }
    return v;
}

cpet_page_status_t *cpet_page_status_create(lv_obj_t *parent,
                                            const cpet_ui_callbacks_t *cbs,
                                            cpet_nav_cb_t on_nav,
                                            void *nav_ud)
{
    cpet_page_status_t *p = (cpet_page_status_t *)calloc(1, sizeof(*p));
    p->cbs = cbs;
    p->on_nav = on_nav;
    p->nav_ud = nav_ud;

    p->root = lv_obj_create(parent);
    cpet_ds_make_container(p->root);
    lv_obj_set_size(p->root, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(p->root, lv_color_hex(CPET_COL_BG), 0);
    lv_obj_set_style_bg_opa(p->root, LV_OPA_COVER, 0);

    /* 1. 顶部安全导航栏 */
    cpet_ds_create_app_header(
        p->root, "设备状态", "硬件就绪", CPET_COL_MINT, false,
        on_back_click, NULL, p, &p->header);

    /* 2. 2x2 关键指标磁贴 (y=58..234) */
    lv_obj_t *t_bat = create_metric_tile(p->root, LV_SYMBOL_BATTERY_3, CPET_FONT_16, "电池电量", CPET_COL_AMBER, &p->val_bat, &p->sub_bat);
    lv_obj_set_pos(t_bat, CPET_PAD_X, 58);

    lv_obj_t *t_tf = create_metric_tile(p->root, LV_SYMBOL_SD_CARD, CPET_FONT_16, "TF 存储卡", CPET_COL_CYAN, &p->val_tf, &p->sub_tf);
    lv_obj_set_pos(t_tf, CPET_PAD_X + 177 + 12, 58);

    lv_obj_t *t_wifi = create_metric_tile(p->root, CPET_ICON_WIFI, CPET_FONT_ICON_20, "无线网络", CPET_COL_MINT, &p->val_wifi, &p->sub_wifi);
    lv_obj_set_pos(t_wifi, CPET_PAD_X, 152);

    lv_obj_t *t_bt = create_metric_tile(p->root, CPET_ICON_BLUETOOTH, CPET_FONT_ICON_20, "蓝牙音频", CPET_COL_PURPLE, &p->val_bt, &p->sub_bt);
    lv_obj_set_pos(t_bt, CPET_PAD_X + 177 + 12, 152);

    /* 3. 系统详情卡片 (y=248..444, radius=26 避开底角) */
    lv_obj_t *info = cpet_ds_create_card(p->root, CPET_CARD_W, 196);
    lv_obj_set_style_radius(info, 26, 0);
    lv_obj_set_style_pad_left(info, 16, 0);
    lv_obj_set_style_pad_right(info, 16, 0);
    lv_obj_set_style_pad_top(info, 12, 0);
    lv_obj_set_style_pad_bottom(info, 12, 0);
    lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(info, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_pos(info, CPET_PAD_X, 248);

    p->val_fw = create_kv_row(info, "系统版本", CPET_COL_TEXT_PRIMARY, true);
    p->val_arch = create_kv_row(info, "核心架构", CPET_COL_TEXT_SECOND, true);
    p->val_sensor = create_kv_row(info, "外置传感器", CPET_COL_AMBER, true);
    p->val_id = create_kv_row(info, "设备编号", CPET_COL_CYAN, false);

    return p;
}

void cpet_page_status_update(cpet_page_status_t *page, const cpet_ui_model_t *m)
{
    if (!page || !m) return;

    char buf[48];
    snprintf(buf, sizeof(buf), "%u%%", (unsigned)m->battery_pct);
    lv_label_set_text(page->val_bat, buf);
    snprintf(buf, sizeof(buf), "%.2fV · %s", m->battery_mv / 1000.0f, m->charging ? "充电中" : "供电中");
    lv_label_set_text(page->sub_bat, buf);

    if (m->tf_mounted) {
        snprintf(buf, sizeof(buf), "%u MB", (unsigned)m->tf_free_mb);
        lv_label_set_text(page->val_tf, buf);
        snprintf(buf, sizeof(buf), "已挂载 · 共 %u MB", (unsigned)m->tf_total_mb);
        lv_label_set_text(page->sub_tf, buf);
    } else {
        lv_label_set_text(page->val_tf, "未插卡");
        lv_label_set_text(page->sub_tf, "请插入 FAT32 TF 卡");
    }

    if (m->wifi_connected) {
        lv_label_set_text(page->val_wifi, m->wifi_ssid[0] ? m->wifi_ssid : "已连接");
        lv_label_set_text(page->sub_wifi, "网络在线");
    } else {
        lv_label_set_text(page->val_wifi, "未连接");
        lv_label_set_text(page->sub_wifi, "热点配网待命");
    }

    if (m->bt_connected) {
        lv_label_set_text(page->val_bt, "已连接");
        lv_label_set_text(page->sub_bt, m->bt_device[0] ? m->bt_device : "蓝牙耳机");
    } else {
        lv_label_set_text(page->val_bt, "未连接");
        lv_label_set_text(page->sub_bt, "A2DP 待机");
    }

    lv_label_set_text(page->val_fw, m->fw_version[0] ? m->fw_version : "v0.21.0");
    lv_label_set_text(page->val_arch, m->arch_name[0] ? m->arch_name : "ESP32-S3 + ESP32-PICO");
    lv_label_set_text(page->val_sensor, m->sensor_status[0] ? m->sensor_status : "未装配");
    lv_label_set_text(page->val_id, m->device_id[0] ? m->device_id : "CP-A301-8F2C");
}
