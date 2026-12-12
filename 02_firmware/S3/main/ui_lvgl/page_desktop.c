/**
 * @file page_desktop.c
 * @brief 主屏 2：2列大卡片应用桌面（自定义壁纸底图 + Scrim 暗角蒙版 + 长按 AI 二次编辑/回滚/删除菜单）
 */
#include "ui_pages.h"
#include "ui_theme_ds.h"
#include "cpet_wallpapers.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

#define DESKTOP_SYSTEM_CARDS 8
#define DESKTOP_MAX_CARDS    (DESKTOP_SYSTEM_CARDS + CPET_AI_MAX_SKILLS)
#define DESKTOP_SKILL_OFFSET 2
#define DESKTOP_WP_BYTES     ((size_t)CPET_SCREEN_W * (size_t)CPET_SCREEN_H * 2u)

/* 预烘焙 410x502 RGB565 不透明桌面底图（3x 双线性放大 + 垂直暗角 Scrim 一次合成到 PSRAM） */
static uint16_t     *s_baked_wp_buf = NULL;
static lv_img_dsc_t  s_baked_wp_dsc;
static int16_t       s_baked_wp_idx = -1;

static const lv_img_dsc_t *desktop_get_baked_wallpaper(uint8_t wp_idx)
{
    const lv_img_dsc_t *src = cpet_wallpaper_get_dsc(wp_idx);
    if (!src || !src->data || src->header.w == 0 || src->header.h == 0) {
        return src;
    }

    if (!s_baked_wp_buf) {
#ifdef ESP_PLATFORM
        s_baked_wp_buf = (uint16_t *)heap_caps_malloc(DESKTOP_WP_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
        s_baked_wp_buf = (uint16_t *)malloc(DESKTOP_WP_BYTES);
#endif
        if (!s_baked_wp_buf) {
            return NULL;
        }
        memset(&s_baked_wp_dsc, 0, sizeof(s_baked_wp_dsc));
        s_baked_wp_dsc.header.cf     = LV_IMG_CF_TRUE_COLOR;
        s_baked_wp_dsc.header.always_zero = 0;
        s_baked_wp_dsc.header.w      = CPET_SCREEN_W;
        s_baked_wp_dsc.header.h      = CPET_SCREEN_H;
        s_baked_wp_dsc.data_size     = (uint32_t)DESKTOP_WP_BYTES;
        s_baked_wp_dsc.data          = (const uint8_t *)s_baked_wp_buf;
    }

    if (s_baked_wp_idx == (int16_t)wp_idx) {
        return &s_baked_wp_dsc;
    }

    const uint16_t *sp = (const uint16_t *)src->data;
    const uint16_t  sw = src->header.w;
    const uint16_t  sh = src->header.h;
    const uint32_t  inv_a = 255u - (uint32_t)LV_OPA_40; /* 153 */
    const uint32_t  sc_a  = (uint32_t)LV_OPA_40;        /* 102 */

    for (uint16_t dy = 0; dy < CPET_SCREEN_H; ++dy) {
        const uint32_t sy_fp = ((uint32_t)dy * 256u) / 3u;
        uint16_t sy0 = (uint16_t)(sy_fp >> 8);
        if (sy0 >= sh) sy0 = (uint16_t)(sh - 1u);
        const uint16_t sy1 = (sy0 + 1u < sh) ? (uint16_t)(sy0 + 1u) : sy0;
        const uint32_t fy  = sy_fp & 0xFFu;
        const uint32_t iy  = 256u - fy;

        /* 垂直 Scrim 渐变 0x050810 -> 0x080B12 (LV_OPA_40) */
        const uint32_t sr = 5u + (3u * (uint32_t)dy) / (uint32_t)(CPET_SCREEN_H - 1u);
        const uint32_t sg = 8u + (3u * (uint32_t)dy) / (uint32_t)(CPET_SCREEN_H - 1u);
        const uint32_t sb = 16u + (2u * (uint32_t)dy) / (uint32_t)(CPET_SCREEN_H - 1u);

        const uint16_t *row0 = sp + (size_t)sy0 * sw;
        const uint16_t *row1 = sp + (size_t)sy1 * sw;
        uint16_t *dst_row = s_baked_wp_buf + (size_t)dy * CPET_SCREEN_W;

        for (uint16_t dx = 0; dx < CPET_SCREEN_W; ++dx) {
            const uint32_t sx_fp = ((uint32_t)dx * 256u) / 3u;
            uint16_t sx0 = (uint16_t)(sx_fp >> 8);
            if (sx0 >= sw) sx0 = (uint16_t)(sw - 1u);
            const uint16_t sx1 = (sx0 + 1u < sw) ? (uint16_t)(sx0 + 1u) : sx0;
            const uint32_t fx  = sx_fp & 0xFFu;
            const uint32_t ix  = 256u - fx;

            const uint16_t c00 = row0[sx0];
            const uint16_t c10 = row0[sx1];
            const uint16_t c01 = row1[sx0];
            const uint16_t c11 = row1[sx1];

            const uint32_t w00 = ix * iy;
            const uint32_t w10 = fx * iy;
            const uint32_t w01 = ix * fy;
            const uint32_t w11 = fx * fy;

            uint32_t r = ((((c00 >> 11) & 0x1Fu) * 255u / 31u) * w00 +
                          (((c10 >> 11) & 0x1Fu) * 255u / 31u) * w10 +
                          (((c01 >> 11) & 0x1Fu) * 255u / 31u) * w01 +
                          (((c11 >> 11) & 0x1Fu) * 255u / 31u) * w11) >> 16;
            uint32_t g = ((((c00 >> 5) & 0x3Fu) * 255u / 63u) * w00 +
                          (((c10 >> 5) & 0x3Fu) * 255u / 63u) * w10 +
                          (((c01 >> 5) & 0x3Fu) * 255u / 63u) * w01 +
                          (((c11 >> 5) & 0x3Fu) * 255u / 63u) * w11) >> 16;
            uint32_t b = (((c00 & 0x1Fu) * 255u / 31u) * w00 +
                          ((c10 & 0x1Fu) * 255u / 31u) * w10 +
                          ((c01 & 0x1Fu) * 255u / 31u) * w01 +
                          ((c11 & 0x1Fu) * 255u / 31u) * w11) >> 16;

            r = (r * inv_a + sr * sc_a + 127u) / 255u;
            g = (g * inv_a + sg * sc_a + 127u) / 255u;
            b = (b * inv_a + sb * sc_a + 127u) / 255u;

            dst_row[dx] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
        }
    }

    s_baked_wp_idx = (int16_t)wp_idx;
    return &s_baked_wp_dsc;
}

typedef enum {
    CARD_ACT_IDE = 0,
    CARD_ACT_MUSIC,
    CARD_ACT_AI_APP,
    CARD_ACT_WALLPAPER,
    CARD_ACT_SETTINGS,
    CARD_ACT_PET_SPACE,
    CARD_ACT_STATUS,
    CARD_ACT_USB_MSC,
    CARD_ACT_RADAR,
} desktop_card_act_t;

struct cpet_page_desktop {
    lv_obj_t *root;
    lv_obj_t *wp_img;
    cpet_status_bar_t status_bar;
    cpet_page_dots_t  dots;

    lv_obj_t *grid;
    lv_obj_t *cards[DESKTOP_MAX_CARDS];
    lv_obj_t *card_badges[DESKTOP_MAX_CARDS];
    lv_obj_t *card_icons[DESKTOP_MAX_CARDS];
    lv_obj_t *card_ai_tags[DESKTOP_MAX_CARDS];
    lv_obj_t *card_titles[DESKTOP_MAX_CARDS];
    lv_obj_t *card_subs[DESKTOP_MAX_CARDS];

    /* 长按 AI 卡片磨砂操作菜单 Overlay */
    lv_obj_t *lp_overlay;
    lv_obj_t *lp_badge;
    lv_obj_t *lp_icon;
    lv_obj_t *lp_title;
    lv_obj_t *lp_sub_rollback;
    uint8_t   lp_skill_idx;
    bool      local_lp_open;
    uint8_t   skill_vers[CPET_AI_MAX_SKILLS];

    const cpet_ui_callbacks_t *cbs;
    cpet_nav_cb_t on_nav;
    void         *nav_ud;
};

typedef struct {
    cpet_page_desktop_t *page;
    uint8_t              card_idx;
    desktop_card_act_t   act;
    uint8_t              skill_idx;
    bool                 is_ai;
} desktop_card_ctx_t;

static desktop_card_ctx_t s_card_ctx[DESKTOP_MAX_CARDS];

static void open_longpress_menu(cpet_page_desktop_t *p, uint8_t skill_idx, const char *app_name, uint8_t ver)
{
    if (!p) return;
    p->lp_skill_idx = skill_idx;
    p->local_lp_open = true;

    char tbuf[48];
    snprintf(tbuf, sizeof(tbuf), "%s · v%u", (app_name && app_name[0]) ? app_name : "微技能", (unsigned)(ver ? ver : 1));
    lv_label_set_text(p->lp_title, tbuf);
    lv_label_set_text(p->lp_icon, CPET_ICON_SPARKLES);

    uint8_t prev_v = (ver > 1) ? (uint8_t)(ver - 1) : 1;
    char rbuf[40];
    snprintf(rbuf, sizeof(rbuf), "恢复上一版本 v%u", (unsigned)prev_v);
    lv_label_set_text(p->lp_sub_rollback, rbuf);

    lv_obj_clear_flag(p->lp_overlay, LV_OBJ_FLAG_HIDDEN);
}

static void on_card_event(lv_event_t *e)
{
    desktop_card_ctx_t *ctx = (desktop_card_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->page) return;
    cpet_page_desktop_t *p = ctx->page;
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_LONG_PRESSED && ctx->is_ai) {
        const char *nm = lv_label_get_text(p->card_titles[ctx->card_idx]);
        uint8_t ver = (ctx->skill_idx < CPET_AI_MAX_SKILLS && p->skill_vers[ctx->skill_idx])
                          ? p->skill_vers[ctx->skill_idx] : 1u;
        open_longpress_menu(p, ctx->skill_idx, nm, ver);
        return;
    }

    if (code == LV_EVENT_CLICKED) {
        if (p->local_lp_open) return;
        switch (ctx->act) {
            case CARD_ACT_IDE:
                if (p->on_nav) p->on_nav(CPET_OS_VIEW_IDE_SESSIONS, 0, p->nav_ud);
                break;
            case CARD_ACT_MUSIC:
                if (p->on_nav) p->on_nav(CPET_OS_VIEW_MUSIC, 0, p->nav_ud);
                break;
            case CARD_ACT_AI_APP:
                if (p->on_nav) p->on_nav(CPET_OS_VIEW_IDE_DEBUG, (int8_t)ctx->skill_idx, p->nav_ud);
                break;
            case CARD_ACT_WALLPAPER:
                if (p->on_nav) p->on_nav(CPET_OS_VIEW_WALLPAPER, 0, p->nav_ud);
                break;
            case CARD_ACT_SETTINGS:
                if (p->on_nav) p->on_nav(CPET_OS_VIEW_SETTINGS, 0, p->nav_ud);
                break;
            case CARD_ACT_PET_SPACE:
                if (p->on_nav) p->on_nav(CPET_OS_VIEW_PET_SPACE, 0, p->nav_ud);
                break;
            case CARD_ACT_STATUS:
                if (p->on_nav) p->on_nav(CPET_OS_VIEW_STATUS, 0, p->nav_ud);
                break;
            case CARD_ACT_USB_MSC:
                if (p->cbs && p->cbs->on_setting_enter_usb_msc) {
                    p->cbs->on_setting_enter_usb_msc(p->cbs->user_data);
                }
                break;
            case CARD_ACT_RADAR:
                if (p->on_nav) p->on_nav(CPET_OS_VIEW_RADAR, 0, p->nav_ud);
                break;
        }
    }
}

