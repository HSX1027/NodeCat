/**
 * @file overlay_lock.c
 * @brief 四态全屏浮层：AOD_CLOCK / LOCK_WALLPAPER（支持自定义 JPG/内置壁纸）/ PIN_ENTRY / USB_MSC
 */
#include "ui_pages.h"
#include "ui_theme_ds.h"
#include "cpet_wallpapers.h"
#include <stdio.h>
#include <stdlib.h>

#define PIN_MAX_DOTS 6

struct cpet_overlay_lock {
    lv_obj_t *root;

    /* 1. AOD_CLOCK */
    lv_obj_t *view_aod;
    lv_obj_t *aod_time;
    lv_obj_t *aod_date;
    lv_obj_t *aod_bat;

    /* 2. LOCK_WALLPAPER */
    lv_obj_t *view_wall;
    lv_obj_t *wall_img;
    lv_obj_t *wall_time;
    lv_obj_t *wall_date;
    lv_obj_t *wall_notif_pill;
    lv_obj_t *wall_notif_lbl;

    /* 3. PIN_ENTRY */
    lv_obj_t *view_pin;
    lv_obj_t *pin_title;
    lv_obj_t *pin_dots[PIN_MAX_DOTS];

    /* 4. USB_MSC */
    lv_obj_t *view_msc;
    lv_obj_t *msc_sub;

    const cpet_ui_callbacks_t *cbs;
};

static void on_wall_unlock_click(lv_event_t *e)
{
    cpet_overlay_lock_t *ov = (cpet_overlay_lock_t *)lv_event_get_user_data(e);
    if (ov && ov->cbs && ov->cbs->on_lock_unlock_swipe) {
        ov->cbs->on_lock_unlock_swipe(ov->cbs->user_data);
    }
}

typedef struct {
    cpet_overlay_lock_t *ov;
    char ch;
} pin_key_ctx_t;

static pin_key_ctx_t s_pin_ctx[12];

static void on_pin_btn_click(lv_event_t *e)
{
    pin_key_ctx_t *ctx = (pin_key_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->ov || !ctx->ov->cbs) return;
    const cpet_ui_callbacks_t *cbs = ctx->ov->cbs;
    if (ctx->ch == 'C') {
        if (cbs->on_pin_cancel) cbs->on_pin_cancel(cbs->user_data);
    } else if (ctx->ch == '<') {
        if (cbs->on_pin_backspace) cbs->on_pin_backspace(cbs->user_data);
    } else {
        if (cbs->on_pin_digit) cbs->on_pin_digit(ctx->ch, cbs->user_data);
    }
}

static void on_msc_exit_click(lv_event_t *e)
{
    cpet_overlay_lock_t *ov = (cpet_overlay_lock_t *)lv_event_get_user_data(e);
    if (ov && ov->cbs && ov->cbs->on_usb_msc_safe_exit) {
        ov->cbs->on_usb_msc_safe_exit(ov->cbs->user_data);
    }
}

