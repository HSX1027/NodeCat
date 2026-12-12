/**
 * @file ui_lvgl_app.c
 * @brief CyberPet OS 2.0 LVGL 8.4 统一产品 UI 主入口（双主屏 1x2 Tileview + 全屏应用层 + 欢迎页 + 锁屏浮层）
 */
#include "ui_lvgl_app.h"
#include "ui_theme_ds.h"
#include "ui_pages.h"
#include "cpet_boot_anim.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    lv_obj_t *scr;
    lv_obj_t *tileview;
    lv_obj_t *tiles[2];

    lv_obj_t *app_layer;
    lv_obj_t *app_slots[7]; /* 0:IDE, 1:WP, 2:MUSIC, 3:SETTINGS, 4:STATUS, 5:PET_SPACE, 6:RADAR */

    cpet_page_welcome_t   *welcome;
    cpet_page_companion_t *companion;
    cpet_page_desktop_t   *desktop;
    cpet_page_ai_lab_t    *ai_lab;
    cpet_page_wallpaper_t *wallpaper;
    cpet_page_music_t     *music;
    cpet_page_settings_t  *settings;
    cpet_page_status_t    *status;
    cpet_page_home_t           *pet_space;
    cpet_page_radar_t          *radar;
    cpet_overlay_skill_stage_t *skill_stage;
    cpet_overlay_lock_t        *overlay;
    cpet_overlay_poke_t        *poke_overlay;

    cpet_boot_anim_t      *boot_anim;
    bool                   boot_anim_dismissed;
    cpet_boot_pref_t       boot_pref;

    cpet_ui_callbacks_t    cbs;
    cpet_os_view_t         cur_view;
    cpet_page_id_t         cur_page;
} cpet_ui_app_ctx_t;

static cpet_ui_app_ctx_t s_app;
#ifdef ESP_PLATFORM
#include "esp_attr.h"
static EXT_RAM_BSS_ATTR cpet_ui_model_t s_last_model;
#else
static cpet_ui_model_t s_last_model;
#endif
static bool s_has_last_model = false;

static void refresh_active_page(const cpet_ui_model_t *model)
{
    if (!model) return;
    if (s_app.app_layer && !lv_obj_has_flag(s_app.app_layer, LV_OBJ_FLAG_HIDDEN)) {
        switch (s_app.cur_view) {
            case CPET_OS_VIEW_IDE_SESSIONS:
            case CPET_OS_VIEW_IDE_DEBUG:
                cpet_page_ai_lab_update(s_app.ai_lab, model);
                break;
            case CPET_OS_VIEW_WALLPAPER:
                cpet_page_wallpaper_update(s_app.wallpaper, model);
                break;
            case CPET_OS_VIEW_MUSIC:
                cpet_page_music_update(s_app.music, model);
                break;
            case CPET_OS_VIEW_SETTINGS:
                cpet_page_settings_update(s_app.settings, model);
                break;
            case CPET_OS_VIEW_STATUS:
                cpet_page_status_update(s_app.status, model);
                break;
            case CPET_OS_VIEW_PET_SPACE:
                cpet_page_home_update(s_app.pet_space, model);
                break;
            case CPET_OS_VIEW_RADAR:
                cpet_page_radar_update(s_app.radar, model);
                break;
            default:
                break;
        }
        return;
    }

    lv_obj_t *act = s_app.tileview ? lv_tileview_get_tile_act(s_app.tileview) : NULL;
    if (act == s_app.tiles[0] || (!act && s_app.cur_view == CPET_OS_VIEW_COMPANION)) {
        cpet_page_companion_update(s_app.companion, model);
    } else if (act == s_app.tiles[1] || (!act && s_app.cur_view == CPET_OS_VIEW_DESKTOP)) {
        cpet_page_desktop_update(s_app.desktop, model);
    }
}

