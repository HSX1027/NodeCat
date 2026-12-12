/**
 * @file page_wallpaper.c
 * @brief 壁纸库（TF/JPG 与内置矢量壁纸 2 列缩略图网格 + 锁屏/桌面角标 + 底部三胶囊应用条）
 */
#include "ui_pages.h"
#include "ui_theme_ds.h"
#include "cpet_wallpapers.h"
#include <stdio.h>
#include <stdlib.h>

struct cpet_page_wallpaper {
    lv_obj_t *root;
    cpet_app_header_t header;

    lv_obj_t *cards[CPET_WALLPAPER_ASSET_COUNT];
    lv_obj_t *badges[CPET_WALLPAPER_ASSET_COUNT];
    lv_obj_t *badge_lbls[CPET_WALLPAPER_ASSET_COUNT];

    uint8_t selected_idx;
    uint8_t lock_idx;
    uint8_t desktop_idx;
    bool    local_dirty;

    const cpet_ui_callbacks_t *cbs;
    cpet_nav_cb_t on_nav;
    void         *nav_ud;
};

static void refresh_cards_state(cpet_page_wallpaper_t *p)
{
    for (uint8_t i = 0; i < CPET_WALLPAPER_ASSET_COUNT; i++) {
        bool sel = (i == p->selected_idx);
        lv_obj_set_style_border_width(p->cards[i], sel ? 2 : 1, 0);
        lv_obj_set_style_border_color(p->cards[i],
            lv_color_hex(sel ? CPET_COL_CYAN : CPET_COL_BORDER), 0);

        bool is_desk = (i == p->desktop_idx);
        bool is_lock = (i == p->lock_idx);
        if (is_desk && is_lock) {
            lv_obj_clear_flag(p->badges[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_bg_color(p->badges[i], lv_color_hex(CPET_COL_MINT), 0);
            lv_label_set_text(p->badge_lbls[i], "双屏");
        } else if (is_desk) {
            lv_obj_clear_flag(p->badges[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_bg_color(p->badges[i], lv_color_hex(CPET_COL_CYAN), 0);
            lv_label_set_text(p->badge_lbls[i], "桌面");
        } else if (is_lock) {
            lv_obj_clear_flag(p->badges[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_bg_color(p->badges[i], lv_color_hex(CPET_COL_PURPLE), 0);
            lv_label_set_text(p->badge_lbls[i], "锁屏");
        } else {
            lv_obj_add_flag(p->badges[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void on_back_click(lv_event_t *e)
{
    cpet_page_wallpaper_t *p = (cpet_page_wallpaper_t *)lv_event_get_user_data(e);
    if (p && p->on_nav) p->on_nav(CPET_OS_VIEW_DESKTOP, 0, p->nav_ud);
}

typedef struct {
    cpet_page_wallpaper_t *page;
    uint8_t idx;
} wp_item_ctx_t;

static wp_item_ctx_t s_wp_ctx[CPET_WALLPAPER_ASSET_COUNT];

static void on_wp_card_click(lv_event_t *e)
{
    wp_item_ctx_t *ctx = (wp_item_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->page) return;
    ctx->page->selected_idx = ctx->idx;
    ctx->page->local_dirty = true;
    refresh_cards_state(ctx->page);
}

static void on_apply_lock_click(lv_event_t *e)
{
    cpet_page_wallpaper_t *p = (cpet_page_wallpaper_t *)lv_event_get_user_data(e);
    if (!p) return;
    p->lock_idx = p->selected_idx;
    p->local_dirty = true;
    refresh_cards_state(p);
    if (p->cbs && p->cbs->on_wallpaper_apply) {
        p->cbs->on_wallpaper_apply(p->selected_idx, true, false, p->cbs->user_data);
    }
}

static void on_apply_desk_click(lv_event_t *e)
{
    cpet_page_wallpaper_t *p = (cpet_page_wallpaper_t *)lv_event_get_user_data(e);
    if (!p) return;
    p->desktop_idx = p->selected_idx;
    p->local_dirty = true;
    refresh_cards_state(p);
    if (p->cbs && p->cbs->on_wallpaper_apply) {
        p->cbs->on_wallpaper_apply(p->selected_idx, false, true, p->cbs->user_data);
    }
}

static void on_apply_both_click(lv_event_t *e)
{
    cpet_page_wallpaper_t *p = (cpet_page_wallpaper_t *)lv_event_get_user_data(e);
    if (!p) return;
    p->desktop_idx = p->selected_idx;
    p->lock_idx = p->selected_idx;
    p->local_dirty = true;
    refresh_cards_state(p);
    if (p->cbs && p->cbs->on_wallpaper_apply) {
        p->cbs->on_wallpaper_apply(p->selected_idx, true, true, p->cbs->user_data);
    }
}

cpet_page_wallpaper_t *cpet_page_wallpaper_create(lv_obj_t *parent,
                                                  const cpet_ui_callbacks_t *cbs,
                                                  cpet_nav_cb_t on_nav,
                                                  void *nav_ud)
{
    cpet_page_wallpaper_t *p = (cpet_page_wallpaper_t *)calloc(1, sizeof(*p));
    p->cbs = cbs;
    p->on_nav = on_nav;
    p->nav_ud = nav_ud;
    p->selected_idx = 0;
    p->desktop_idx = 0;
    p->lock_idx = 1;

    p->root = lv_obj_create(parent);
    cpet_ds_make_container(p->root);
    lv_obj_set_size(p->root, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(p->root, lv_color_hex(CPET_COL_BG), 0);
    lv_obj_set_style_bg_opa(p->root, LV_OPA_COVER, 0);

    /* 1. 顶部安全导航栏 (x=64..346, y=16..46) */
    cpet_ds_create_app_header(
        p->root, "壁纸库", "TF/JPG", CPET_COL_AMBER, false,
        on_back_click, NULL, p, &p->header);

    /* 2. 中部 2 列壁纸缩略图网格 (x=30..380, y=58..396) */
    lv_obj_t *grid = lv_obj_create(p->root);
    cpet_ds_make_container(grid);
    lv_obj_set_size(grid, 350, 344);
    lv_obj_set_pos(grid, 30, 58);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(grid, 14, 0);
    lv_obj_set_style_pad_row(grid, 12, 0);

    for (uint8_t i = 0; i < CPET_WALLPAPER_ASSET_COUNT; i++) {
        lv_obj_t *card = lv_obj_create(grid);
        lv_obj_remove_style_all(card);
        lv_obj_set_size(card, 168, 162);
        lv_obj_set_style_radius(card, 20, 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(CPET_COL_CARD), 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, lv_color_hex(CPET_COL_BORDER), 0);
        lv_obj_set_style_clip_corner(card, true, 0);
        lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);

        /* 缩略图区域 (168x112) */
        lv_obj_t *thumb = lv_obj_create(card);
        lv_obj_remove_style_all(thumb);
        lv_obj_set_size(thumb, 168, 110);
        lv_obj_set_pos(thumb, 0, 0);
        lv_obj_set_style_clip_corner(thumb, true, 0);
        lv_obj_clear_flag(thumb, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *img = lv_img_create(thumb);
        lv_img_set_src(img, cpet_wallpaper_get_dsc(i));
        lv_img_set_pivot(img, 0, 0);
        lv_img_set_zoom(img, 316); /* 138*316/256 ≈ 170px 铺满缩略图 */
        lv_img_set_antialias(img, true);
        lv_obj_set_pos(img, -1, -24);

        /* 右上角标 (桌面 / 锁屏) */
        lv_obj_t *badge = lv_obj_create(thumb);
        lv_obj_remove_style_all(badge);
        lv_obj_set_size(badge, 46, 22);
        lv_obj_set_style_radius(badge, 11, 0);
        lv_obj_set_style_bg_color(badge, lv_color_hex(CPET_COL_CYAN), 0);
        lv_obj_set_style_bg_opa(badge, LV_OPA_90, 0);
        lv_obj_align(badge, LV_ALIGN_TOP_RIGHT, -8, 8);

        lv_obj_t *blbl = lv_label_create(badge);
        lv_obj_set_style_text_font(blbl, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(blbl, lv_color_hex(CPET_COL_BG), 0);
        lv_label_set_text(blbl, "桌面");
        lv_obj_center(blbl);

        /* 底部文字条 */
        lv_obj_t *lbl_t = lv_label_create(card);
        lv_obj_set_style_text_font(lbl_t, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(lbl_t, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
        lv_label_set_long_mode(lbl_t, LV_LABEL_LONG_DOT);
        lv_obj_set_width(lbl_t, 148);
        lv_label_set_text(lbl_t, cpet_wallpaper_get_title(i));
        lv_obj_set_pos(lbl_t, 10, 114);

        lv_obj_t *lbl_s = lv_label_create(card);
        lv_obj_set_style_text_font(lbl_s, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(lbl_s, lv_color_hex(CPET_COL_TEXT_MUTED), 0);
        lv_label_set_long_mode(lbl_s, LV_LABEL_LONG_DOT);
        lv_obj_set_width(lbl_s, 148);
        lv_label_set_text(lbl_s,
            i < 2 ? "TF · JPG 410x502"
                  : (i == 2 ? "内置 · 矢量星海" : "内置 · 呼吸极光"));
        lv_obj_set_pos(lbl_s, 10, 136);

        s_wp_ctx[i].page = p;
        s_wp_ctx[i].idx = i;
        lv_obj_add_event_cb(card, on_wp_card_click, LV_EVENT_CLICKED, &s_wp_ctx[i]);

        p->cards[i] = card;
        p->badges[i] = badge;
        p->badge_lbls[i] = blbl;
    }

    /* 3. 底部安全区操作条: 3 胶囊按钮 (x=66..344, y=428..470, 避让 R=112) */
    lv_obj_t *bar = lv_obj_create(p->root);
    cpet_ds_make_container(bar);
    lv_obj_set_size(bar, 278, 44);
    lv_obj_set_pos(bar, 66, 428);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *b_lock = cpet_ds_create_button(
        bar, "设为锁屏", 88, 42, CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(b_lock, 21, 0);
    lv_obj_add_event_cb(b_lock, on_apply_lock_click, LV_EVENT_CLICKED, p);

    lv_obj_t *b_desk = cpet_ds_create_button(
        bar, "设为桌面", 88, 42, CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(b_desk, 21, 0);
    lv_obj_add_event_cb(b_desk, on_apply_desk_click, LV_EVENT_CLICKED, p);

    lv_obj_t *b_both = cpet_ds_create_button(
        bar, "同时应用", 88, 42, CPET_COL_CYAN, CPET_COL_BG, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(b_both, 21, 0);
    lv_obj_add_event_cb(b_both, on_apply_both_click, LV_EVENT_CLICKED, p);

    refresh_cards_state(p);
    return p;
}

void cpet_page_wallpaper_update(cpet_page_wallpaper_t *page, const cpet_ui_model_t *m)
{
    if (!page || !m) return;
    if (!page->local_dirty) {
        if (m->wallpaper_dual_set) {
            page->desktop_idx = m->desktop_wallpaper_idx % CPET_WALLPAPER_ASSET_COUNT;
            page->lock_idx = m->lock_wallpaper_idx % CPET_WALLPAPER_ASSET_COUNT;
            page->selected_idx = m->wallpaper_picker_sel % CPET_WALLPAPER_ASSET_COUNT;
        } else {
            page->desktop_idx = m->wallpaper_idx % CPET_WALLPAPER_ASSET_COUNT;
            page->lock_idx = (m->wallpaper_idx + 1) % CPET_WALLPAPER_ASSET_COUNT;
            page->selected_idx = m->wallpaper_idx % CPET_WALLPAPER_ASSET_COUNT;
        }
        refresh_cards_state(page);
    }
}