/* ── 构建 1: AOD_CLOCK ── */
static void build_aod_view(cpet_overlay_lock_t *ov)
{
    ov->view_aod = lv_obj_create(ov->root);
    cpet_ds_make_container(ov->view_aod);
    lv_obj_set_size(ov->view_aod, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(ov->view_aod, lv_color_hex(CPET_COL_PURE_BLACK), 0);
    lv_obj_set_style_bg_opa(ov->view_aod, LV_OPA_COVER, 0);

    ov->aod_time = lv_label_create(ov->view_aod);
    lv_obj_set_style_text_font(ov->aod_time, CPET_FONT_NUM_48, 0);
    lv_obj_set_style_text_color(ov->aod_time, lv_color_hex(0xE2E8F0), 0);
    lv_label_set_text(ov->aod_time, "17:30");
    lv_obj_align(ov->aod_time, LV_ALIGN_CENTER, 0, -56);

    ov->aod_date = lv_label_create(ov->view_aod);
    lv_obj_set_style_text_font(ov->aod_date, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(ov->aod_date, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(ov->aod_date, "12月06日 星期日");
    lv_obj_align(ov->aod_date, LV_ALIGN_CENTER, 0, -8);

    lv_obj_t *sleep_row = lv_obj_create(ov->view_aod);
    cpet_ds_make_container(sleep_row);
    lv_obj_set_size(sleep_row, 140, 52);
    lv_obj_align(sleep_row, LV_ALIGN_CENTER, 0, 58);

    lv_obj_t *el = lv_obj_create(sleep_row);
    lv_obj_remove_style_all(el);
    lv_obj_set_size(el, 24, 4);
    lv_obj_set_style_radius(el, 2, 0);
    lv_obj_set_style_bg_color(el, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_bg_opa(el, LV_OPA_60, 0);
    lv_obj_align(el, LV_ALIGN_CENTER, -26, -8);

    lv_obj_t *er = lv_obj_create(sleep_row);
    lv_obj_remove_style_all(er);
    lv_obj_set_size(er, 24, 4);
    lv_obj_set_style_radius(er, 2, 0);
    lv_obj_set_style_bg_color(er, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_bg_opa(er, LV_OPA_60, 0);
    lv_obj_align(er, LV_ALIGN_CENTER, 26, -8);

    lv_obj_t *aod_smile = lv_arc_create(sleep_row);
    lv_obj_remove_style_all(aod_smile);
    lv_obj_set_size(aod_smile, 24, 18);
    lv_arc_set_bg_angles(aod_smile, 20, 160);
    lv_arc_set_angles(aod_smile, 20, 160);
    lv_obj_set_style_arc_color(aod_smile, lv_color_hex(CPET_COL_CYAN), LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(aod_smile, LV_OPA_50, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(aod_smile, 2, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(aod_smile, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(aod_smile, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_remove_style(aod_smile, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(aod_smile, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(aod_smile, LV_ALIGN_CENTER, 0, 6);

    ov->aod_bat = lv_label_create(ov->view_aod);
    lv_obj_set_style_text_font(ov->aod_bat, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(ov->aod_bat, lv_color_hex(CPET_COL_TEXT_MUTED), 0);
    lv_label_set_text(ov->aod_bat, LV_SYMBOL_BATTERY_3 " 86%");
    lv_obj_align(ov->aod_bat, LV_ALIGN_BOTTOM_MID, 0, -40);
}

/* ── 构建 2: LOCK_WALLPAPER（自定义 JPG / 内置极光壁纸锁屏） ── */
static void add_star(lv_obj_t *parent, lv_coord_t x, lv_coord_t y, lv_coord_t sz, lv_opa_t opa)
{
    lv_obj_t *s = lv_obj_create(parent);
    lv_obj_remove_style_all(s);
    lv_obj_set_size(s, sz, sz);
    lv_obj_set_style_radius(s, CPET_RADIUS_PILL, 0);
    lv_obj_set_style_bg_color(s, lv_color_hex(0xF8FAFC), 0);
    lv_obj_set_style_bg_opa(s, opa, 0);
    lv_obj_set_pos(s, x, y);
}

static void build_wallpaper_view(cpet_overlay_lock_t *ov)
{
    ov->view_wall = lv_obj_create(ov->root);
    cpet_ds_make_container(ov->view_wall);
    lv_obj_set_size(ov->view_wall, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(ov->view_wall, lv_color_hex(0x050914), 0);
    lv_obj_set_style_bg_opa(ov->view_wall, LV_OPA_COVER, 0);

    /* 壁纸底图 (138x168 放大 3x 铺满 410x502) */
    ov->wall_img = lv_img_create(ov->view_wall);
    lv_img_set_src(ov->wall_img, cpet_wallpaper_get_dsc(1));
    lv_img_set_pivot(ov->wall_img, 0, 0);
    lv_img_set_zoom(ov->wall_img, 768);
    lv_img_set_antialias(ov->wall_img, true);
    lv_obj_set_pos(ov->wall_img, 0, 0);

    /* 柔和半透明暗角 scrim，提升时钟对比度 */
    lv_obj_t *scrim = lv_obj_create(ov->view_wall);
    lv_obj_remove_style_all(scrim);
    lv_obj_set_size(scrim, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(scrim, lv_color_hex(0x04070E), 0);
    lv_obj_set_style_bg_grad_color(scrim, lv_color_hex(0x080B12), 0);
    lv_obj_set_style_bg_grad_dir(scrim, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(scrim, LV_OPA_30, 0);
    lv_obj_clear_flag(scrim, LV_OBJ_FLAG_SCROLLABLE);

    /* 细腻星光点缀 */
    add_star(ov->view_wall, 310, 66,  4, LV_OPA_80);
    add_star(ov->view_wall, 344, 118, 3, LV_OPA_60);
    add_star(ov->view_wall, 240, 148, 4, LV_OPA_80);
    add_star(ov->view_wall, 324, 276, 3, LV_OPA_70);

    /* 左上角时钟卡（x=56, y=54，避开 R=112 左上大圆角） */
    lv_obj_t *clk_box = lv_obj_create(ov->view_wall);
    cpet_ds_make_container(clk_box);
    lv_obj_set_size(clk_box, 310, 150);
    lv_obj_set_pos(clk_box, 56, 54);

    ov->wall_time = lv_label_create(clk_box);
    lv_obj_set_style_text_font(ov->wall_time, CPET_FONT_NUM_48, 0);
    lv_obj_set_style_text_color(ov->wall_time, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(ov->wall_time, "17:30");
    lv_obj_set_pos(ov->wall_time, 0, 0);

    ov->wall_date = lv_label_create(clk_box);
    lv_obj_set_style_text_font(ov->wall_date, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(ov->wall_date, lv_color_hex(0xE2E8F0), 0);
    lv_label_set_text(ov->wall_date, "12月06日 星期日");
    lv_obj_set_pos(ov->wall_date, 2, 58);

    ov->wall_notif_pill = lv_obj_create(clk_box);
    lv_obj_remove_style_all(ov->wall_notif_pill);
    lv_obj_add_style(ov->wall_notif_pill, &g_cpet_ds.pill, 0);
    lv_obj_set_size(ov->wall_notif_pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(ov->wall_notif_pill, lv_color_hex(CPET_COL_CARD), 0);
    lv_obj_set_style_bg_opa(ov->wall_notif_pill, LV_OPA_80, 0);
    lv_obj_set_style_border_color(ov->wall_notif_pill, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_flex_flow(ov->wall_notif_pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ov->wall_notif_pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(ov->wall_notif_pill, 5, 0);
    lv_obj_clear_flag(ov->wall_notif_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(ov->wall_notif_pill, 0, 96);

    lv_obj_t *notif_ic = lv_label_create(ov->wall_notif_pill);
    lv_obj_set_style_text_font(notif_ic, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(notif_ic, lv_color_hex(CPET_COL_CYAN), 0);
    lv_label_set_text(notif_ic, CPET_ICON_MUSIC);

    ov->wall_notif_lbl = lv_label_create(ov->wall_notif_pill);
    lv_obj_set_style_text_font(ov->wall_notif_lbl, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(ov->wall_notif_lbl, lv_color_hex(CPET_COL_CYAN), 0);
    lv_label_set_text(ov->wall_notif_lbl, "");
    lv_obj_add_flag(ov->wall_notif_pill, LV_OBJ_FLAG_HIDDEN);

    /* 底部上滑解锁胶囊（宽 168px, y=432..474 居中安全） */
    lv_obj_t *btn_unlock = cpet_ds_create_button(
        ov->view_wall, "", 168, 42,
        CPET_COL_GLASS, CPET_COL_TEXT_PRIMARY, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(btn_unlock, CPET_RADIUS_PILL, 0);
    lv_obj_set_style_bg_opa(btn_unlock, LV_OPA_80, 0);
    lv_obj_align(btn_unlock, LV_ALIGN_BOTTOM_MID, 0, -28);
    lv_obj_add_event_cb(btn_unlock, on_wall_unlock_click, LV_EVENT_CLICKED, ov);

    lv_obj_t *unlock_row = lv_obj_create(btn_unlock);
    cpet_ds_make_container(unlock_row);
    lv_obj_set_size(unlock_row, LV_SIZE_CONTENT, 24);
    lv_obj_set_flex_flow(unlock_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(unlock_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(unlock_row, 6, 0);
    lv_obj_clear_flag(unlock_row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(unlock_row);

    lv_obj_t *up_ic = lv_label_create(unlock_row);
    lv_obj_set_style_text_font(up_ic, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(up_ic, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(up_ic, CPET_ICON_CHEVRON_UP);

    lv_obj_t *up_lbl = lv_label_create(unlock_row);
    lv_obj_set_style_text_font(up_lbl, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(up_lbl, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(up_lbl, "上滑解锁");
}

/* ── 构建 3: PIN_ENTRY（顶部圆点 + 3x4 直径 72px 半透明九宫格，x=69..341, y<=444 避开 R=112） ── */
static void build_pin_view(cpet_overlay_lock_t *ov)
{
    ov->view_pin = lv_obj_create(ov->root);
    cpet_ds_make_container(ov->view_pin);
    lv_obj_set_size(ov->view_pin, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(ov->view_pin, lv_color_hex(CPET_COL_BG), 0);
    lv_obj_set_style_bg_opa(ov->view_pin, LV_OPA_COVER, 0);

    ov->pin_title = lv_label_create(ov->view_pin);
    lv_obj_set_style_text_font(ov->pin_title, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(ov->pin_title, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(ov->pin_title, "输入解锁密码");
    lv_obj_align(ov->pin_title, LV_ALIGN_TOP_MID, 0, 32);

    lv_obj_t *dots_row = lv_obj_create(ov->view_pin);
    cpet_ds_make_container(dots_row);
    lv_obj_set_size(dots_row, 220, 26);
    lv_obj_set_flex_flow(dots_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(dots_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(dots_row, 16, 0);
    lv_obj_align(dots_row, LV_ALIGN_TOP_MID, 0, 66);

    for (uint8_t i = 0; i < PIN_MAX_DOTS; i++) {
        lv_obj_t *d = lv_obj_create(dots_row);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, 16, 16);
        lv_obj_set_style_radius(d, CPET_RADIUS_PILL, 0);
        lv_obj_set_style_border_width(d, 2, 0);
        lv_obj_set_style_border_color(d, lv_color_hex(CPET_COL_BORDER), 0);
        lv_obj_set_style_bg_color(d, lv_color_hex(CPET_COL_CYAN), 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_TRANSP, 0);
        ov->pin_dots[i] = d;
    }

    static const char *labels[12] = {
        "1", "2", "3",
        "4", "5", "6",
        "7", "8", "9",
        "取消", "0", CPET_ICON_BACKSPACE
    };
    static const char chars[12] = {
        '1','2','3','4','5','6','7','8','9','C','0','<'
    };

    const lv_coord_t d = 72;
    const lv_coord_t gap_x = 28;
    const lv_coord_t gap_y = 14;
    const lv_coord_t start_x = (CPET_SCREEN_W - (d * 3 + gap_x * 2)) / 2; /* 69 (x=69..341) */
    const lv_coord_t start_y = 114;

    for (int i = 0; i < 12; i++) {
        int row = i / 3;
        int col = i % 3;
        bool is_digit = (chars[i] >= '0' && chars[i] <= '9');

        lv_obj_t *btn = lv_btn_create(ov->view_pin);
        lv_obj_remove_style_all(btn);
        lv_obj_set_size(btn, d, d);
        lv_obj_set_pos(btn, start_x + col * (d + gap_x), start_y + row * (d + gap_y));
        lv_obj_set_style_radius(btn, CPET_RADIUS_PILL, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(CPET_COL_ELEVATED), 0);
        lv_obj_set_style_bg_opa(btn, is_digit ? LV_OPA_80 : LV_OPA_40, 0);
        lv_obj_set_style_border_width(btn, 1, 0);
        lv_obj_set_style_border_color(btn, lv_color_hex(CPET_COL_BORDER), 0);
        lv_obj_set_style_border_opa(btn, is_digit ? LV_OPA_80 : LV_OPA_40, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(CPET_COL_CYAN), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(btn, LV_OPA_40, LV_STATE_PRESSED);

        lv_obj_t *lbl = lv_label_create(btn);
        if (is_digit) {
            lv_obj_set_style_text_font(lbl, CPET_FONT_NUM_28, 0);
            lv_obj_set_style_text_color(lbl, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
        } else {
            lv_obj_set_style_text_font(lbl, (chars[i] == 'C') ? CPET_FONT_16 : CPET_FONT_ICON_20, 0);
            lv_obj_set_style_text_color(lbl, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
        }
        lv_label_set_text(lbl, labels[i]);
        lv_obj_center(lbl);

        s_pin_ctx[i].ov = ov;
        s_pin_ctx[i].ch = chars[i];
        lv_obj_add_event_cb(btn, on_pin_btn_click, LV_EVENT_CLICKED, &s_pin_ctx[i]);
    }
}

/* ── 构建 4: USB_MSC ── */
static void build_usb_msc_view(cpet_overlay_lock_t *ov)
{
    ov->view_msc = lv_obj_create(ov->root);
    cpet_ds_make_container(ov->view_msc);
    lv_obj_set_size(ov->view_msc, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(ov->view_msc, lv_color_hex(CPET_COL_BG), 0);
    lv_obj_set_style_bg_opa(ov->view_msc, LV_OPA_COVER, 0);

    lv_obj_t *ring = lv_obj_create(ov->view_msc);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, 114, 114);
    lv_obj_set_style_radius(ring, CPET_RADIUS_PILL, 0);
    lv_obj_set_style_bg_color(ring, lv_color_hex(CPET_COL_CARD), 0);
    lv_obj_set_style_bg_opa(ring, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ring, 2, 0);
    lv_obj_set_style_border_color(ring, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_shadow_width(ring, 0, 0);
    lv_obj_align(ring, LV_ALIGN_TOP_MID, 0, 68);

    lv_obj_t *usb_ic = lv_label_create(ring);
    lv_obj_set_style_text_font(usb_ic, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(usb_ic, lv_color_hex(CPET_COL_CYAN), 0);
    lv_label_set_text(usb_ic, CPET_ICON_USB);
    lv_obj_center(usb_ic);

    lv_obj_t *title = lv_label_create(ov->view_msc);
    lv_obj_add_style(title, &g_cpet_ds.title_26, 0);
    lv_label_set_text(title, "USB U 盘传输中");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 204);

    ov->msc_sub = lv_label_create(ov->view_msc);
    lv_obj_set_style_text_font(ov->msc_sub, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(ov->msc_sub, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_obj_set_style_text_align(ov->msc_sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(ov->msc_sub, "已将 TF 卡挂载至电脑\n传输数据期间请勿直接拔掉数据线");
    lv_obj_align(ov->msc_sub, LV_ALIGN_TOP_MID, 0, 248);

    lv_obj_t *pill = cpet_ds_create_pill(
        ov->view_msc, LV_SYMBOL_SD_CARD " FAT32 就绪 · 可读写",
        CPET_COL_MINT, CPET_COL_MINT, LV_OPA_20);
    lv_obj_align(pill, LV_ALIGN_TOP_MID, 0, 314);

    lv_obj_t *btn_exit = cpet_ds_create_button(
        ov->view_msc, "安全退出并重启", 260, 52,
        CPET_COL_CORAL, CPET_COL_BG, CPET_FONT_20, NULL);
    lv_obj_set_style_radius(btn_exit, 28, 0);
    lv_obj_align(btn_exit, LV_ALIGN_BOTTOM_MID, 0, -32);
    lv_obj_add_event_cb(btn_exit, on_msc_exit_click, LV_EVENT_CLICKED, ov);
}

cpet_overlay_lock_t *cpet_overlay_lock_create(lv_obj_t *parent, const cpet_ui_callbacks_t *cbs)
{
    cpet_overlay_lock_t *ov = (cpet_overlay_lock_t *)calloc(1, sizeof(*ov));
    ov->cbs = cbs;

    ov->root = lv_obj_create(parent);
    cpet_ds_make_container(ov->root);
    lv_obj_set_size(ov->root, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_add_flag(ov->root, LV_OBJ_FLAG_HIDDEN);

    build_aod_view(ov);
    build_wallpaper_view(ov);
    build_pin_view(ov);
    build_usb_msc_view(ov);

    return ov;
}

void cpet_overlay_lock_update(cpet_overlay_lock_t *ov, const cpet_ui_model_t *m)
{
    if (!ov || !m) return;

    if (m->overlay == CPET_OVERLAY_NONE) {
        lv_obj_add_flag(ov->root, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_clear_flag(ov->root, LV_OBJ_FLAG_HIDDEN);

    lv_obj_add_flag(ov->view_aod, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ov->view_wall, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ov->view_pin, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ov->view_msc, LV_OBJ_FLAG_HIDDEN);

    char buf[96];
    switch (m->overlay) {
        case CPET_OVERLAY_AOD_CLOCK:
            lv_obj_clear_flag(ov->view_aod, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(ov->aod_time, m->time_str[0] ? m->time_str : "17:30");
            lv_label_set_text(ov->aod_date, m->date_str[0] ? m->date_str : "12月06日 星期日");
            snprintf(buf, sizeof(buf), LV_SYMBOL_BATTERY_3 " %u%%", (unsigned)m->battery_pct);
            lv_label_set_text(ov->aod_bat, buf);
            break;

        case CPET_OVERLAY_LOCK_WALLPAPER: {
            lv_obj_clear_flag(ov->view_wall, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(ov->wall_time, m->time_str[0] ? m->time_str : "17:30");
            lv_label_set_text(ov->wall_date, m->date_str[0] ? m->date_str : "12月06日 星期日");
            if (m->lock_notif[0]) {
                lv_label_set_text(ov->wall_notif_lbl, m->lock_notif);
                lv_obj_clear_flag(ov->wall_notif_pill, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(ov->wall_notif_pill, LV_OBJ_FLAG_HIDDEN);
            }
            uint8_t wp_idx = m->wallpaper_dual_set ? m->lock_wallpaper_idx : ((m->wallpaper_idx + 1) % CPET_WALLPAPER_ASSET_COUNT);
            lv_img_set_src(ov->wall_img, cpet_wallpaper_get_dsc(wp_idx));
            lv_img_set_pivot(ov->wall_img, 0, 0);
            break;
        }

        case CPET_OVERLAY_PIN_ENTRY: {
            lv_obj_clear_flag(ov->view_pin, LV_OBJ_FLAG_HIDDEN);
            uint8_t plen = m->pin_length;
            if (plen < 4) plen = 4;
            if (plen > PIN_MAX_DOTS) plen = PIN_MAX_DOTS;
            if (m->pin_setup_step == 1) {
                if (m->pin_error_hint) {
                    lv_label_set_text(ov->pin_title, "两次密码不一致，请重设");
                    lv_obj_set_style_text_color(ov->pin_title, lv_color_hex(CPET_COL_CORAL), 0);
                } else {
                    lv_label_set_text(ov->pin_title, "设置 6 位锁屏密码");
                    lv_obj_set_style_text_color(ov->pin_title, lv_color_hex(CPET_COL_CYAN), 0);
                }
            } else if (m->pin_setup_step == 2) {
                lv_label_set_text(ov->pin_title, "再次确认 6 位密码");
                lv_obj_set_style_text_color(ov->pin_title, lv_color_hex(CPET_COL_MINT), 0);
            } else if (m->pin_error_hint) {
                lv_label_set_text(ov->pin_title, "密码错误，请重试");
                lv_obj_set_style_text_color(ov->pin_title, lv_color_hex(CPET_COL_CORAL), 0);
            } else {
                lv_label_set_text(ov->pin_title, "输入解锁密码");
                lv_obj_set_style_text_color(ov->pin_title, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
            }
            for (uint8_t i = 0; i < PIN_MAX_DOTS; i++) {
                if (i >= plen) {
                    lv_obj_add_flag(ov->pin_dots[i], LV_OBJ_FLAG_HIDDEN);
                    continue;
                }
                lv_obj_clear_flag(ov->pin_dots[i], LV_OBJ_FLAG_HIDDEN);
                bool filled = (i < m->pin_entered_digits);
                lv_obj_set_style_bg_opa(ov->pin_dots[i], filled ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
                lv_obj_set_style_border_color(ov->pin_dots[i],
                    lv_color_hex(filled ? CPET_COL_CYAN : CPET_COL_BORDER), 0);
            }
            break;
        }

        case CPET_OVERLAY_USB_MSC: {
            lv_obj_clear_flag(ov->view_msc, LV_OBJ_FLAG_HIDDEN);
            const uint32_t cap_mb = (m->tf_total_mb > 0) ? m->tf_total_mb : m->tf_free_mb;
            if (m->tf_mounted && cap_mb > 0) {
                snprintf(buf, sizeof(buf),
                         "已将 TF 卡 (%u MB) 挂载至电脑\n传输数据期间请勿直接拔掉数据线",
                         (unsigned)cap_mb);
            } else {
                snprintf(buf, sizeof(buf),
                         "已将 TF 卡挂载至电脑\n传输数据期间请勿直接拔掉数据线");
            }
            lv_label_set_text(ov->msc_sub, buf);
            break;
        }

        default:
            break;
    }
}