static void on_lp_cancel_click(lv_event_t *e)
{
    cpet_page_desktop_t *p = (cpet_page_desktop_t *)lv_event_get_user_data(e);
    if (!p) return;
    p->local_lp_open = false;
    lv_obj_add_flag(p->lp_overlay, LV_OBJ_FLAG_HIDDEN);
}

static void on_lp_edit_click(lv_event_t *e)
{
    cpet_page_desktop_t *p = (cpet_page_desktop_t *)lv_event_get_user_data(e);
    if (!p) return;
    p->local_lp_open = false;
    lv_obj_add_flag(p->lp_overlay, LV_OBJ_FLAG_HIDDEN);
    if (p->cbs && p->cbs->on_app_longpress_edit) {
        p->cbs->on_app_longpress_edit(p->lp_skill_idx, p->cbs->user_data);
    }
    if (p->on_nav) {
        p->on_nav(CPET_OS_VIEW_IDE_DEBUG, (int8_t)p->lp_skill_idx, p->nav_ud);
    }
}

static void on_lp_rollback_click(lv_event_t *e)
{
    cpet_page_desktop_t *p = (cpet_page_desktop_t *)lv_event_get_user_data(e);
    if (!p) return;
    p->local_lp_open = false;
    lv_obj_add_flag(p->lp_overlay, LV_OBJ_FLAG_HIDDEN);
    if (p->cbs && p->cbs->on_app_longpress_rollback) {
        p->cbs->on_app_longpress_rollback(p->lp_skill_idx, p->cbs->user_data);
    }
}