static void destroy_boot_anim_async(void *ud)
{
    cpet_boot_anim_t *anim = (cpet_boot_anim_t *)ud;
    if (!anim) return;
    cpet_boot_anim_destroy(anim);
    free(anim);
}

static void stop_boot_anim_safe(void)
{
    if (!s_app.boot_anim) return;
    cpet_boot_anim_t *done = s_app.boot_anim;
    s_app.boot_anim = NULL;
    if (done->timer) {
        lv_timer_del(done->timer);
        done->timer = NULL;
    }
    if (done->root && lv_obj_is_valid(done->root)) {
        lv_obj_add_flag(done->root, LV_OBJ_FLAG_HIDDEN);
    }
    lv_async_call(destroy_boot_anim_async, done);
}

static void on_boot_anim_complete(cpet_boot_mode_t mode, cpet_boot_pref_t pref, void *ud)
{
    LV_UNUSED(ud);
    s_app.boot_pref = pref;
    s_app.boot_anim_dismissed = true;
    stop_boot_anim_safe();
    if (mode == CPET_BOOT_MODE_FIRST_SETUP) {
        /* 首次开机动画结束/跳过后进入交互式 OOBE 网络配置向导（绝不直接跳过） */
        lv_obj_t *wroot = cpet_page_welcome_root(s_app.welcome);
        if (wroot) {
            lv_obj_clear_flag(wroot, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(wroot);
        }
        return;
    }
    if (s_app.cbs.on_welcome_enter) {
        s_app.cbs.on_welcome_enter(s_app.cbs.user_data);
    }
}

static void on_boot_pref_changed(cpet_boot_pref_t pref, void *ud)
{
    LV_UNUSED(ud);
    s_app.boot_pref = pref;
}

static void start_boot_anim(cpet_boot_mode_t mode)
{
    if (s_app.boot_anim || !s_app.scr) return;
    cpet_boot_anim_t *anim = (cpet_boot_anim_t *)calloc(1, sizeof(cpet_boot_anim_t));
    if (!anim) return;

    s_app.boot_anim = anim;
    cpet_boot_callbacks_t bcbs = {
        .on_complete = on_boot_anim_complete,
        .on_pref_changed = on_boot_pref_changed,
        .user_data = NULL,
    };
    cpet_boot_anim_init(anim, s_app.scr, mode, s_app.boot_pref, NULL, &bcbs, true);

    lv_obj_t *wroot = cpet_page_welcome_root(s_app.welcome);
    if (wroot && anim->root) {
        lv_obj_add_flag(wroot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_to_index(anim->root, (int32_t)lv_obj_get_index(wroot) + 1);
    }
}

static cpet_page_id_t view_to_legacy_page(cpet_os_view_t v)
{
    switch (v) {
        case CPET_OS_VIEW_MUSIC:        return CPET_PAGE_MUSIC;
        case CPET_OS_VIEW_IDE_SESSIONS:
        case CPET_OS_VIEW_IDE_DEBUG:    return CPET_PAGE_AI_LAB;
        case CPET_OS_VIEW_SETTINGS:
        case CPET_OS_VIEW_WALLPAPER:    return CPET_PAGE_SETTINGS;
        case CPET_OS_VIEW_STATUS:       return CPET_PAGE_STATUS;
        case CPET_OS_VIEW_COMPANION:
        case CPET_OS_VIEW_DESKTOP:
        case CPET_OS_VIEW_PET_SPACE:
        default:                        return CPET_PAGE_HOME;
    }
}

static uint8_t s_last_ide_debug_idx = 0xFFu;

static void on_nav_request(cpet_os_view_t target, int8_t arg, void *ud)
{
    LV_UNUSED(ud);
    if (target == CPET_OS_VIEW_IDE_SESSIONS) {
        if (s_app.cbs.on_ide_back) {
            s_app.cbs.on_ide_back(s_app.cbs.user_data);
        }
        cpet_page_ai_lab_set_view(s_app.ai_lab, false, 0);
    } else if (target == CPET_OS_VIEW_IDE_DEBUG) {
        s_last_ide_debug_idx = (uint8_t)arg;
        cpet_page_ai_lab_set_view(s_app.ai_lab, true, s_last_ide_debug_idx);
    }
    cpet_ui_set_os_view(target, false);
}

static void on_tileview_changed(lv_event_t *e)
{
    LV_UNUSED(e);
    lv_obj_t *act = lv_tileview_get_tile_act(s_app.tileview);
    if (act == s_app.tiles[0]) {
        s_app.cur_view = CPET_OS_VIEW_COMPANION;
    } else if (act == s_app.tiles[1]) {
        s_app.cur_view = CPET_OS_VIEW_DESKTOP;
    }
    s_app.cur_page = view_to_legacy_page(s_app.cur_view);
    if (s_has_last_model) {
        refresh_active_page(&s_last_model);
    }
    if (s_app.cbs.on_page_changed) {
        s_app.cbs.on_page_changed(s_app.cur_page, s_app.cbs.user_data);
    }
}

static lv_obj_t *create_app_slot(lv_obj_t *parent)
{
    lv_obj_t *slot = lv_obj_create(parent);
    cpet_ds_make_container(slot);
    lv_obj_set_size(slot, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_add_flag(slot, LV_OBJ_FLAG_HIDDEN);
    return slot;
}

void cpet_ui_init(lv_obj_t *parent,
                  const cpet_ui_model_t *initial_model,
                  const cpet_ui_callbacks_t *callbacks)
{
    memset(&s_app, 0, sizeof(s_app));
    if (callbacks) s_app.cbs = *callbacks;

    cpet_ds_init();

    s_app.scr = parent ? parent : lv_scr_act();
    lv_obj_remove_style_all(s_app.scr);
    lv_obj_add_style(s_app.scr, &g_cpet_ds.screen, 0);
    lv_obj_set_size(s_app.scr, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_clear_flag(s_app.scr, LV_OBJ_FLAG_SCROLLABLE);

    /* 1. 双主屏 1x2 水平滑屏 Tileview (0=陪伴对话, 1=应用桌面) */
    s_app.tileview = lv_tileview_create(s_app.scr);
    lv_obj_set_size(s_app.tileview, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_set_style_bg_color(s_app.tileview, lv_color_hex(CPET_COL_BG), 0);
    lv_obj_set_style_bg_opa(s_app.tileview, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(s_app.tileview, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_app.tileview, on_tileview_changed, LV_EVENT_VALUE_CHANGED, NULL);

    for (uint8_t i = 0; i < 2; i++) {
        s_app.tiles[i] = lv_tileview_add_tile(s_app.tileview, i, 0, LV_DIR_HOR);
        lv_obj_set_style_bg_opa(s_app.tiles[i], LV_OPA_TRANSP, 0);
        lv_obj_clear_flag(s_app.tiles[i], LV_OBJ_FLAG_SCROLLABLE);
    }

    s_app.companion = cpet_page_companion_create(s_app.tiles[0], &s_app.cbs);
    s_app.desktop   = cpet_page_desktop_create(s_app.tiles[1], &s_app.cbs, on_nav_request, NULL);

    /* 2. 全屏应用容器层（点桌面卡片打开，点 ← 返回桌面） */
    s_app.app_layer = lv_obj_create(s_app.scr);
    cpet_ds_make_container(s_app.app_layer);
    lv_obj_set_size(s_app.app_layer, CPET_SCREEN_W, CPET_SCREEN_H);
    lv_obj_add_flag(s_app.app_layer, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < 7; i++) {
        s_app.app_slots[i] = create_app_slot(s_app.app_layer);
    }

    s_app.ai_lab    = cpet_page_ai_lab_create(s_app.app_slots[0], &s_app.cbs, on_nav_request, NULL);
    s_app.wallpaper = cpet_page_wallpaper_create(s_app.app_slots[1], &s_app.cbs, on_nav_request, NULL);
    s_app.music     = cpet_page_music_create(s_app.app_slots[2], &s_app.cbs, on_nav_request, NULL);
    s_app.settings  = cpet_page_settings_create(s_app.app_slots[3], &s_app.cbs, on_nav_request, NULL);
    s_app.status    = cpet_page_status_create(s_app.app_slots[4], &s_app.cbs, on_nav_request, NULL);
    s_app.pet_space = cpet_page_home_create(s_app.app_slots[5], &s_app.cbs, on_nav_request, NULL);
    s_app.radar     = cpet_page_radar_create(s_app.app_slots[6], &s_app.cbs, on_nav_request, NULL);

    /* 3. 欢迎页（顶层，仅 show_welcome=true 时显示） */
    s_app.welcome = cpet_page_welcome_create(s_app.scr, &s_app.cbs);

    /* 3b. 实验微技能运行舞台浮层（位于应用与欢迎页之上、锁屏之下） */
    s_app.skill_stage = cpet_overlay_skill_stage_create(
        s_app.scr, s_app.cbs.on_skill_stage_stop, s_app.cbs.user_data);

    /* 4. 全屏锁屏与 USB-MSC 浮层（最顶层） */
    s_app.overlay = cpet_overlay_lock_create(s_app.scr, &s_app.cbs);

    /* 5. 全局拍一拍弹窗浮层（最高层，任意页面/锁屏均可弹出） */
    s_app.poke_overlay = cpet_overlay_poke_create(s_app.scr);

    if (initial_model) {
        cpet_ui_refresh(initial_model);
    }
}

void ui_lvgl_app_init(const cpet_ui_model_t *initial_model,
                      const cpet_ui_callbacks_t *callbacks)
{
    cpet_ui_init(NULL, initial_model, callbacks);
}

void cpet_ui_refresh(const cpet_ui_model_t *model)
{
    if (!model) return;
    s_last_model = *model;
    s_has_last_model = true;
    refresh_active_page(model);

    if (model->show_welcome) {
        if (!s_app.boot_anim && !s_app.boot_anim_dismissed) {
            start_boot_anim(CPET_BOOT_MODE_FIRST_SETUP);
        }
        if (s_app.boot_anim) {
            lv_obj_t *wroot = cpet_page_welcome_root(s_app.welcome);
            if (wroot) lv_obj_add_flag(wroot, LV_OBJ_FLAG_HIDDEN);
        } else {
            cpet_page_welcome_update(s_app.welcome, model);
        }
    } else {
        if (s_app.boot_anim) {
            s_app.boot_anim_dismissed = true;
            stop_boot_anim_safe();
        }
        cpet_page_welcome_update(s_app.welcome, model);
    }

    cpet_overlay_lock_update(s_app.overlay, model);
}

void cpet_ui_trigger_boot_anim(bool first_setup)
{
    s_app.boot_anim_dismissed = false;
    stop_boot_anim_safe();
    start_boot_anim(first_setup ? CPET_BOOT_MODE_FIRST_SETUP : CPET_BOOT_MODE_NORMAL_LOCK);
}

void cpet_ui_replay_oobe(void)
{
    s_app.boot_anim_dismissed = false;
    stop_boot_anim_safe();
    start_boot_anim(CPET_BOOT_MODE_FIRST_SETUP);
}

bool cpet_ui_is_boot_anim_active(void)
{
    return s_app.boot_anim != NULL;
}

void cpet_ui_show_poke_overlay(const char *sender_name,
                                uint8_t screen_style,
                                uint32_t accent_rgb,
                                const char *custom_text)
{
    if (!s_app.poke_overlay) return;
    cpet_overlay_poke_show(s_app.poke_overlay, sender_name, screen_style, accent_rgb, custom_text);
}

void cpet_ui_update_skill_stage(const cpet_skill_stage_state_t *state)
{
    if (!s_app.skill_stage || !state) return;
    cpet_overlay_skill_stage_update(s_app.skill_stage, state);
}

void cpet_ui_hide_skill_stage(void)
{
    if (!s_app.skill_stage) return;
    cpet_overlay_skill_stage_hide(s_app.skill_stage);
}

void cpet_ui_set_os_view(cpet_os_view_t view, bool anim)
{
    s_app.cur_view = view;
    s_app.cur_page = view_to_legacy_page(view);

    for (int i = 0; i < 7; i++) {
        lv_obj_add_flag(s_app.app_slots[i], LV_OBJ_FLAG_HIDDEN);
    }

    if (view == CPET_OS_VIEW_COMPANION || view == CPET_OS_VIEW_DESKTOP) {
        lv_obj_add_flag(s_app.app_layer, LV_OBJ_FLAG_HIDDEN);
        uint32_t tid = (view == CPET_OS_VIEW_DESKTOP) ? 1u : 0u;
        lv_obj_set_tile_id(s_app.tileview, tid, 0, anim ? LV_ANIM_ON : LV_ANIM_OFF);
    } else {
        /* 确保后台 Tileview 停留在桌面（第2屏），点击 ← 即无缝回到桌面 */
        lv_obj_set_tile_id(s_app.tileview, 1, 0, LV_ANIM_OFF);
        lv_obj_clear_flag(s_app.app_layer, LV_OBJ_FLAG_HIDDEN);
        int slot = -1;
        switch (view) {
            case CPET_OS_VIEW_IDE_SESSIONS:
                cpet_page_ai_lab_set_view(s_app.ai_lab, false, 0);
                slot = 0;
                break;
            case CPET_OS_VIEW_IDE_DEBUG:
                cpet_page_ai_lab_set_view(s_app.ai_lab, true, s_last_ide_debug_idx);
                slot = 0;
                break;
            case CPET_OS_VIEW_WALLPAPER:
                slot = 1;
                break;
            case CPET_OS_VIEW_MUSIC:
                slot = 2;
                break;
            case CPET_OS_VIEW_SETTINGS:
                slot = 3;
                break;
            case CPET_OS_VIEW_STATUS:
                slot = 4;
                break;
            case CPET_OS_VIEW_PET_SPACE:
                slot = 5;
                break;
            case CPET_OS_VIEW_RADAR:
                slot = 6;
                break;
            default:
                break;
        }
        if (slot >= 0) {
            lv_obj_clear_flag(s_app.app_slots[slot], LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_has_last_model) {
        refresh_active_page(&s_last_model);
    }
    if (s_app.cbs.on_page_changed) {
        s_app.cbs.on_page_changed(s_app.cur_page, s_app.cbs.user_data);
    }
}

cpet_os_view_t cpet_ui_get_os_view(void)
{
    return s_app.cur_view;
}

void cpet_ui_set_page(cpet_page_id_t page, bool anim)
{
    if ((uint8_t)page >= CPET_PAGE_COUNT) return;
    switch (page) {
        case CPET_PAGE_HOME:     cpet_ui_set_os_view(CPET_OS_VIEW_COMPANION, anim); break;
        case CPET_PAGE_MUSIC:    cpet_ui_set_os_view(CPET_OS_VIEW_MUSIC, anim); break;
        case CPET_PAGE_AI_LAB:   cpet_ui_set_os_view(CPET_OS_VIEW_IDE_SESSIONS, anim); break;
        case CPET_PAGE_SETTINGS: cpet_ui_set_os_view(CPET_OS_VIEW_SETTINGS, anim); break;
        case CPET_PAGE_STATUS:   cpet_ui_set_os_view(CPET_OS_VIEW_STATUS, anim); break;
        default: break;
    }
}

cpet_page_id_t cpet_ui_get_page(void)
{
    return s_app.cur_page;
}
