/**
 * @file page_music.c
 * @brief 蓝牙音乐播放器两页 UI（页1: 正在播放 + 5行同步歌词; 页2: 歌单筛选 + 64首完整曲目列表）
 *
 * 严格遵守 410x502 R=112px 四角安全区、>=44px 触控热区、零缺字字符表与增量刷新零卡顿。
 */
#include "ui_pages.h"
#include "ui_theme_ds.h"
#include "cpet_lvgl_alloc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MUSIC_SUBPAGE_PLAY 0
#define MUSIC_SUBPAGE_LIST 1

typedef struct {
    cpet_page_music_t *page;
    uint8_t            idx;
} track_click_ctx_t;

struct cpet_page_music {
    lv_obj_t *root;
    cpet_app_header_t header;

    /* 次行状态条: 蓝牙耳机胶囊 + 缓冲/曲目计数胶囊 */
    lv_obj_t *pill_bt;
    lv_obj_t *lbl_bt_icon;
    lv_obj_t *lbl_bt_text;
    lv_obj_t *pill_buf;
    lv_obj_t *lbl_buf_idx;

    /* 双子页容器 (y=84..502) */
    lv_obj_t *page_play;
    lv_obj_t *page_list;
    uint8_t   subpage;

    /* ── 第 1 页: 正在播放 + 5 行同步歌词 ── */
    lv_obj_t *lbl_title;
    lv_obj_t *lbl_artist;
    lv_obj_t *btn_fav;
    lv_obj_t *lbl_fav;

    lv_obj_t *lrc_box;
    lv_obj_t *lrc_hi_bg;
    lv_obj_t *lrc_lbls[5];

    lv_obj_t *bar_prog;
    lv_obj_t *lbl_elapsed;
    lv_obj_t *lbl_total;

    lv_obj_t *btn_order;
    lv_obj_t *lbl_order;
    lv_obj_t *lbl_play_icon;

    lv_obj_t *bar_vol;
    lv_obj_t *lbl_vol;

    /* ── 第 2 页: 歌单标签 + 64 首完整可滚列表 ── */
    lv_obj_t *tab_btns[3];
    lv_obj_t *tab_lbls[3];
    lv_obj_t *list_box;
    lv_obj_t *lbl_empty;

    lv_obj_t *track_rows[CPET_MUSIC_MAX_TRACKS];
    lv_obj_t *track_bars[CPET_MUSIC_MAX_TRACKS];
    lv_obj_t *track_titles[CPET_MUSIC_MAX_TRACKS];
    lv_obj_t *track_durs[CPET_MUSIC_MAX_TRACKS];
    lv_obj_t *track_fav_btns[CPET_MUSIC_MAX_TRACKS];
    lv_obj_t *track_fav_lbls[CPET_MUSIC_MAX_TRACKS];
    track_click_ctx_t track_ctx[CPET_MUSIC_MAX_TRACKS];

    /* ── 增量脏检查缓存（零无效 LVGL 重绘） ── */
    bool      cache_valid;
    bool      bt_connected_cached;
    uint8_t   bt_state_cached;
    char      bt_dev_cached[32];
    bool      playing_cached;
    uint8_t   vol_cached;
    uint8_t   buf_cached;
    uint8_t   order_cached;
    uint8_t   pl_id_cached;
    char      pl_name_cached[24];
    uint16_t  total_all_cached;
    uint16_t  fav_cnt_cached;
    uint8_t   track_count_cached;
    uint8_t   track_idx_cached;
    uint16_t  elapsed_cached;
    uint32_t  total_sec_cached;
    bool      cur_fav_cached;
    bool      has_lrc_cached;
    char      cur_title_cached[48];
    char      cur_artist_cached[64];
    char      lrc_lines_cached[5][64];
    bool      lrc_valid_cached[5];

    char      row_title_cached[CPET_MUSIC_MAX_TRACKS][48];
    uint16_t  row_dur_cached[CPET_MUSIC_MAX_TRACKS];
    bool      row_fav_cached[CPET_MUSIC_MAX_TRACKS];
    bool      row_active_cached[CPET_MUSIC_MAX_TRACKS];
    bool      row_vis_cached[CPET_MUSIC_MAX_TRACKS];

    const cpet_ui_callbacks_t *cbs;
    cpet_nav_cb_t              on_nav;
    void                      *nav_ud;
};

static void fmt_mmss(uint32_t sec, char *buf, size_t cap)
{
    uint32_t m = sec / 60u;
    uint32_t s = sec % 60u;
    if (m > 999u) m = 999u;
    snprintf(buf, cap, "%02u:%02u", (unsigned)m, (unsigned)s);
}

static void fmt_total_mmss(uint32_t sec, char *buf, size_t cap)
{
    if (sec == 0u) {
        snprintf(buf, cap, "--:--");
        return;
    }
    fmt_mmss(sec, buf, cap);
}

