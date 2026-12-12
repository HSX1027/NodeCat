/**
 * @file page_radar.c
 * @brief CyberPet OS 2.0 默认应用：寻伴雷达（410x502 大圆角安全区纯 LVGL 矢量绘制）
 */
#include "ui_pages.h"
#include "ui_theme_ds.h"
#include "cpet_lvgl_alloc.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define RADAR_BOX_SIZE   224
#define RADAR_CENTER_XY  (RADAR_BOX_SIZE / 2)
#define RADAR_MAX_R_PX   88

static const uint32_t s_peer_colors[CPET_RADAR_MAX_PEERS] = {
    CPET_COL_MINT,
    CPET_COL_AMBER,
    CPET_COL_CORAL,
    CPET_COL_PURPLE,
    CPET_COL_CYAN,
    0x60A5FA,
    0xF472B6,
    0xA3E635,
};

struct cpet_page_radar {
    lv_obj_t *root;
    cpet_app_header_t header;

    lv_obj_t *radar_box;
    lv_obj_t *lbl_range;
    lv_obj_t *peer_btns[CPET_RADAR_MAX_PEERS];
    lv_obj_t *peer_dots[CPET_RADAR_MAX_PEERS];
    lv_obj_t *peer_lbls[CPET_RADAR_MAX_PEERS];

    lv_obj_t *pill_fix;
    lv_obj_t *pill_pair;
    lv_obj_t *btn_cal1f;
    lv_obj_t *btn_sync;
    lv_obj_t *lbl_sync;
    lv_obj_t *lbl_gps_loc;

    lv_obj_t *card_peer;
    lv_obj_t *lbl_peer_name;
    lv_obj_t *lbl_peer_sas;
    lv_obj_t *lbl_peer_loc;
    lv_obj_t *btn_poke;
    lv_obj_t *lbl_event;

    uint8_t selected_idx;
    cpet_radar_state_t last_state;
    bool has_last_state;

    const cpet_ui_callbacks_t *cbs;
    cpet_nav_cb_t on_nav;
    void         *nav_ud;
};

typedef struct {
    cpet_page_radar_t *page;
    uint8_t idx;
} radar_peer_ctx_t;

static radar_peer_ctx_t s_peer_ctx[CPET_RADAR_MAX_PEERS];

static void utf8_trunc_chars(const char *src, char *dst, size_t cap, size_t max_chars)
{
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    size_t out = 0;
    size_t chars = 0;
    const unsigned char *s = (const unsigned char *)src;
    while (*s && chars < max_chars) {
        size_t clen = 1;
        if ((*s & 0x80u) == 0u) clen = 1;
        else if ((*s & 0xE0u) == 0xC0u) clen = 2;
        else if ((*s & 0xF0u) == 0xE0u) clen = 3;
        else if ((*s & 0xF8u) == 0xF0u) clen = 4;
        if (out + clen >= cap) break;
        bool ok = true;
        for (size_t k = 0; k < clen; k++) {
            if (s[k] == '\0') { ok = false; break; }
        }
        if (!ok) break;
        memcpy(dst + out, s, clen);
        out += clen;
        s += clen;
        chars++;
    }
    dst[out] = '\0';
}

static void format_dist_str(float dist_m, char *buf, size_t cap)
{
    if (dist_m < 0.0f) {
        snprintf(buf, cap, "--");
    } else if (dist_m < 1000.0f) {
        snprintf(buf, cap, "%.0fm", (double)dist_m);
    } else {
        snprintf(buf, cap, "%.1fkm", (double)(dist_m / 1000.0f));
    }
}