static void on_lp_delete_click(lv_event_t *e)
{
    cpet_page_desktop_t *p = (cpet_page_desktop_t *)lv_event_get_user_data(e);
    if (!p) return;
    p->local_lp_open = false;
    lv_obj_add_flag(p->lp_overlay, LV_OBJ_FLAG_HIDDEN);
    if (p->cbs && p->cbs->on_app_longpress_delete) {
        p->cbs->on_app_longpress_delete(p->lp_skill_idx, p->cbs->user_data);
    }
}

static lv_obj_t *create_lp_action_btn(lv_obj_t *parent, const char *icon_sym,
                                      const char *title, const char *sub,
                                      uint32_t bg_hex, uint32_t border_hex,
                                      uint32_t title_col, uint32_t sub_col,
                                      lv_event_cb_t cb, void *ud,
                                      lv_obj_t **out_sub)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, 290, 62);
    lv_obj_set_style_radius(btn, 16, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(border_hex), 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_70, 0);
    lv_obj_set_style_pad_left(btn, 14, 0);
    lv_obj_set_style_pad_right(btn, 14, 0);
    lv_obj_set_style_bg_color(btn, lv_color_darken(lv_color_hex(bg_hex), LV_OPA_20), LV_STATE_PRESSED);

    lv_obj_t *ic = lv_label_create(btn);
    lv_obj_set_style_text_font(ic, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(ic, lv_color_hex(title_col), 0);
    lv_label_set_text(ic, icon_sym);
    lv_obj_align(ic, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *t = lv_label_create(btn);
    lv_obj_set_style_text_font(t, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(title_col), 0);
    lv_label_set_text(t, title);
    lv_obj_set_pos(t, 30, 8);

    lv_obj_t *s = lv_label_create(btn);
    lv_obj_set_style_text_font(s, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(s, lv_color_hex(sub_col), 0);
    lv_label_set_text(s, sub);
    lv_obj_set_pos(s, 30, 34);
    if (out_sub) *out_sub = s;

    if (cb) lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);
    return btn;
}

static void build_longpress_overlay(cpet_page_desktop_t *p)
{
    p->lp_overlay = lv_obj_create(p->root);
    lv_obj_remove_style_all(p->lp_overlay);
    lv_obj_set_size(p->lp_overlay, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_pos(p->lp_overlay, 0, 0);
    lv_obj_set_style_bg_color(p->lp_overlay, lv_color_hex(0x04070D), 0);
    lv_obj_set_style_bg_opa(p->lp_overlay, LV_OPA_80, 0);
    lv_obj_clear_flag(p->lp_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p->lp_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(p->lp_overlay, on_lp_cancel_click, LV_EVENT_CLICKED, p);

    /* 居中磨砂菜单卡片 (324x346, x=43..367, y=78..424 安全避让 R=112) */
    lv_obj_t *modal = lv_obj_create(p->lp_overlay);
    lv_obj_remove_style_all(modal);
    lv_obj_set_size(modal, 324, 346);
    lv_obj_center(modal);
    lv_obj_set_style_radius(modal, 26, 0);
    lv_obj_set_style_bg_color(modal, lv_color_hex(CPET_COL_CARD), 0);
    lv_obj_set_style_bg_opa(modal, LV_OPA_90, 0);
    lv_obj_set_style_border_width(modal, 1, 0);
    lv_obj_set_style_border_color(modal, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_border_opa(modal, LV_OPA_50, 0);
    lv_obj_set_style_shadow_width(modal, 0, 0);
    lv_obj_set_style_pad_all(modal, 16, 0);
    lv_obj_set_flex_flow(modal, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(modal, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(modal, 10, 0);
    lv_obj_clear_flag(modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(modal, LV_OBJ_FLAG_CLICKABLE);

    /* 顶部应用标题行 */
    lv_obj_t *hdr = lv_obj_create(modal);
    cpet_ds_make_container(hdr);
    lv_obj_set_size(hdr, 290, 38);

    p->lp_badge = lv_obj_create(hdr);
    lv_obj_remove_style_all(p->lp_badge);
    lv_obj_set_size(p->lp_badge, 36, 36);
    lv_obj_set_style_radius(p->lp_badge, 12, 0);
    lv_obj_set_style_bg_color(p->lp_badge, lv_color_hex(CPET_COL_CORAL), 0);
    lv_obj_set_style_bg_opa(p->lp_badge, LV_OPA_20, 0);
    lv_obj_set_style_border_width(p->lp_badge, 1, 0);
    lv_obj_set_style_border_color(p->lp_badge, lv_color_hex(CPET_COL_CORAL), 0);
    lv_obj_set_style_border_opa(p->lp_badge, LV_OPA_50, 0);
    lv_obj_align(p->lp_badge, LV_ALIGN_LEFT_MID, 0, 0);

    p->lp_icon = lv_label_create(p->lp_badge);
    lv_obj_set_style_text_font(p->lp_icon, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(p->lp_icon, lv_color_hex(CPET_COL_CORAL), 0);
    lv_label_set_text(p->lp_icon, CPET_ICON_TIMER);
    lv_obj_center(p->lp_icon);

    p->lp_title = lv_label_create(hdr);
    lv_obj_set_style_text_font(p->lp_title, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(p->lp_title, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_text(p->lp_title, "微技能 · v1");
    lv_obj_align(p->lp_title, LV_ALIGN_LEFT_MID, 46, 0);

    lv_obj_t *ai_pill = cpet_ds_create_pill(hdr, "AI", CPET_COL_PURPLE, CPET_COL_PURPLE, LV_OPA_20);
    lv_obj_align(ai_pill, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 3 个大号圆角操作项 */
    create_lp_action_btn(
        modal, CPET_ICON_EDIT, "二次编辑", "进入 VibeCoding 会话继续调试",
        CPET_COL_CYAN_DARK, CPET_COL_CYAN, CPET_COL_TEXT_PRIMARY, CPET_COL_CYAN,
        on_lp_edit_click, p, NULL);

    create_lp_action_btn(
        modal, CPET_ICON_UNDO, "版本回滚", "恢复上一版本 v1",
        CPET_COL_ELEVATED, CPET_COL_BORDER, CPET_COL_TEXT_PRIMARY, CPET_COL_TEXT_SECOND,
        on_lp_rollback_click, p, &p->lp_sub_rollback);

    create_lp_action_btn(
        modal, CPET_ICON_TRASH, "删除应用", "从桌面移除",
        0x2B121C, CPET_COL_CORAL, CPET_COL_CORAL, 0xFDA4AF,
        on_lp_delete_click, p, NULL);

    /* 底部取消按钮 */
    lv_obj_t *btn_cancel = cpet_ds_create_button(
        modal, "取消", 290, 42,
        CPET_COL_ELEVATED, CPET_COL_TEXT_SECOND, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(btn_cancel, 21, 0);
    lv_obj_add_event_cb(btn_cancel, on_lp_cancel_click, LV_EVENT_CLICKED, p);

    lv_obj_add_flag(p->lp_overlay, LV_OBJ_FLAG_HIDDEN);
}

typedef struct {
    const char        *name;
    const char        *sub;
    const char        *icon;
    uint32_t           col;
    bool               is_ai;
    desktop_card_act_t act;
    uint8_t            skill_idx;
} desktop_card_spec_t;

static const desktop_card_spec_t s_def_cards[DESKTOP_MAX_CARDS] = {
    { "AI 试验工坊", "0个技能 · 点击新建", CPET_ICON_SPARKLES, CPET_COL_CYAN,   false, CARD_ACT_IDE,       0 },
    { "蓝牙音乐",    "暂无曲目 · 蓝牙待机", CPET_ICON_MUSIC,    CPET_COL_PURPLE, false, CARD_ACT_MUSIC,     0 },
    { "",            "",                   CPET_ICON_SPARKLES, CPET_COL_MINT,   true,  CARD_ACT_AI_APP,    0 },
    { "",            "",                   CPET_ICON_SPARKLES, CPET_COL_CYAN,   true,  CARD_ACT_AI_APP,    1 },
    { "",            "",                   CPET_ICON_SPARKLES, CPET_COL_AMBER,  true,  CARD_ACT_AI_APP,    2 },
    { "",            "",                   CPET_ICON_SPARKLES, CPET_COL_PURPLE, true,  CARD_ACT_AI_APP,    3 },
    { "",            "",                   CPET_ICON_SPARKLES, CPET_COL_CORAL,  true,  CARD_ACT_AI_APP,    4 },
    { "",            "",                   CPET_ICON_SPARKLES, CPET_COL_MINT,   true,  CARD_ACT_AI_APP,    5 },
    { "壁纸库",      "自定义JPG",           CPET_ICON_IMAGE,    CPET_COL_AMBER,  false, CARD_ACT_WALLPAPER, 0 },
    { "系统设置",    "亮度 · 安全",         CPET_ICON_SETTINGS, 0x60A5FA,        false, CARD_ACT_SETTINGS,  0 },
    { "宠物空间",    "心情愉悦",            CPET_ICON_CAT,      CPET_COL_CYAN,   false, CARD_ACT_PET_SPACE, 0 },
    { "设备状态",    "TF 0MB",             CPET_ICON_CPU,      CPET_COL_MINT,   false, CARD_ACT_STATUS,    0 },
    { "U盘模式",     "挂载 TF 传文件",      CPET_ICON_USB,      CPET_COL_AMBER,  false, CARD_ACT_USB_MSC,   0 },
    { "找朋友",      "模糊共享 / 0好友",    CPET_ICON_WIFI,     CPET_COL_CYAN,   false, CARD_ACT_RADAR,     0 },
};

cpet_page_desktop_t *cpet_page_desktop_create(lv_obj_t *parent,
                                              const cpet_ui_callbacks_t *cbs,
                                              cpet_nav_cb_t on_nav,
                                              void *nav_ud)
{
    cpet_page_desktop_t *p = (cpet_page_desktop_t *)calloc(1, sizeof(*p));
    p->cbs = cbs;
    p->on_nav = on_nav;
    p->nav_ud = nav_ud;

    p->root = lv_obj_create(parent);
    cpet_ds_make_container(p->root);
    lv_obj_set_size(p->root, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(p->root, lv_color_hex(CPET_COL_BG), 0);
    lv_obj_set_style_bg_opa(p->root, LV_OPA_COVER, 0);

    /* 1. 底层预烘焙壁纸底图 (410x502 RGB565 1:1 零缩放，已合入 Scrim 暗角，无需二次蒙版混叠) */
    p->wp_img = lv_img_create(p->root);
    const lv_img_dsc_t *baked0 = desktop_get_baked_wallpaper(0);
    if (baked0) {
        lv_img_set_src(p->wp_img, baked0);
        lv_img_set_zoom(p->wp_img, 256);
        lv_img_set_antialias(p->wp_img, false);
    } else {
        lv_img_set_src(p->wp_img, cpet_wallpaper_get_dsc(0));
        lv_img_set_pivot(p->wp_img, 0, 0);
        lv_img_set_zoom(p->wp_img, 768);
        lv_img_set_antialias(p->wp_img, true);
    }
    lv_obj_set_pos(p->wp_img, 0, 0);

    /* 3. 顶部安全区状态栏 + 分页指示点（第2页高亮） */
    cpet_ds_create_status_bar(p->root, &p->status_bar);
    cpet_ds_create_inline_dots(p->status_bar.root, 2, 1, &p->dots);
    lv_obj_align(p->dots.root, LV_ALIGN_LEFT_MID, 54, 0);

    /* 4. 中部 2 列 × 3 行磨砂大卡片网格 (x=30..380, y=58..398，精准显示 6 张卡片，可下滚更多) */
    p->grid = lv_obj_create(p->root);
    lv_obj_remove_style_all(p->grid);
    lv_obj_set_size(p->grid, 350, 340);
    lv_obj_set_pos(p->grid, 30, 58);
    lv_obj_set_style_bg_opa(p->grid, LV_OPA_TRANSP, 0);
    lv_obj_set_scroll_dir(p->grid, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p->grid, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(p->grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(p->grid, 14, 0);
    lv_obj_set_style_pad_row(p->grid, 12, 0);
    lv_obj_set_style_pad_bottom(p->grid, 16, 0);

    for (uint8_t i = 0; i < DESKTOP_MAX_CARDS; i++) {
        const desktop_card_spec_t *sp = &s_def_cards[i];
        lv_obj_t *card = cpet_ds_create_glass_card(p->grid, 168, 104, LV_OPA_COVER);
        lv_obj_set_style_bg_color(card, lv_color_hex(CPET_COL_CARD), 0);
        lv_obj_set_style_radius(card, 20, 0);
        lv_obj_set_style_pad_all(card, 12, 0);
        lv_obj_set_style_border_color(card, lv_color_hex(CPET_COL_BORDER), 0);
        lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);

        /* 左上图标徽章 */
        lv_obj_t *badge = lv_obj_create(card);
        lv_obj_remove_style_all(badge);
        lv_obj_set_size(badge, 36, 36);
        lv_obj_set_style_radius(badge, 11, 0);
        lv_obj_set_style_bg_color(badge, lv_color_hex(sp->col), 0);
        lv_obj_set_style_bg_opa(badge, LV_OPA_20, 0);
        lv_obj_set_style_border_width(badge, 1, 0);
        lv_obj_set_style_border_color(badge, lv_color_hex(sp->col), 0);
        lv_obj_set_style_border_opa(badge, LV_OPA_50, 0);
        lv_obj_set_pos(badge, 0, 0);

        lv_obj_t *ic = lv_label_create(badge);
        lv_obj_set_style_text_font(ic, CPET_FONT_ICON_20, 0);
        lv_obj_set_style_text_color(ic, lv_color_hex(sp->col), 0);
        lv_label_set_text(ic, sp->icon);
        lv_obj_center(ic);

        /* 右上角 AI 标签 */
        lv_obj_t *ai_tag = lv_obj_create(card);
        lv_obj_remove_style_all(ai_tag);
        lv_obj_set_size(ai_tag, 32, 20);
        lv_obj_set_style_radius(ai_tag, 10, 0);
        lv_obj_set_style_bg_color(ai_tag, lv_color_hex(CPET_COL_PURPLE), 0);
        lv_obj_set_style_bg_opa(ai_tag, LV_OPA_20, 0);
        lv_obj_set_style_border_width(ai_tag, 1, 0);
        lv_obj_set_style_border_color(ai_tag, lv_color_hex(CPET_COL_PURPLE), 0);
        lv_obj_set_style_border_opa(ai_tag, LV_OPA_60, 0);
        lv_obj_align(ai_tag, LV_ALIGN_TOP_RIGHT, 0, 0);

        lv_obj_t *ai_lbl = lv_label_create(ai_tag);
        lv_obj_set_style_text_font(ai_lbl, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(ai_lbl, lv_color_hex(CPET_COL_PURPLE), 0);
        lv_label_set_text(ai_lbl, "AI");
        lv_obj_center(ai_lbl);
        if (!sp->is_ai) lv_obj_add_flag(ai_tag, LV_OBJ_FLAG_HIDDEN);

        /* 应用大标题 */
        lv_obj_t *title = lv_label_create(card);
        lv_obj_set_style_text_font(title, CPET_FONT_20, 0);
        lv_obj_set_style_text_color(title, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
        lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
        lv_obj_set_width(title, 142);
        lv_label_set_text(title, sp->name);
        lv_obj_set_pos(title, 0, 42);

        /* 状态副标题 */
        lv_obj_t *sub = lv_label_create(card);
        lv_obj_set_style_text_font(sub, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(sub, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
        lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
        lv_obj_set_width(sub, 142);
        lv_label_set_text(sub, sp->sub);
        lv_obj_set_pos(sub, 0, 66);

        s_card_ctx[i].page = p;
        s_card_ctx[i].card_idx = i;
        s_card_ctx[i].act = sp->act;
        s_card_ctx[i].skill_idx = sp->skill_idx;
        s_card_ctx[i].is_ai = sp->is_ai;
        lv_obj_add_event_cb(card, on_card_event, LV_EVENT_CLICKED, &s_card_ctx[i]);
        lv_obj_add_event_cb(card, on_card_event, LV_EVENT_LONG_PRESSED, &s_card_ctx[i]);

        p->cards[i] = card;
        p->card_badges[i] = badge;
        p->card_icons[i] = ic;
        p->card_ai_tags[i] = ai_tag;
        p->card_titles[i] = title;
        p->card_subs[i] = sub;
        if (sp->is_ai) {
            lv_obj_add_flag(card, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* 5. 底部轻提示 (y=448, 居中小圆角安全区) */
    lv_obj_t *hint = lv_label_create(p->root);
    lv_obj_set_style_text_font(hint, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_obj_set_style_text_opa(hint, LV_OPA_80, 0);
    lv_label_set_text(hint, "上滑更多 · 长按 AI 卡片可编辑");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -24);

    /* 6. 长按操作菜单浮层 */
    build_longpress_overlay(p);

    return p;
}

void cpet_page_desktop_update(cpet_page_desktop_t *page, const cpet_ui_model_t *m)
{
    if (!page || !m) return;

    cpet_ds_update_status_bar(&page->status_bar, m);

    /* 桌面预烘焙壁纸：仅在壁纸 ID 变化时重新双线性放大 + 暗角合成到 PSRAM */
    uint8_t wp_idx = m->wallpaper_dual_set ? m->desktop_wallpaper_idx : m->wallpaper_idx;
    if ((int16_t)wp_idx != s_baked_wp_idx) {
        const lv_img_dsc_t *baked = desktop_get_baked_wallpaper(wp_idx);
        if (baked) {
            lv_img_set_src(page->wp_img, baked);
            lv_img_set_zoom(page->wp_img, 256);
            lv_img_set_antialias(page->wp_img, false);
        } else {
            lv_img_set_src(page->wp_img, cpet_wallpaper_get_dsc(wp_idx));
            lv_img_set_pivot(page->wp_img, 0, 0);
            lv_img_set_zoom(page->wp_img, 768);
            lv_img_set_antialias(page->wp_img, true);
        }
        lv_obj_invalidate(page->wp_img);
    }

    /* 动态刷新卡片标题与副标题 */
    char buf[96];
    const uint8_t real_skill_cnt = m->skill_count;
    if (real_skill_cnt == 0) {
        snprintf(buf, sizeof(buf), "0个技能 · 点击新建");
    } else {
        snprintf(buf, sizeof(buf), "%u个已安装微技能", (unsigned)real_skill_cnt);
    }
    lv_label_set_text(page->card_subs[0], buf);

    if (m->music_track_count > 0 && m->music_track_idx < m->music_track_count) {
        const char *full = m->tracks[m->music_track_idx].title;
        char short_t[20];
        snprintf(short_t, sizeof(short_t), "%s", full);
        /* 截断括号以保持 168px 卡片副标题精致单行 */
        char *par = strchr(short_t, ' ');
        if (par && (par - short_t) >= 4) *par = '\0';
        snprintf(buf, sizeof(buf), "%s · %s", short_t, m->bt_connected ? "已连耳机" : "本地");
        lv_label_set_text(page->card_subs[1], buf);
    } else {
        lv_label_set_text(page->card_subs[1], "暂无曲目 · 蓝牙待机");
    }

    for (uint8_t k = 0; k < CPET_AI_MAX_SKILLS; k++) {
        lv_obj_t *card = page->cards[DESKTOP_SKILL_OFFSET + k];
        if (k < real_skill_cnt && m->skills[k].name[0]) {
            lv_obj_clear_flag(card, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(page->card_titles[DESKTOP_SKILL_OFFSET + k], m->skills[k].name);
            uint8_t v = (k < m->ide_session_count && m->ide_sessions[k].version) ? m->ide_sessions[k].version : 1u;
            page->skill_vers[k] = v;
            const char *sum = (k < m->ide_session_count && m->ide_sessions[k].summary[0])
                                  ? m->ide_sessions[k].summary
                                  : (m->skills[k].summary[0] ? m->skills[k].summary : "轻触打开工坊");
            snprintf(buf, sizeof(buf), "%s%s", m->skills[k].running ? "运行中 · " : "", sum);
            lv_label_set_text(page->card_subs[DESKTOP_SKILL_OFFSET + k], buf);
        } else {
            page->skill_vers[k] = 0;
            lv_obj_add_flag(card, LV_OBJ_FLAG_HIDDEN);
        }
    }

    lv_label_set_text(page->card_subs[DESKTOP_SKILL_OFFSET + CPET_AI_MAX_SKILLS],
                      wp_idx < 2 ? "自定义JPG" : cpet_wallpaper_get_title(wp_idx));

    snprintf(buf, sizeof(buf), "%s · %u%%",
             m->mood_label[0] ? m->mood_label : "心情愉悦",
             (unsigned)m->battery_pct);
    lv_label_set_text(page->card_subs[DESKTOP_SKILL_OFFSET + CPET_AI_MAX_SKILLS + 2], buf);

    snprintf(buf, sizeof(buf), "TF %uMB · %u%%",
             (unsigned)(m->tf_mounted ? m->tf_free_mb : 0),
             (unsigned)m->battery_pct);
    lv_label_set_text(page->card_subs[DESKTOP_SKILL_OFFSET + CPET_AI_MAX_SKILLS + 3], buf);

    const char *rad_priv = (m->radar.privacy_mode == 3) ? "精确"
                         : (m->radar.privacy_mode == 2) ? "模糊"
                         : (m->radar.privacy_mode == 1) ? "隐身" : "关闭";
    uint8_t rad_online = 0;
    for (uint8_t ri = 0; ri < m->radar.peer_count && ri < CPET_RADAR_MAX_PEERS; ri++) {
        if (m->radar.peers[ri].active && m->radar.peers[ri].online) rad_online++;
    }
    snprintf(buf, sizeof(buf), "%s / %u好友在线", rad_priv, (unsigned)rad_online);
    lv_label_set_text(page->card_subs[DESKTOP_SKILL_OFFSET + CPET_AI_MAX_SKILLS + 5], buf);

    /* 长按菜单同步 */
    if (m->desktop_longpress_open) {
        uint8_t idx = m->desktop_longpress_idx;
        if (idx < real_skill_cnt && m->skills[idx].name[0]) {
            uint8_t ver = (idx < m->ide_session_count && m->ide_sessions[idx].version)
                              ? m->ide_sessions[idx].version : 1u;
            open_longpress_menu(page, idx, m->skills[idx].name, ver);
        }
    } else if (!page->local_lp_open) {
        lv_obj_add_flag(page->lp_overlay, LV_OBJ_FLAG_HIDDEN);
    }
}