static void set_subpage(cpet_page_music_t *p, uint8_t target)
{
    if (!p) return;
    p->subpage = (target == MUSIC_SUBPAGE_LIST) ? MUSIC_SUBPAGE_LIST : MUSIC_SUBPAGE_PLAY;
    if (p->subpage == MUSIC_SUBPAGE_LIST) {
        lv_obj_add_flag(p->page_play, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(p->page_list, LV_OBJ_FLAG_HIDDEN);
        cpet_ds_update_pill(p->header.right_pill, "返回", CPET_COL_CYAN);
    } else {
        lv_obj_add_flag(p->page_list, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(p->page_play, LV_OBJ_FLAG_HIDDEN);
        cpet_ds_update_pill(p->header.right_pill, "歌单", CPET_COL_CYAN);
    }
}

static void apply_fav_btn_style(lv_obj_t *btn, lv_obj_t *lbl, bool fav)
{
    if (!btn || !lbl) return;
    if (fav) {
        lv_obj_set_style_bg_color(btn, lv_color_hex(CPET_COL_CORAL), 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_20, 0);
        lv_obj_set_style_border_color(btn, lv_color_hex(CPET_COL_CORAL), 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(CPET_COL_CORAL), 0);
        lv_label_set_text(lbl, "已藏");
    } else {
        lv_obj_set_style_bg_color(btn, lv_color_hex(CPET_COL_ELEVATED), 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(btn, lv_color_hex(CPET_COL_BORDER), 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
        lv_label_set_text(lbl, "收藏");
    }
}

static const char *order_short_label(uint8_t ord)
{
    switch (ord) {
        case 1:  return "单曲";
        case 2:  return "随机";
        case 0:
        default: return "循环";
    }
}

static uint32_t order_accent_color(uint8_t ord)
{
    switch (ord) {
        case 1:  return CPET_COL_AMBER;
        case 2:  return CPET_COL_PURPLE;
        case 0:
        default: return CPET_COL_CYAN;
    }
}

/* ── 事件回调 ── */

static void on_back_click(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (!p) return;
    if (p->subpage == MUSIC_SUBPAGE_LIST) {
        set_subpage(p, MUSIC_SUBPAGE_PLAY);
        return;
    }
    if (p->on_nav) p->on_nav(CPET_OS_VIEW_DESKTOP, 0, p->nav_ud);
}

static void on_header_switch_click(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (!p) return;
    set_subpage(p, (p->subpage == MUSIC_SUBPAGE_PLAY) ? MUSIC_SUBPAGE_LIST : MUSIC_SUBPAGE_PLAY);
}

static void on_to_list_click(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    set_subpage(p, MUSIC_SUBPAGE_LIST);
}

static void on_bt_pill_click(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (!p) return;
    if (!p->bt_connected_cached && p->cbs && p->cbs->on_setting_bt_scan) {
        p->cbs->on_setting_bt_scan(p->cbs->user_data);
    }
    if (p->on_nav) p->on_nav(CPET_OS_VIEW_SETTINGS, 0, p->nav_ud);
}

static void on_prev_click(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_music_prev) p->cbs->on_music_prev(p->cbs->user_data);
}

static void on_play_click(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_music_toggle_play) p->cbs->on_music_toggle_play(p->cbs->user_data);
}

static void on_next_click(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_music_next) p->cbs->on_music_next(p->cbs->user_data);
}

static void on_order_click(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_music_cycle_order) p->cbs->on_music_cycle_order(p->cbs->user_data);
}

static void on_cur_fav_click(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_music_toggle_favorite) {
        p->cbs->on_music_toggle_favorite(0xFFu, p->cbs->user_data);
    }
}

static void on_vol_minus(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_music_volume_delta) p->cbs->on_music_volume_delta(-10, p->cbs->user_data);
}

static void on_vol_plus(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_music_volume_delta) p->cbs->on_music_volume_delta(10, p->cbs->user_data);
}

static void on_tab_all_click(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_music_select_playlist) p->cbs->on_music_select_playlist(0u, p->cbs->user_data);
}

static void on_tab_fav_click(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_music_select_playlist) p->cbs->on_music_select_playlist(1u, p->cbs->user_data);
}

static void on_tab_custom_click(lv_event_t *e)
{
    cpet_page_music_t *p = (cpet_page_music_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_music_select_playlist) p->cbs->on_music_select_playlist(2u, p->cbs->user_data);
}

static void on_track_click(lv_event_t *e)
{
    track_click_ctx_t *ctx = (track_click_ctx_t *)lv_event_get_user_data(e);
    if (ctx && ctx->page) {
        if (ctx->page->cbs && ctx->page->cbs->on_music_select_track) {
            ctx->page->cbs->on_music_select_track(ctx->idx, ctx->page->cbs->user_data);
        }
        set_subpage(ctx->page, MUSIC_SUBPAGE_PLAY);
    }
}

static void on_track_fav_click(lv_event_t *e)
{
    track_click_ctx_t *ctx = (track_click_ctx_t *)lv_event_get_user_data(e);
    if (ctx && ctx->page && ctx->page->cbs && ctx->page->cbs->on_music_toggle_favorite) {
        ctx->page->cbs->on_music_toggle_favorite(ctx->idx, ctx->page->cbs->user_data);
    }
}

/* ── 页面创建 ── */