static void refresh_selected_card(cpet_page_radar_t *p)
{
    if (!p) return;
    const cpet_radar_state_t *st = &p->last_state;
    uint8_t cnt = st->peer_count;
    if (cnt > CPET_RADAR_MAX_PEERS) cnt = CPET_RADAR_MAX_PEERS;

    if (cnt == 0) {
        lv_label_set_text(p->lbl_peer_name, "暂无好友");
        lv_obj_set_width(p->lbl_peer_name, 224);
        lv_obj_add_flag(p->lbl_peer_sas, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(p->lbl_peer_loc, "点击配对码添加校园伙伴");
        lv_obj_add_flag(p->btn_poke, LV_OBJ_FLAG_HIDDEN);
    } else {
        if (p->selected_idx >= cnt) p->selected_idx = 0;
        const cpet_radar_peer_t *pr = &st->peers[p->selected_idx];

        lv_label_set_text(p->lbl_peer_name, pr->pet_name[0] ? pr->pet_name : pr->device_id);
        if (pr->sas_code[0] != '\0') {
            char sas_buf[24];
            snprintf(sas_buf, sizeof(sas_buf), "安全码:%s", pr->sas_code);
            lv_obj_set_width(p->lbl_peer_name, 130);
            lv_label_set_text(p->lbl_peer_sas, sas_buf);
            lv_obj_clear_flag(p->lbl_peer_sas, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_set_width(p->lbl_peer_name, 224);
            lv_obj_add_flag(p->lbl_peer_sas, LV_OBJ_FLAG_HIDDEN);
        }

        char loc_buf[64];
        if (pr->online && pr->dist_m >= 0.0f) {
            char dbuf[20];
            format_dist_str(pr->dist_m, dbuf, sizeof(dbuf));
            if (pr->place_label[0]) {
                snprintf(loc_buf, sizeof(loc_buf), "%s / %s%s",
                         pr->place_label,
                         dbuf,
                         pr->is_cached ? " (缓存)" : "");
            } else {
                snprintf(loc_buf, sizeof(loc_buf), "%s %s%s",
                         pr->bearing_dir[0] ? pr->bearing_dir : "附近",
                         dbuf,
                         pr->is_cached ? " (缓存)" : "");
            }
        } else if (pr->online && pr->place_label[0]) {
            snprintf(loc_buf, sizeof(loc_buf), "%s / 等待坐标", pr->place_label);
        } else if (pr->online) {
            snprintf(loc_buf, sizeof(loc_buf), "在线 / 等待坐标");
        } else {
            snprintf(loc_buf, sizeof(loc_buf), "离线 / 暂未共享");
        }
        lv_label_set_text(p->lbl_peer_loc, loc_buf);
        lv_obj_clear_flag(p->btn_poke, LV_OBJ_FLAG_HIDDEN);
    }

    for (uint8_t i = 0; i < CPET_RADAR_MAX_PEERS; i++) {
        bool sel = (i == p->selected_idx && i < cnt);
        lv_obj_set_style_border_width(p->peer_dots[i], sel ? 2 : 1, 0);
        lv_obj_set_style_border_color(p->peer_dots[i],
            lv_color_hex(sel ? CPET_COL_TEXT_PRIMARY : CPET_COL_BG), 0);
        lv_obj_set_style_shadow_opa(p->peer_dots[i], sel ? LV_OPA_80 : LV_OPA_30, 0);
        lv_obj_set_style_text_color(p->peer_lbls[i],
            lv_color_hex(sel ? CPET_COL_TEXT_PRIMARY : CPET_COL_TEXT_SECOND), 0);
    }
}

static void on_back_click(lv_event_t *e)
{
    cpet_page_radar_t *p = (cpet_page_radar_t *)lv_event_get_user_data(e);
    if (p && p->on_nav) p->on_nav(CPET_OS_VIEW_DESKTOP, 0, p->nav_ud);
}

static void on_privacy_click(lv_event_t *e)
{
    cpet_page_radar_t *p = (cpet_page_radar_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_radar_cycle_privacy) {
        p->cbs->on_radar_cycle_privacy(p->cbs->user_data);
    }
}

static void on_pair_click(lv_event_t *e)
{
    cpet_page_radar_t *p = (cpet_page_radar_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_radar_refresh_pair) {
        p->cbs->on_radar_refresh_pair(p->cbs->user_data);
    }
}

static void on_sync_click(lv_event_t *e)
{
    cpet_page_radar_t *p = (cpet_page_radar_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_radar_sync_now) {
        p->cbs->on_radar_sync_now(p->cbs->user_data);
    }
}

static void on_cal1f_click(lv_event_t *e)
{
    cpet_page_radar_t *p = (cpet_page_radar_t *)lv_event_get_user_data(e);
    if (p && p->cbs && p->cbs->on_radar_baro_cal_1f) {
        p->cbs->on_radar_baro_cal_1f(p->cbs->user_data);
    }
}

static void on_poke_click(lv_event_t *e)
{
    cpet_page_radar_t *p = (cpet_page_radar_t *)lv_event_get_user_data(e);
    if (!p || !p->has_last_state || p->last_state.peer_count == 0) return;
    uint8_t idx = p->selected_idx;
    if (idx >= p->last_state.peer_count) idx = 0;
    const char *pid = p->last_state.peers[idx].device_id;
    if (pid[0] && p->cbs && p->cbs->on_radar_poke) {
        p->cbs->on_radar_poke(pid, p->cbs->user_data);
    }
}

static void on_peer_click(lv_event_t *e)
{
    radar_peer_ctx_t *ctx = (radar_peer_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->page) return;
    ctx->page->selected_idx = ctx->idx;
    refresh_selected_card(ctx->page);
}

static lv_obj_t *create_radar_ring(lv_obj_t *parent, lv_coord_t d, uint32_t col, lv_opa_t opa)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, d, d);
    lv_obj_set_style_radius(r, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_set_style_border_color(r, lv_color_hex(col), 0);
    lv_obj_set_style_border_opa(r, opa, 0);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(r);
    return r;
}

cpet_page_radar_t *cpet_page_radar_create(lv_obj_t *parent,
                                          const cpet_ui_callbacks_t *cbs,
                                          cpet_nav_cb_t on_nav,
                                          void *nav_ud)
{
    cpet_page_radar_t *p = (cpet_page_radar_t *)cpet_lv_malloc(sizeof(*p));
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

    /* 1. 顶栏：← 返回 + "找朋友" + 4 级隐私切换胶囊 */
    cpet_ds_create_app_header(
        p->root, "找朋友", "模糊", CPET_COL_CYAN, false,
        on_back_click, on_privacy_click, p, &p->header);

    /* 2. 中央雷达区（纯 LVGL 轻量矢量，y=52..296，x=83..327） */
    p->radar_box = lv_obj_create(p->root);
    lv_obj_remove_style_all(p->radar_box);
    lv_obj_set_size(p->radar_box, RADAR_BOX_SIZE, RADAR_BOX_SIZE);
    lv_obj_set_pos(p->radar_box, (CPET_SCREEN_W - RADAR_BOX_SIZE) / 2, 52);
    lv_obj_set_style_radius(p->radar_box, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(p->radar_box, lv_color_hex(0x0B1220), 0);
    lv_obj_set_style_bg_opa(p->radar_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(p->radar_box, 1, 0);
    lv_obj_set_style_border_color(p->radar_box, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_border_opa(p->radar_box, LV_OPA_40, 0);
    lv_obj_set_style_shadow_width(p->radar_box, 0, 0);
    lv_obj_clear_flag(p->radar_box, LV_OBJ_FLAG_SCROLLABLE);

    /* 同心距离环 */
    create_radar_ring(p->radar_box, 206, CPET_COL_CYAN, LV_OPA_30);
    create_radar_ring(p->radar_box, 138, CPET_COL_BORDER, LV_OPA_80);
    create_radar_ring(p->radar_box, 70, CPET_COL_BORDER, LV_OPA_60);

    /* 十字准线 */
    lv_obj_t *h_line = lv_obj_create(p->radar_box);
    lv_obj_remove_style_all(h_line);
    lv_obj_set_size(h_line, 206, 1);
    lv_obj_set_style_bg_color(h_line, lv_color_hex(CPET_COL_BORDER), 0);
    lv_obj_set_style_bg_opa(h_line, LV_OPA_50, 0);
    lv_obj_center(h_line);

    lv_obj_t *v_line = lv_obj_create(p->radar_box);
    lv_obj_remove_style_all(v_line);
    lv_obj_set_size(v_line, 1, 206);
    lv_obj_set_style_bg_color(v_line, lv_color_hex(CPET_COL_BORDER), 0);
    lv_obj_set_style_bg_opa(v_line, LV_OPA_50, 0);
    lv_obj_center(v_line);

    /* N/E/S/W 方向标记 */
    const char *dirs[4] = { "N", "E", "S", "W" };
    const lv_align_t dir_aligns[4] = {
        LV_ALIGN_TOP_MID, LV_ALIGN_RIGHT_MID, LV_ALIGN_BOTTOM_MID, LV_ALIGN_LEFT_MID
    };
    const lv_coord_t dir_ox[4] = { 0, -5, 0, 5 };
    const lv_coord_t dir_oy[4] = { 3, 0, -3, 0 };
    for (int i = 0; i < 4; i++) {
        lv_obj_t *dl = lv_label_create(p->radar_box);
        lv_obj_set_style_text_font(dl, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(dl,
            lv_color_hex(i == 0 ? CPET_COL_CYAN : CPET_COL_TEXT_MUTED), 0);
        lv_label_set_text(dl, dirs[i]);
        lv_obj_align(dl, dir_aligns[i], dir_ox[i], dir_oy[i]);
    }

    /* 量程标尺角标（位于雷达右上方安全区 x=326, y=56） */
    p->lbl_range = lv_label_create(p->root);
    lv_obj_set_style_text_font(p->lbl_range, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_range, lv_color_hex(CPET_COL_CYAN), 0);
    lv_label_set_text(p->lbl_range, "100m");
    lv_obj_set_pos(p->lbl_range, 332, 58);

    /* 中心本机光点 */
    lv_obj_t *self_halo = lv_obj_create(p->radar_box);
    lv_obj_remove_style_all(self_halo);
    lv_obj_set_size(self_halo, 24, 24);
    lv_obj_set_style_radius(self_halo, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(self_halo, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_bg_opa(self_halo, LV_OPA_20, 0);
    lv_obj_clear_flag(self_halo, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(self_halo);

    lv_obj_t *self_dot = lv_obj_create(p->radar_box);
    lv_obj_remove_style_all(self_dot);
    lv_obj_set_size(self_dot, 10, 10);
    lv_obj_set_style_radius(self_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(self_dot, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_set_style_bg_opa(self_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(self_dot, 2, 0);
    lv_obj_set_style_border_color(self_dot, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_obj_clear_flag(self_dot, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(self_dot);

    /* 最多 8 个好友光点与标签 */
    for (uint8_t i = 0; i < CPET_RADAR_MAX_PEERS; i++) {
        lv_obj_t *btn = lv_obj_create(p->radar_box);
        lv_obj_remove_style_all(btn);
        lv_obj_set_size(btn, 28, 28);
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
        lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *dot = lv_obj_create(btn);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 12, 12);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(s_peer_colors[i]), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(dot, 1, 0);
        lv_obj_set_style_border_color(dot, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
        lv_obj_set_style_shadow_width(dot, 0, 0);
        lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(dot);

        lv_obj_t *lbl = lv_label_create(p->radar_box);
        lv_obj_set_style_text_font(lbl, CPET_FONT_16, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(CPET_COL_TEXT_SECOND), 0);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(lbl, 96);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_clear_flag(lbl, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(lbl, LV_OBJ_FLAG_HIDDEN);

        s_peer_ctx[i].page = p;
        s_peer_ctx[i].idx = i;
        lv_obj_add_event_cb(btn, on_peer_click, LV_EVENT_CLICKED, &s_peer_ctx[i]);

        p->peer_btns[i] = btn;
        p->peer_dots[i] = dot;
        p->peer_lbls[i] = lbl;
    }

    /* 2b. GPS 与建筑楼层清晰状态条 (y=278..300, x=26..384) */
    p->lbl_gps_loc = lv_label_create(p->root);
    lv_obj_set_style_text_font(p->lbl_gps_loc, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_gps_loc, lv_color_hex(CPET_COL_AMBER), 0);
    lv_label_set_long_mode(p->lbl_gps_loc, LV_LABEL_LONG_DOT);
    lv_obj_set_width(p->lbl_gps_loc, 358);
    lv_obj_set_style_text_align(p->lbl_gps_loc, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(p->lbl_gps_loc, "无GPS(0星) / 待定位");
    lv_obj_set_pos(p->lbl_gps_loc, 26, 279);

    /* 3. 中段状态条 (y=302..336, x=26..384) */
    lv_obj_t *mid_bar = lv_obj_create(p->root);
    cpet_ds_make_container(mid_bar);
    lv_obj_set_size(mid_bar, 358, 34);
    lv_obj_set_pos(mid_bar, 26, 302);
    lv_obj_set_flex_flow(mid_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(mid_bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    p->pill_fix = cpet_ds_create_pill(mid_bar, "搜星中", CPET_COL_AMBER, CPET_COL_AMBER, LV_OPA_20);

    p->pill_pair = cpet_ds_create_pill(mid_bar, "配对 ------", CPET_COL_CYAN, CPET_COL_CYAN, LV_OPA_20);
    lv_obj_add_flag(p->pill_pair, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(p->pill_pair, on_pair_click, LV_EVENT_CLICKED, p);

    p->btn_cal1f = cpet_ds_create_button(
        mid_bar, "标定1F", 68, 28,
        CPET_COL_CYAN_DARK, CPET_COL_CYAN, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(p->btn_cal1f, CPET_RADIUS_PILL, 0);
    lv_obj_set_style_border_width(p->btn_cal1f, 1, 0);
    lv_obj_set_style_border_color(p->btn_cal1f, lv_color_hex(CPET_COL_CYAN), 0);
    lv_obj_add_event_cb(p->btn_cal1f, on_cal1f_click, LV_EVENT_CLICKED, p);

    p->btn_sync = cpet_ds_create_button(
        mid_bar, "同步", 54, 28,
        CPET_COL_ELEVATED, CPET_COL_TEXT_PRIMARY, CPET_FONT_16, &p->lbl_sync);
    lv_obj_set_style_radius(p->btn_sync, CPET_RADIUS_PILL, 0);
    lv_obj_add_event_cb(p->btn_sync, on_sync_click, LV_EVENT_CLICKED, p);

    /* 4. 底栏好友卡 (y=342..454, x=28..382, radius=26 避开 R=112 底角) */
    p->card_peer = cpet_ds_create_glass_card(p->root, 354, 112, LV_OPA_80);
    lv_obj_set_style_radius(p->card_peer, 26, 0);
    lv_obj_set_style_pad_all(p->card_peer, 14, 0);
    lv_obj_set_pos(p->card_peer, 28, 342);

    p->lbl_peer_name = lv_label_create(p->card_peer);
    lv_obj_set_style_text_font(p->lbl_peer_name, CPET_FONT_20, 0);
    lv_obj_set_style_text_color(p->lbl_peer_name, lv_color_hex(CPET_COL_TEXT_PRIMARY), 0);
    lv_label_set_long_mode(p->lbl_peer_name, LV_LABEL_LONG_DOT);
    lv_obj_set_width(p->lbl_peer_name, 224);
    lv_label_set_text(p->lbl_peer_name, "暂无好友");
    lv_obj_set_pos(p->lbl_peer_name, 0, -2);

    p->lbl_peer_sas = lv_label_create(p->card_peer);
    lv_obj_set_style_text_font(p->lbl_peer_sas, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_peer_sas, lv_color_hex(CPET_COL_MINT), 0);
    lv_label_set_long_mode(p->lbl_peer_sas, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(p->lbl_peer_sas, 98);
    lv_label_set_text(p->lbl_peer_sas, "");
    lv_obj_set_pos(p->lbl_peer_sas, 136, 1);
    lv_obj_add_flag(p->lbl_peer_sas, LV_OBJ_FLAG_HIDDEN);

    p->lbl_peer_loc = lv_label_create(p->card_peer);
    lv_obj_set_style_text_font(p->lbl_peer_loc, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_peer_loc, lv_color_hex(CPET_COL_CYAN), 0);
    lv_label_set_long_mode(p->lbl_peer_loc, LV_LABEL_LONG_DOT);
    lv_obj_set_width(p->lbl_peer_loc, 224);
    lv_label_set_text(p->lbl_peer_loc, "点击配对码添加校园伙伴");
    lv_obj_set_pos(p->lbl_peer_loc, 0, 24);

    p->btn_poke = cpet_ds_create_button(
        p->card_peer, "拍一拍", 86, 36,
        CPET_COL_CORAL, CPET_COL_BG, CPET_FONT_16, NULL);
    lv_obj_set_style_radius(p->btn_poke, 18, 0);
    lv_obj_align(p->btn_poke, LV_ALIGN_TOP_RIGHT, 0, 2);
    lv_obj_add_event_cb(p->btn_poke, on_poke_click, LV_EVENT_CLICKED, p);
    lv_obj_add_flag(p->btn_poke, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *div = lv_obj_create(p->card_peer);
    lv_obj_remove_style_all(div);
    lv_obj_set_size(div, 324, 1);
    lv_obj_set_style_bg_color(div, lv_color_hex(CPET_COL_BORDER), 0);
    lv_obj_set_style_bg_opa(div, LV_OPA_60, 0);
    lv_obj_set_pos(div, 0, 52);

    p->lbl_event = lv_label_create(p->card_peer);
    lv_obj_set_style_text_font(p->lbl_event, CPET_FONT_16, 0);
    lv_obj_set_style_text_color(p->lbl_event, lv_color_hex(CPET_COL_AMBER), 0);
    lv_label_set_long_mode(p->lbl_event, LV_LABEL_LONG_DOT);
    lv_obj_set_width(p->lbl_event, 324);
    lv_label_set_text(p->lbl_event, "点击好友光点切换 / 点击配对码刷新");
    lv_obj_set_pos(p->lbl_event, 0, 60);

    return p;
}

void cpet_page_radar_update(cpet_page_radar_t *page, const cpet_ui_model_t *m)
{
    if (!page || !m) return;

    const cpet_radar_state_t *st = &m->radar;
    if (page->has_last_state && memcmp(&page->last_state, st, sizeof(*st)) == 0) {
        return;
    }
    page->last_state = *st;
    page->has_last_state = true;

    /* 1. 顶栏：标题显示本机当前位置（如 "教学楼A 3F" / "校外" / "待定位"） + 隐私模式胶囊 */
    lv_label_set_text(page->header.lbl_title, st->my_place[0] ? st->my_place : "找朋友");

    /* 1b. 清晰 GPS 星数 + 位置/楼层状态条 */
    if (page->lbl_gps_loc) {
        char gloc[64];
        const unsigned sats = (unsigned)(st->gps_sats ? st->gps_sats : st->sats);
        const char *place = st->my_place[0] ? st->my_place : "待定位";
        uint32_t gcol = CPET_COL_AMBER;
        if (st->privacy_mode == 0) {
            snprintf(gloc, sizeof(gloc), "定位已关闭 / %s", st->my_place[0] ? st->my_place : "隐私关闭");
            gcol = CPET_COL_TEXT_MUTED;
        } else if (st->gps_fix_live || st->fix_source == 1) {
            snprintf(gloc, sizeof(gloc), "GPS %u星 / %s", sats, place);
            gcol = CPET_COL_MINT;
        } else if (st->fix_source == 3) {
            snprintf(gloc, sizeof(gloc), "模拟坐标 / %s", place);
            gcol = CPET_COL_CYAN;
        } else {
            snprintf(gloc, sizeof(gloc), "无GPS(%u星) / %s", sats, place);
            gcol = (st->fix_source == 2) ? CPET_COL_CYAN : CPET_COL_AMBER;
        }
        lv_label_set_text(page->lbl_gps_loc, gloc);
        lv_obj_set_style_text_color(page->lbl_gps_loc, lv_color_hex(gcol), 0);
    }

    const char *priv_txt = "模糊";
    uint32_t priv_col = CPET_COL_CYAN;
    switch (st->privacy_mode) {
        case 3: priv_txt = "精确"; priv_col = CPET_COL_MINT; break;
        case 2: priv_txt = "模糊"; priv_col = CPET_COL_CYAN; break;
        case 1: priv_txt = "隐身"; priv_col = CPET_COL_PURPLE; break;
        case 0:
        default: priv_txt = "关闭"; priv_col = CPET_COL_TEXT_MUTED; break;
    }
    cpet_ds_update_pill(page->header.right_pill, priv_txt, priv_col);
    lv_obj_set_style_bg_color(page->header.right_pill, lv_color_hex(priv_col), 0);

    /* 2. 定位来源胶囊 */
    char fix_buf[32];
    uint32_t fix_col = CPET_COL_TEXT_MUTED;
    switch (st->fix_source) {
        case 1:
            if (st->baro_calibrated && st->my_floor != 0)
                snprintf(fix_buf, sizeof(fix_buf), "卫星x%u %dF", (unsigned)st->sats, (int)st->my_floor);
            else
                snprintf(fix_buf, sizeof(fix_buf), "卫星x%u", (unsigned)st->sats);
            fix_col = CPET_COL_MINT;
            break;
        case 2:
            if (st->baro_calibrated && st->my_floor != 0)
                snprintf(fix_buf, sizeof(fix_buf), "缓存 %dF", (int)st->my_floor);
            else
                snprintf(fix_buf, sizeof(fix_buf), "室内缓存");
            fix_col = CPET_COL_AMBER;
            break;
        case 3:
            snprintf(fix_buf, sizeof(fix_buf), "模拟坐标");
            fix_col = CPET_COL_CYAN;
            break;
        case 0:
            snprintf(fix_buf, sizeof(fix_buf), "已关闭");
            fix_col = CPET_COL_TEXT_MUTED;
            break;
        case 4:
        default:
            if (st->baro_calibrated && st->my_floor != 0)
                snprintf(fix_buf, sizeof(fix_buf), "搜星 %dF", (int)st->my_floor);
            else
                snprintf(fix_buf, sizeof(fix_buf), "搜星中");
            fix_col = CPET_COL_AMBER;
            break;
    }
    cpet_ds_update_pill(page->pill_fix, fix_buf, fix_col);
    lv_obj_set_style_bg_color(page->pill_fix, lv_color_hex(fix_col), 0);

    /* 3. 配对码胶囊 */
    char pair_buf[24];
    if (st->pair_code[0]) {
        snprintf(pair_buf, sizeof(pair_buf), "配对 %s", st->pair_code);
    } else {
        snprintf(pair_buf, sizeof(pair_buf), "生成配对码");
    }
    cpet_ds_update_pill(page->pill_pair, pair_buf, CPET_COL_CYAN);

    /* 4. 同步按钮态 */
    lv_label_set_text(page->lbl_sync, st->syncing ? "同步中" : "同步");

    /* 5. 计算雷达量程（100m / 1km / 10km） */
    uint8_t cnt = st->peer_count;
    if (cnt > CPET_RADAR_MAX_PEERS) cnt = CPET_RADAR_MAX_PEERS;

    float max_dist = 0.0f;
    for (uint8_t i = 0; i < cnt; i++) {
        if (st->peers[i].active && st->peers[i].online && st->peers[i].dist_m > max_dist) {
            max_dist = st->peers[i].dist_m;
        }
    }
    float range_m = 100.0f;
    const char *range_txt = "100m";
    if (max_dist > 1000.0f) {
        range_m = 10000.0f;
        range_txt = "10km";
    } else if (max_dist > 100.0f) {
        range_m = 1000.0f;
        range_txt = "1km";
    }
    lv_label_set_text(page->lbl_range, range_txt);

    /* 6. 更新最多 8 个好友光点与昵称/距离标签 */
    for (uint8_t i = 0; i < CPET_RADAR_MAX_PEERS; i++) {
        if (i >= cnt || !st->peers[i].active) {
            lv_obj_add_flag(page->peer_btns[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(page->peer_lbls[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const cpet_radar_peer_t *pr = &st->peers[i];

        float r_px = (float)RADAR_MAX_R_PX;
        double rad = ((double)i * (360.0 / (double)CPET_RADAR_MAX_PEERS)) * (M_PI / 180.0);
        if (pr->online && pr->dist_m >= 0.0f) {
            float frac = pr->dist_m / range_m;
            if (frac > 1.0f) frac = 1.0f;
            if (frac < 0.08f && pr->dist_m > 0.5f) frac = 0.08f;
            r_px = frac * (float)RADAR_MAX_R_PX;
            rad = (double)pr->bearing_deg * (M_PI / 180.0);
        }

        int32_t cx = RADAR_CENTER_XY + (int32_t)lround(sin(rad) * r_px);
        int32_t cy = RADAR_CENTER_XY - (int32_t)lround(cos(rad) * r_px);

        uint32_t dot_col = pr->online ? s_peer_colors[i] : CPET_COL_TEXT_MUTED;
        lv_obj_set_style_bg_color(page->peer_dots[i], lv_color_hex(dot_col), 0);
        lv_obj_set_style_shadow_color(page->peer_dots[i], lv_color_hex(dot_col), 0);

        lv_obj_set_pos(page->peer_btns[i], cx - 14, cy - 14);
        lv_obj_clear_flag(page->peer_btns[i], LV_OBJ_FLAG_HIDDEN);

        char tag[48];
        char name_short[16];
        utf8_trunc_chars(pr->pet_name[0] ? pr->pet_name : pr->device_id, name_short, sizeof(name_short), 3);
        if (pr->online && pr->place_label[0]) {
            char place_short[24];
            utf8_trunc_chars(pr->place_label, place_short, sizeof(place_short), 6);
            snprintf(tag, sizeof(tag), "%s %s", name_short, place_short);
        } else if (pr->online && pr->dist_m >= 0.0f) {
            char dbuf[16];
            format_dist_str(pr->dist_m, dbuf, sizeof(dbuf));
            snprintf(tag, sizeof(tag), "%s %s", name_short, dbuf);
        } else {
            snprintf(tag, sizeof(tag), "%s", name_short);
        }
        lv_label_set_text(page->peer_lbls[i], tag);

        int32_t lx = cx - 48;
        if (lx < 4) lx = 4;
        if (lx > RADAR_BOX_SIZE - 100) lx = RADAR_BOX_SIZE - 100;
        int32_t ly = (cy > RADAR_BOX_SIZE - 34) ? (cy - 26) : (cy + 10);
        lv_obj_set_pos(page->peer_lbls[i], lx, ly);
        lv_obj_clear_flag(page->peer_lbls[i], LV_OBJ_FLAG_HIDDEN);
    }

    /* 7. 更新底栏选中好友卡与事件提示条 */
    refresh_selected_card(page);
    if (st->event_hint[0]) {
        lv_label_set_text(page->lbl_event, st->event_hint);
    } else if (st->last_event_msg[0]) {
        lv_label_set_text(page->lbl_event, st->last_event_msg);
    } else {
        lv_label_set_text(page->lbl_event, "点击好友光点切换 / 点击配对码刷新");
    }
}