cpet_page_music_t *cpet_page_music_create(lv_obj_t *parent,
                                          const cpet_ui_callbacks_t *cbs,
                                          cpet_nav_cb_t on_nav,
                                          void *nav_ud)
{
    cpet_page_music_t *p = (cpet_page_music_t *)cpet_lv_malloc(sizeof(*p));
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
        p->root, "蓝牙音乐", "歌单", CPET_COL_CYAN, false,
        on_back_click, on_header_switch_click, p, &p->header);
    if (p->header.right_pill) {
        lv_obj_set_ext_click_area(p->header.right_pill, 12);
    }
    if (p->header.btn_back) {
        lv_obj_set_ext_click_area(p->header.btn_back, 10);
    }

    /* 2. 次行状态条: 蓝牙胶囊 (左) + 缓冲/曲目序号胶囊 (右) (x=28..382, y=52..80) */
    p->pill_bt = lv_obj_create(p->root);
    lv_obj_remove_style_all(p->pill_bt);
    lv_obj_add_style(p->pill_bt, &g_cpet_ds.pill, 0);
    lv_obj_set_size(p->pill_bt, LV_SIZE_CONTENT, 28);
    lv_obj_set_style_max_width(p->pill_bt, 210, 0);
    lv_obj_set_style_bg_color(p->pill_bt, lv_color_hex(CPET_COL_MINT), 0);
    lv_obj_set_style_bg_opa(p->pill_bt, LV_OPA_20, 0);
    lv_obj_set_style_border_color(p->pill_bt, lv_color_hex(CPET_COL_MINT), 0);
    lv_obj_set_flex_flow(p->pill_bt, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(p->pill_bt, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(p->pill_bt, 4, 0);
    lv_obj_clear_flag(p->pill_bt, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p->pill_bt, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(p->pill_bt, 8);
    lv_obj_add_event_cb(p->pill_bt, on_bt_pill_click, LV_EVENT_CLICKED, p);
    lv_obj_set_pos(p->pill_bt, 28, 52);

    p->lbl_bt_icon = lv_label_create(p->pill_bt);
    lv_obj_set_style_text_font(p->lbl_bt_icon, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(p->lbl_bt_icon, lv_color_hex(CPET_COL_MINT), 0);
    lv_label_set_text(p->lbl_bt_icon, CPET_ICON_BLUETOOTH);

    p->lbl_bt_text = lv_label_create(p->pill_bt);
    lv_obj_set_style_text_font(p->lbl_bt_text, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_bt_text, lv_color_hex(CPET_COL_MINT), 0);
    lv_label_set_long_mode(p->lbl_bt_text, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(p->lbl_bt_text, 160, 0);
    lv_label_set_text(p->lbl_bt_text, "未连耳机");

    p->pill_buf = lv_obj_create(p->root);
    lv_obj_remove_style_all(p->pill_buf);
    lv_obj_add_style(p->pill_buf, &g_cpet_ds.pill, 0);
    lv_obj_set_size(p->pill_buf, LV_SIZE_CONTENT, 28);
    lv_obj_set_style_bg_color(p->pill_buf, lv_color_hex(CPET_COL_CARD), 0);
    lv_obj_set_style_bg_opa(p->pill_buf, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(p->pill_buf, lv_color_hex(CPET_COL_BORDER), 0);
    lv_obj_clear_flag(p->pill_buf, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p->pill_buf, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(p->pill_buf, 8);
    lv_obj_add_event_cb(p->pill_buf, on_to_list_click, LV_EVENT_CLICKED, p);
    lv_obj_align(p->pill_buf, LV_ALIGN_TOP_RIGHT, -28, 52);

    p->lbl_buf_idx = lv_label_create(p->pill_buf);
    lv_obj_set_style_text_font(p->lbl_buf_idx, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_buf_idx, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(p->lbl_buf_idx, "00/00 / 0%");

    /* ── 双子页容器 ── */
    p->page_play = lv_obj_create(p->root);
    cpet_ds_make_container(p->page_play);
    lv_obj_set_size(p->page_play, CPET_SCREEN_W, CPET_SCREEN_H - 84);
    lv_obj_set_pos(p->page_play, 0, 84);

    p->page_list = lv_obj_create(p->root);
    cpet_ds_make_container(p->page_list);
    lv_obj_set_size(p->page_list, CPET_SCREEN_W, CPET_SCREEN_H - 84);
    lv_obj_set_pos(p->page_list, 0, 84);
    lv_obj_add_flag(p->page_list, LV_OBJ_FLAG_HIDDEN);

    /* ======================================================================
     * 第 1 页: 正在播放 + 5 行同步歌词
     * ====================================================================== */

    /* 1.1 居中曲名 + 歌手 + 收藏按键卡 (y=4..74 => screen y=88..158) */
    lv_obj_t *meta_card = cpet_ds_create_card(p->page_play, CPET_CARD_W, 70);
    lv_obj_set_style_pad_all(meta_card, 10, 0);
    lv_obj_set_pos(meta_card, CPET_PAD_X, 4);

    /* 小黑胶徽章 (44x44) */
    lv_obj_t *vinyl = lv_obj_create(meta_card);
    lv_obj_remove_style_all(vinyl);
    lv_obj_set_size(vinyl, 44, 44);
    lv_obj_set_style_radius(vinyl, CPET_RADIUS_PILL, 0);
    lv_obj_set_style_bg_color(vinyl, lv_color_hex(0x0B101B), 0);
    lv_obj_set_style_bg_opa(vinyl, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(vinyl, 2, 0);
    lv_obj_set_style_border_color(vinyl, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_align(vinyl, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *vinyl_core = lv_obj_create(vinyl);
    lv_obj_remove_style_all(vinyl_core);
    lv_obj_set_size(vinyl_core, 16, 16);
    lv_obj_set_style_radius(vinyl_core, CPET_RADIUS_PILL, 0);
    lv_obj_set_style_bg_color(vinyl_core, lv_color_hex(CPET_COL_PURPLE), 0);
    lv_obj_set_style_bg_opa(vinyl_core, LV_OPA_COVER, 0);
    lv_obj_center(vinyl_core);

    p->lbl_title = lv_label_create(meta_card);
    lv_obj_set_style_text_font(p->lbl_title, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(p->lbl_title, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_long_mode(p->lbl_title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(p->lbl_title, 224);
    lv_obj_set_pos(p->lbl_title, 54, 4);
    lv_label_set_text(p->lbl_title, "暂无本地曲目");

    p->lbl_artist = lv_label_create(meta_card);
    lv_obj_set_style_text_font(p->lbl_artist, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_artist, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_long_mode(p->lbl_artist, LV_LABEL_LONG_DOT);
    lv_obj_set_width(p->lbl_artist, 224);
    lv_obj_set_pos(p->lbl_artist, 54, 30);
    lv_label_set_text(p->lbl_artist, "全部歌曲");

    p->btn_fav = lv_obj_create(meta_card);
    lv_obj_remove_style_all(p->btn_fav);
    lv_obj_set_size(p->btn_fav, 60, 44);
    lv_obj_set_style_radius(p->btn_fav, 22, 0);
    lv_obj_set_style_border_width(p->btn_fav, 1, 0);
    lv_obj_clear_flag(p->btn_fav, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p->btn_fav, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(p->btn_fav, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(p->btn_fav, on_cur_fav_click, LV_EVENT_CLICKED, p);

    p->lbl_fav = lv_label_create(p->btn_fav);
    lv_obj_set_style_text_font(p->lbl_fav, CPET_FONT_16, 0);
    lv_obj_center(p->lbl_fav);
    apply_fav_btn_style(p->btn_fav, p->lbl_fav, false);

    /* 1.2 5 行同步滚动歌词区 (y=80..228 => screen y=164..312) */
    p->lrc_box = lv_obj_create(p->page_play);
    lv_obj_remove_style_all(p->lrc_box);
    lv_obj_set_size(p->lrc_box, CPET_CARD_W, 148);
    lv_obj_set_pos(p->lrc_box, CPET_PAD_X, 80);
    lv_obj_set_style_radius(p->lrc_box, 18, 0);
    lv_obj_set_style_bg_color(p->lrc_box, lv_color_hex(0x0D131F), 0);
    lv_obj_set_style_bg_opa(p->lrc_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(p->lrc_box, 1, 0);
    lv_obj_set_style_border_color(p->lrc_box, lv_color_hex(0x1B2638), 0);
    lv_obj_clear_flag(p->lrc_box, LV_OBJ_FLAG_SCROLLABLE);

    p->lrc_hi_bg = lv_obj_create(p->lrc_box);
    lv_obj_remove_style_all(p->lrc_hi_bg);
    lv_obj_set_size(p->lrc_hi_bg, CPET_CARD_W - 16, 32);
    lv_obj_set_pos(p->lrc_hi_bg, 8, 58);
    lv_obj_set_style_radius(p->lrc_hi_bg, 12, 0);
    lv_obj_set_style_bg_color(p->lrc_hi_bg, lv_color_hex(CPET_COL_CYAN_DARK), 0);
    lv_obj_set_style_bg_opa(p->lrc_hi_bg, LV_OPA_50, 0);

    static const lv_coord_t s_lrc_y[5] = { 6, 32, 61, 96, 121 };
    static const uint32_t s_lrc_col[5] = {
        CPET_COL_TEXT_MUTED, CPET_COL_TEXT_SECOND, CPET_COL_CYAN,
        CPET_COL_TEXT_SECOND, CPET_COL_TEXT_MUTED
    };
    for (int i = 0; i < 5; ++i) {
        p->lrc_lbls[i] = lv_label_create(p->lrc_box);
        lv_obj_set_width(p->lrc_lbls[i], CPET_CARD_W - 28);
        lv_obj_set_pos(p->lrc_lbls[i], 14, s_lrc_y[i]);
        lv_obj_set_style_text_align(p->lrc_lbls[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(p->lrc_lbls[i], (i == 2) ? CPET_FONT_20 : CPET_FONT_16, 0);
        lv_obj_set_style_text_color(p->lrc_lbls[i], lv_color_hex(s_lrc_col[i]), 0);
        lv_label_set_long_mode(p->lrc_lbls[i], LV_LABEL_LONG_DOT);
        lv_label_set_text(p->lrc_lbls[i], "");
    }
    lv_label_set_text(p->lrc_lbls[1], "暂无歌词");
    lv_label_set_text(p->lrc_lbls[2], "放入同名 .lrc 显示");

    /* 1.3 进度条 + 时间行 (y=234..264 => screen y=318..348) */
    lv_obj_t *prog_row = lv_obj_create(p->page_play);
    cpet_ds_make_container(prog_row);
    lv_obj_set_size(prog_row, CPET_SCREEN_W - 56, 30);
    lv_obj_set_pos(prog_row, 28, 234);

    p->bar_prog = lv_bar_create(prog_row);
    lv_obj_set_size(p->bar_prog, CPET_SCREEN_W - 56, 6);
    lv_bar_set_range(p->bar_prog, 0, 100);
    lv_bar_set_value(p->bar_prog, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(p->bar_prog, lv_color_hex(CPET_COL_ELEVATED), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p->bar_prog, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(p->bar_prog, 3, LV_PART_MAIN);
    lv_obj_set_style_bg_color(p->bar_prog, lv_color_hex(CPET_COL_CYAN), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(p->bar_prog, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(p->bar_prog, 3, LV_PART_INDICATOR);
    lv_obj_set_pos(p->bar_prog, 0, 2);

    p->lbl_elapsed = lv_label_create(prog_row);
    lv_obj_set_style_text_font(p->lbl_elapsed, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_elapsed, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(p->lbl_elapsed, "00:00");
    lv_obj_set_pos(p->lbl_elapsed, 0, 12);

    p->lbl_total = lv_label_create(prog_row);
    lv_obj_set_style_text_font(p->lbl_total, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_total, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(p->lbl_total, "--:--");
    lv_obj_align(p->lbl_total, LV_ALIGN_TOP_RIGHT, 0, 12);

    /* 1.4 5键主控行: [顺序] · 上一曲 · 播放/暂停 · 下一曲 · [歌单] (y=270..328 => screen y=354..412) */
    lv_obj_t *ctrl_row = lv_obj_create(p->page_play);
    cpet_ds_make_container(ctrl_row);
    lv_obj_set_size(ctrl_row, CPET_SCREEN_W - 56, 58);
    lv_obj_set_pos(ctrl_row, 28, 270);
    lv_obj_set_flex_flow(ctrl_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctrl_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    p->btn_order = cpet_ds_create_button(
        ctrl_row, "循环", 56, 44,
        CPET_COL_ELEVATED, CPET_COL_CYAN, CPET_FONT_16, &p->lbl_order);
    lv_obj_set_style_radius(p->btn_order, 22, 0);
    lv_obj_set_style_border_width(p->btn_order, 1, 0);
    lv_obj_set_style_border_color(p->btn_order, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_add_event_cb(p->btn_order, on_order_click, LV_EVENT_CLICKED, p);

    lv_obj_t *btn_prev = cpet_ds_create_button(
        ctrl_row, CPET_ICON_SKIP_BACK, 46, 46,
        CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, CPET_FONT_ICON_20, NULL);
    lv_obj_set_style_radius(btn_prev, CPET_RADIUS_PILL, 0);
    lv_obj_add_event_cb(btn_prev, on_prev_click, LV_EVENT_CLICKED, p);

    lv_obj_t *btn_play = cpet_ds_create_button(
        ctrl_row, CPET_ICON_PLAY, 56, 56,
        CPET_COL_CYAN, CPET_COL_BG, CPET_FONT_ICON_20, &p->lbl_play_icon);
    lv_obj_set_style_radius(btn_play, CPET_RADIUS_PILL, 0);
    lv_obj_add_event_cb(btn_play, on_play_click, LV_EVENT_CLICKED, p);

    lv_obj_t *btn_next = cpet_ds_create_button(
        ctrl_row, CPET_ICON_SKIP_FWD, 46, 46,
        CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, CPET_FONT_ICON_20, NULL);
    lv_obj_set_style_radius(btn_next, CPET_RADIUS_PILL, 0);
    lv_obj_add_event_cb(btn_next, on_next_click, LV_EVENT_CLICKED, p);

    lv_obj_t *btn_list = cpet_ds_create_button(
        ctrl_row, "歌单", 56, 44,
        CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(btn_list, 22, 0);
    lv_obj_set_style_border_width(btn_list, 1, 0);
    lv_obj_set_style_border_color(btn_list, lv_color_hex(CPET_COL_BORDER), 0);
    lv_obj_add_event_cb(btn_list, on_to_list_click, LV_EVENT_CLICKED, p);

    /* 1.5 底部安全音量条 (x=64..346, y=336..380 => screen y=420..464, 严守 R=112 安全区) */
    lv_obj_t *vol_row = lv_obj_create(p->page_play);
    cpet_ds_make_container(vol_row);
    lv_obj_set_size(vol_row, CPET_TOPBAR_W, 44);
    lv_obj_set_pos(vol_row, CPET_TOPBAR_X, 336);

    lv_obj_t *btn_vm = cpet_ds_create_button(
        vol_row, "-", 44, 34,
        CPET_COL_ELEVATED, CPET_COL_TEXT_SECOND, CPET_FONT_20, NULL);
    lv_obj_set_style_radius(btn_vm, 17, 0);
    lv_obj_set_ext_click_area(btn_vm, 6);
    lv_obj_align(btn_vm, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_add_event_cb(btn_vm, on_vol_minus, LV_EVENT_CLICKED, p);

    lv_obj_t *ic_vol = lv_label_create(vol_row);
    lv_obj_set_style_text_font(ic_vol, CPET_FONT_ICON_20, 0);
    lv_obj_set_style_text_color(ic_vol, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(ic_vol, CPET_ICON_VOLUME);
    lv_obj_align(ic_vol, LV_ALIGN_LEFT_MID, 50, 0);

    p->bar_vol = lv_bar_create(vol_row);
    lv_obj_set_size(p->bar_vol, 108, 6);
    lv_bar_set_range(p->bar_vol, 0, 100);
    lv_bar_set_value(p->bar_vol, 75, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(p->bar_vol, lv_color_hex(CPET_COL_ELEVATED), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p->bar_vol, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(p->bar_vol, 3, LV_PART_MAIN);
    lv_obj_set_style_bg_color(p->bar_vol, lv_color_hex(CPET_COL_PURPLE), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(p->bar_vol, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(p->bar_vol, 3, LV_PART_INDICATOR);
    lv_obj_align(p->bar_vol, LV_ALIGN_LEFT_MID, 76, 0);

    p->lbl_vol = lv_label_create(vol_row);
    lv_obj_set_style_text_font(p->lbl_vol, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_vol, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
    lv_label_set_text(p->lbl_vol, "75%");
    lv_obj_align(p->lbl_vol, LV_ALIGN_RIGHT_MID, -50, 0);

    lv_obj_t *btn_vp = cpet_ds_create_button(
        vol_row, CPET_ICON_PLUS, 44, 34,
        CPET_COL_ELEVATED, CPET_COL_TEXT_SECOND, CPET_FONT_ICON_20, NULL);
    lv_obj_set_style_radius(btn_vp, 17, 0);
    lv_obj_set_ext_click_area(btn_vp, 6);
    lv_obj_align(btn_vp, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(btn_vp, on_vol_plus, LV_EVENT_CLICKED, p);

    /* ======================================================================
     * 第 2 页: 歌单筛选标签 + 完整 64 首可滚动曲目列表
     * ====================================================================== */

    /* 2.1 歌单筛选标签栏 (y=4..48 => screen y=88..132) */
    lv_obj_t *tabs_row = lv_obj_create(p->page_list);
    cpet_ds_make_container(tabs_row);
    lv_obj_set_size(tabs_row, CPET_SCREEN_W - 48, 44);
    lv_obj_set_pos(tabs_row, 24, 4);
    lv_obj_set_flex_flow(tabs_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tabs_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    static const char *s_tab_init[3] = { "全部(0)", "我喜欢(0)", "歌单1" };
    static const lv_event_cb_t s_tab_cbs[3] = {
        on_tab_all_click, on_tab_fav_click, on_tab_custom_click
    };
    for (int t = 0; t < 3; ++t) {
        p->tab_btns[t] = cpet_ds_create_button(
            tabs_row, s_tab_init[t], 114, 42,
            CPET_COL_CARD, CPET_COL_TEXT_SECOND, CPET_FONT_16, &p->tab_lbls[t]);
        lv_obj_set_style_radius(p->tab_btns[t], 18, 0);
        lv_obj_set_style_border_width(p->tab_btns[t], 1, 0);
        lv_obj_set_style_border_color(p->tab_btns[t], lv_color_hex(CPET_COL_BORDER), 0);
        lv_label_set_long_mode(p->tab_lbls[t], LV_LABEL_LONG_DOT);
        lv_obj_set_style_max_width(p->tab_lbls[t], 104, 0);
        lv_obj_add_event_cb(p->tab_btns[t], s_tab_cbs[t], LV_EVENT_CLICKED, p);
    }

    /* 2.2 完整 64 首可滚列表 (y=54..386 => screen y=138..470, bottom pad 36 避开底圆角) */
    const lv_coord_t list_w = CPET_SCREEN_W - 48; /* 362px */
    p->list_box = lv_obj_create(p->page_list);
    lv_obj_remove_style_all(p->list_box);
    lv_obj_set_size(p->list_box, list_w, 332);
    lv_obj_set_pos(p->list_box, 24, 54);
    lv_obj_set_style_bg_opa(p->list_box, LV_OPA_TRANSP, 0);
    lv_obj_set_scroll_dir(p->list_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p->list_box, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_flex_flow(p->list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(p->list_box, 6, 0);
    lv_obj_set_style_pad_bottom(p->list_box, 36, 0);

    p->lbl_empty = lv_label_create(p->page_list);
    lv_obj_set_style_text_font(p->lbl_empty, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_empty, lv_color_hex(CPET_COL_TEXT_MUTED), 0);
    lv_obj_set_style_text_align(p->lbl_empty, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(p->lbl_empty, "暂无歌曲");
    lv_obj_align(p->lbl_empty, LV_ALIGN_CENTER, 0, 20);
    lv_obj_add_flag(p->lbl_empty, LV_OBJ_FLAG_HIDDEN);

    for (uint8_t i = 0; i < CPET_MUSIC_MAX_TRACKS; ++i) {
        p->track_ctx[i].page = p;
        p->track_ctx[i].idx = i;
    }

    set_subpage(p, MUSIC_SUBPAGE_PLAY);
    return p;
}

static void ensure_track_row(cpet_page_music_t *p, uint8_t i)
{
    if (!p || !p->list_box || i >= CPET_MUSIC_MAX_TRACKS || p->track_rows[i]) return;
    const lv_coord_t list_w = CPET_SCREEN_W - 48; /* 362px */

    lv_obj_t *row = lv_obj_create(p->list_box);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, list_w, 46);
    lv_obj_set_style_radius(row, 18, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(CPET_COL_CARD), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(CPET_COL_BORDER), 0);
    lv_obj_set_style_pad_left(row, 12, 0);
    lv_obj_set_style_pad_right(row, 8, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *bar = lv_obj_create(row);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, 4, 22);
    lv_obj_set_style_radius(bar, 2, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_align(bar, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *t_lbl = lv_label_create(row);
    lv_obj_set_style_text_font(t_lbl, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(t_lbl, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_long_mode(t_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t_lbl, 210);
    lv_obj_align(t_lbl, LV_ALIGN_LEFT_MID, 10, 0);

    lv_obj_t *d_lbl = lv_label_create(row);
    lv_obj_set_style_text_font(d_lbl, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(d_lbl, lv_color_hex(CPET_COL_TEXT_MUTED), 0);
    lv_obj_align(d_lbl, LV_ALIGN_RIGHT_MID, -60, 0);

    lv_obj_t *fav_btn = lv_obj_create(row);
    lv_obj_remove_style_all(fav_btn);
    lv_obj_set_size(fav_btn, 52, 34);
    lv_obj_set_style_radius(fav_btn, 17, 0);
    lv_obj_set_style_border_width(fav_btn, 1, 0);
    lv_obj_clear_flag(fav_btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(fav_btn, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_flag(fav_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(fav_btn, 6);
    lv_obj_align(fav_btn, LV_ALIGN_RIGHT_MID, 0, 0);

    lv_obj_t *fav_lbl = lv_label_create(fav_btn);
    lv_obj_set_style_text_font(fav_lbl, CPET_FONT_16, 0);
    lv_obj_center(fav_lbl);
    apply_fav_btn_style(fav_btn, fav_lbl, false);

    p->track_ctx[i].page = p;
    p->track_ctx[i].idx = i;
    lv_obj_add_event_cb(row, on_track_click, LV_EVENT_CLICKED, &p->track_ctx[i]);
    lv_obj_add_event_cb(fav_btn, on_track_fav_click, LV_EVENT_CLICKED, &p->track_ctx[i]);

    p->track_rows[i] = row;
    p->track_bars[i] = bar;
    p->track_titles[i] = t_lbl;
    p->track_durs[i] = d_lbl;
    p->track_fav_btns[i] = fav_btn;
    p->track_fav_lbls[i] = fav_lbl;
}

void cpet_page_music_update(cpet_page_music_t *page, const cpet_ui_model_t *m)
{
    if (!page || !m) return;
    const bool first = !page->cache_valid;

    /* 1. 蓝牙状态胶囊 */
    if (first || page->bt_connected_cached != m->bt_connected ||
        page->bt_state_cached != m->bt_state ||
        strncmp(page->bt_dev_cached, m->bt_device, sizeof(page->bt_dev_cached)) != 0) {
        page->bt_connected_cached = m->bt_connected;
        page->bt_state_cached = m->bt_state;
        snprintf(page->bt_dev_cached, sizeof(page->bt_dev_cached), "%s", m->bt_device);

        if (m->bt_connected) {
            lv_obj_set_style_border_color(page->pill_bt, lv_color_hex(CPET_COL_MINT), 0);
            lv_obj_set_style_text_color(page->lbl_bt_icon, lv_color_hex(CPET_COL_MINT), 0);
            lv_obj_set_style_text_color(page->lbl_bt_text, lv_color_hex(CPET_COL_MINT), 0);
            lv_label_set_text(page->lbl_bt_text, m->bt_device[0] ? m->bt_device : "已连耳机");
        } else if (m->bt_state == 1) {
            lv_obj_set_style_border_color(page->pill_bt, lv_color_hex(CPET_COL_CYAN), 0);
            lv_obj_set_style_text_color(page->lbl_bt_icon, lv_color_hex(CPET_COL_CYAN), 0);
            lv_obj_set_style_text_color(page->lbl_bt_text, lv_color_hex(CPET_COL_CYAN), 0);
            lv_label_set_text(page->lbl_bt_text, "扫描耳机...");
        } else if (m->bt_state == 2) {
            lv_obj_set_style_border_color(page->pill_bt, lv_color_hex(CPET_COL_CYAN), 0);
            lv_obj_set_style_text_color(page->lbl_bt_icon, lv_color_hex(CPET_COL_CYAN), 0);
            lv_obj_set_style_text_color(page->lbl_bt_text, lv_color_hex(CPET_COL_CYAN), 0);
            lv_label_set_text(page->lbl_bt_text, "连接耳机...");
        } else {
            lv_obj_set_style_border_color(page->pill_bt, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
            lv_obj_set_style_text_color(page->lbl_bt_icon, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
            lv_obj_set_style_text_color(page->lbl_bt_text, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
            lv_label_set_text(page->lbl_bt_text, "未连耳机 - 配对");
        }
    }

    /* 2. 右上计数与缓冲 */
    if (first || page->buf_cached != m->music_buffer_pct ||
        page->track_idx_cached != m->music_track_idx ||
        page->track_count_cached != m->music_track_count) {
        char buf_str[32];
        uint8_t show_idx = (m->music_track_count > 0 && m->music_track_idx < m->music_track_count)
                               ? (uint8_t)(m->music_track_idx + 1u)
                               : 0u;
        snprintf(buf_str, sizeof(buf_str), "%02u/%02u / %u%%",
                 (unsigned)show_idx, (unsigned)m->music_track_count, (unsigned)m->music_buffer_pct);
        lv_label_set_text(page->lbl_buf_idx, buf_str);
    }

    /* 3. 播放/暂停按钮与音量 */
    if (first || page->playing_cached != m->music_playing) {
        page->playing_cached = m->music_playing;
        lv_label_set_text(page->lbl_play_icon, m->music_playing ? CPET_ICON_PAUSE : CPET_ICON_PLAY);
    }
    if (first || page->vol_cached != m->music_volume) {
        page->vol_cached = m->music_volume;
        lv_bar_set_value(page->bar_vol, m->music_volume, LV_ANIM_OFF);
        char vbuf[12];
        snprintf(vbuf, sizeof(vbuf), "%u%%", (unsigned)m->music_volume);
        lv_label_set_text(page->lbl_vol, vbuf);
    }

    /* 4. 播放顺序胶囊 */
    if (first || page->order_cached != m->music_order) {
        page->order_cached = m->music_order;
        uint32_t col = order_accent_color(m->music_order);
        lv_label_set_text(page->lbl_order, order_short_label(m->music_order));
        lv_obj_set_style_text_color(page->lbl_order, lv_color_hex(col), 0);
        lv_obj_set_style_border_color(page->btn_order, lv_color_hex(col), 0);
    }

    /* 5. 当前曲目标题、副标题、收藏按钮 */
    const bool has_cur = (m->music_track_count > 0 && m->music_track_idx < m->music_track_count);
    const char *want_title = has_cur ? m->tracks[m->music_track_idx].title : "暂无本地曲目";
    char want_artist[64];
    if (has_cur) {
        const char *pl_n = m->music_playlist_name[0] ? m->music_playlist_name : "全部歌曲";
        snprintf(want_artist, sizeof(want_artist), "%.20s - %.24s",
                 pl_n, m->tracks[m->music_track_idx].artist);
    } else {
        snprintf(want_artist, sizeof(want_artist), "放入 MP3 至 TF 卡播放");
    }

    if (first || strncmp(page->cur_title_cached, want_title, sizeof(page->cur_title_cached)) != 0) {
        snprintf(page->cur_title_cached, sizeof(page->cur_title_cached), "%s", want_title);
        lv_label_set_text(page->lbl_title, page->cur_title_cached);
    }
    if (first || strncmp(page->cur_artist_cached, want_artist, sizeof(page->cur_artist_cached)) != 0) {
        snprintf(page->cur_artist_cached, sizeof(page->cur_artist_cached), "%s", want_artist);
        lv_label_set_text(page->lbl_artist, page->cur_artist_cached);
    }
    if (first || page->cur_fav_cached != m->music_cur_favorite) {
        page->cur_fav_cached = m->music_cur_favorite;
        apply_fav_btn_style(page->btn_fav, page->lbl_fav, m->music_cur_favorite);
    }

    /* 6. 进度条与时间 */
    uint32_t total_s = m->music_total_sec;
    if (total_s == 0u && has_cur) {
        total_s = m->tracks[m->music_track_idx].duration_sec;
    }
    if (first || page->elapsed_cached != m->music_elapsed_sec || page->total_sec_cached != total_s) {
        page->elapsed_cached = m->music_elapsed_sec;
        page->total_sec_cached = total_s;

        uint32_t pct = (total_s > 0u) ? (((uint32_t)m->music_elapsed_sec * 100u) / total_s) : 0u;
        if (pct > 100u) pct = 100u;
        lv_bar_set_value(page->bar_prog, (int32_t)pct, LV_ANIM_OFF);

        char t1[16], t2[16];
        fmt_mmss(m->music_elapsed_sec, t1, sizeof(t1));
        fmt_total_mmss(total_s, t2, sizeof(t2));
        lv_label_set_text(page->lbl_elapsed, t1);
        lv_label_set_text(page->lbl_total, t2);
    }

    /* 7. 5 行同步歌词区 */
    bool lrc_changed = (first || page->has_lrc_cached != m->music_has_lrc);
    if (!lrc_changed) {
        for (int i = 0; i < 5; ++i) {
            if (page->lrc_valid_cached[i] != m->music_lrc_valid[i] ||
                strncmp(page->lrc_lines_cached[i], m->music_lrc_lines[i], 64) != 0) {
                lrc_changed = true;
                break;
            }
        }
    }
    if (lrc_changed) {
        page->has_lrc_cached = m->music_has_lrc;
        if (!m->music_has_lrc) {
            lv_obj_add_flag(page->lrc_hi_bg, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(page->lrc_lbls[0], "");
            lv_label_set_text(page->lrc_lbls[1], "暂无歌词");
            lv_label_set_text(page->lrc_lbls[2], "放入同名 .lrc 显示");
            lv_label_set_text(page->lrc_lbls[3], "");
            lv_label_set_text(page->lrc_lbls[4], "");
            lv_obj_set_style_text_color(page->lrc_lbls[2], lv_color_hex(CPET_COL_TEXT_MUTED), 0);
        } else {
            lv_obj_clear_flag(page->lrc_hi_bg, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_text_color(page->lrc_lbls[2], lv_color_hex(CPET_COL_CYAN), 0);
            bool any_text = false;
            for (int i = 0; i < 5; ++i) {
                page->lrc_valid_cached[i] = m->music_lrc_valid[i];
                snprintf(page->lrc_lines_cached[i], sizeof(page->lrc_lines_cached[i]),
                         "%s", m->music_lrc_valid[i] ? m->music_lrc_lines[i] : "");
                if (page->lrc_lines_cached[i][0] != '\0') any_text = true;
                lv_label_set_text(page->lrc_lbls[i], page->lrc_lines_cached[i]);
            }
            if (!m->music_lrc_valid[2] && any_text) {
                lv_label_set_text(page->lrc_lbls[2], "...");
            }
        }
    }

    /* 8. 第 2 页歌单筛选标签栏 */
    if (first || page->pl_id_cached != m->music_playlist_id ||
        page->total_all_cached != m->music_total_all_count ||
        page->fav_cnt_cached != m->music_fav_count ||
        strncmp(page->pl_name_cached, m->music_playlist_name, sizeof(page->pl_name_cached)) != 0) {
        page->pl_id_cached = m->music_playlist_id;
        page->total_all_cached = m->music_total_all_count;
        page->fav_cnt_cached = m->music_fav_count;
        snprintf(page->pl_name_cached, sizeof(page->pl_name_cached), "%s", m->music_playlist_name);

        char tbuf[3][32];
        snprintf(tbuf[0], sizeof(tbuf[0]), "全部(%u)", (unsigned)m->music_total_all_count);
        snprintf(tbuf[1], sizeof(tbuf[1]), "我喜欢(%u)", (unsigned)m->music_fav_count);
        if (m->music_playlist_id == 2 && m->music_playlist_name[0]) {
            snprintf(tbuf[2], sizeof(tbuf[2]), "%.20s", m->music_playlist_name);
        } else {
            snprintf(tbuf[2], sizeof(tbuf[2]), "自定义");
        }

        for (int t = 0; t < 3; ++t) {
            bool act = (m->music_playlist_id == (uint8_t)t);
            lv_label_set_text(page->tab_lbls[t], tbuf[t]);
            lv_obj_set_style_bg_color(page->tab_btns[t],
                lv_color_hex(act ? CPET_COL_CYAN_DARK : CPET_COL_CARD), 0);
            lv_obj_set_style_border_color(page->tab_btns[t],
                lv_color_hex(act ? CPET_COL_CYAN : CPET_COL_BORDER), 0);
            lv_obj_set_style_text_color(page->tab_lbls[t],
                lv_color_hex(act ? CPET_COL_CYAN : CPET_COL_TEXT_SECOND), 0);
        }
    }

    /* 9. 第 2 页完整列表（按实际曲目数懒创建，最多 64 首 + 严格增量刷新） */
    const uint8_t cnt = (m->music_track_count <= CPET_MUSIC_MAX_TRACKS)
                            ? m->music_track_count
                            : CPET_MUSIC_MAX_TRACKS;
    if (first || page->track_count_cached != cnt) {
        if (cnt == 0) {
            lv_obj_clear_flag(page->lbl_empty, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(page->lbl_empty, LV_OBJ_FLAG_HIDDEN);
        }
    }

    for (uint8_t i = 0; i < cnt; ++i) {
        ensure_track_row(page, i);
        if (!page->track_rows[i]) continue;
        if (first || !page->row_vis_cached[i]) {
            lv_obj_clear_flag(page->track_rows[i], LV_OBJ_FLAG_HIDDEN);
            page->row_vis_cached[i] = true;
        }

        const cpet_music_track_t *tr = &m->tracks[i];
        bool active = (i == m->music_track_idx);

        if (first || page->row_active_cached[i] != active) {
            page->row_active_cached[i] = active;
            lv_obj_set_style_bg_color(page->track_rows[i],
                lv_color_hex(active ? CPET_COL_ELEVATED : CPET_COL_CARD), 0);
            lv_obj_set_style_border_color(page->track_rows[i],
                lv_color_hex(active ? CPET_COL_CYAN : CPET_COL_BORDER), 0);
            if (active) {
                lv_obj_clear_flag(page->track_bars[i], LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_style_text_color(page->track_titles[i], lv_color_hex(CPET_COL_CYAN), 0);
            } else {
                lv_obj_add_flag(page->track_bars[i], LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_style_text_color(page->track_titles[i], lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
            }
        }

        if (first || strncmp(page->row_title_cached[i], tr->title, 48) != 0) {
            snprintf(page->row_title_cached[i], sizeof(page->row_title_cached[i]), "%s", tr->title);
            char row_txt[72];
            snprintf(row_txt, sizeof(row_txt), "%02u. %s", (unsigned)(i + 1u), page->row_title_cached[i]);
            lv_label_set_text(page->track_titles[i], row_txt);
        }

        if (first || page->row_dur_cached[i] != tr->duration_sec) {
            page->row_dur_cached[i] = tr->duration_sec;
            if (tr->duration_sec > 0u) {
                char dur[12];
                fmt_mmss(tr->duration_sec, dur, sizeof(dur));
                lv_label_set_text(page->track_durs[i], dur);
            } else {
                lv_label_set_text(page->track_durs[i], "");
            }
        }

        if (first || page->row_fav_cached[i] != tr->favorite) {
            page->row_fav_cached[i] = tr->favorite;
            apply_fav_btn_style(page->track_fav_btns[i], page->track_fav_lbls[i], tr->favorite);
        }
    }

    for (uint8_t i = cnt; i < CPET_MUSIC_MAX_TRACKS; ++i) {
        if (page->track_rows[i] && (first || page->row_vis_cached[i])) {
            lv_obj_add_flag(page->track_rows[i], LV_OBJ_FLAG_HIDDEN);
            page->row_vis_cached[i] = false;
        }
    }

    page->buf_cached = m->music_buffer_pct;
    page->track_count_cached = cnt;
    page->track_idx_cached = m->music_track_idx;
    page->cache_valid = true;
}
