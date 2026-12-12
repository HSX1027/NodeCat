/**
 * @file ui_shell.cpp
 * @brief 界面交互层实现（见 ui_shell.h）。真机胶水与 PC 仿真器共用。
 */

#include "ui_shell.h"
#include "utf8_safe.h"
#include "app_key_gesture.h"
#include "app_touch_gesture.h"
#include "font_cjk.h"
#include <stdio.h>
#include <string.h>

/* 对话页底部三个按钮（与 ui_pages.cpp render_chat 的绘制位置一致） */
#define CHAT_BTN_Y     440
#define CHAT_BTN_X0    12
#define CHAT_BTN_STEP  131

static cpet_config_t* active_cfg(ui_shell_t* s) {
    if (!s) return NULL;
    if (!s->cfg) s->cfg = config_store_global();
    return s->cfg;
}

static void sync_stage(ui_shell_t* s) {
    const ui_theme_t* t = ui_theme_active();
    int x, y, w, h;
    ui_pages_desktop_stage(t, &x, &y, &w, &h);
    pet_sprite_set_stage(&s->pet, w, h, t->pet_scale);
}

static void sync_settings_model(ui_shell_t* s) {
    if (!s || !s->model) return;
    const cpet_config_t* cfg = active_cfg(s);
    if (cfg) {
        s->model->lock_enabled    = cfg->lock_enabled;
        s->model->screen_off_sec  = cfg->screen_off_sec;
        s->model->aod_timeout_sec = cfg->aod_timeout_sec;
        s->model->wallpaper_id    = cfg->wallpaper_id;
    }
    s->model->pin_enabled     = pin_lock_is_enabled(&s->pin);
    s->model->settings_cursor = s->settings_cursor;
    snprintf(s->model->settings_msg, sizeof(s->model->settings_msg), "%s", s->settings_msg);
}

static uint16_t next_screen_off_sec(uint16_t cur) {
    switch (cur) {
        case 0:   return 15;
        case 15:  return 30;
        case 30:  return 60;
        case 60:  return 120;
        default:  return 0;
    }
}

static uint16_t next_aod_timeout_sec(uint16_t cur) {
    switch (cur) {
        case 5:   return 8;
        case 8:   return 15;
        case 15:  return 30;
        default:  return 5;
    }
}

static void pin_setup_close(ui_shell_t* s) {
    s->pin_setup_step = 0;
    memset(s->pin_setup_first, 0, sizeof(s->pin_setup_first));
    memset(s->pin_setup_buf, 0, sizeof(s->pin_setup_buf));
    s->pin_setup_len = 0;
    s->pin_setup_msg[0] = '\0';
    s->pin_setup_dirty = false;
    ui_pages_render_invalidate();
}

static void pin_setup_start(ui_shell_t* s) {
    pin_setup_close(s);
    s->pin_setup_step = 1;
    s->pin_setup_dirty = true;
}

static void apply_settings_item(ui_shell_t* s, int idx, bool is_long_press, uint32_t now_ms) {
    cpet_config_t* cfg = active_cfg(s);
    if (!cfg) return;
    s->settings_cursor = (uint8_t)idx;

    switch (idx) {
        case 0: /* 锁屏开关 */
            cfg->lock_enabled = !cfg->lock_enabled;
            s->cfg_dirty = true;
            snprintf(s->settings_msg, sizeof(s->settings_msg),
                     cfg->lock_enabled ? "已开启自动锁屏" : "已关闭自动锁屏");
            break;
        case 1: /* 设/改/清 PIN */
            if (is_long_press && pin_lock_is_enabled(&s->pin)) {
                pin_lock_force_clear(&s->pin);
                s->pin_dirty = true;
                snprintf(s->settings_msg, sizeof(s->settings_msg), "已清除 PIN 密码");
            } else {
                pin_setup_start(s);
            }
            break;
        case 2: /* 息屏时间循环 */
            cfg->screen_off_sec = next_screen_off_sec(cfg->screen_off_sec);
            s->cfg_dirty = true;
            if (cfg->screen_off_sec == 0) {
                snprintf(s->settings_msg, sizeof(s->settings_msg), "自动息屏：关闭");
            } else {
                snprintf(s->settings_msg, sizeof(s->settings_msg), "自动息屏：%us",
                         (unsigned)cfg->screen_off_sec);
            }
            break;
        case 3: /* AOD 停留时间循环 */
            cfg->aod_timeout_sec = next_aod_timeout_sec(cfg->aod_timeout_sec);
            s->cfg_dirty = true;
            snprintf(s->settings_msg, sizeof(s->settings_msg), "AOD 停留：%us",
                     (unsigned)cfg->aod_timeout_sec);
            break;
        case 4: /* 动态壁纸循环 */
            cfg->wallpaper_id = (uint8_t)((cfg->wallpaper_id + 1u) % WP_COUNT);
            s->cfg_dirty = true;
            snprintf(s->settings_msg, sizeof(s->settings_msg), "壁纸：%s",
                     wallpaper_name(cfg->wallpaper_id));
            break;
        case 5: /* 立即锁屏 */
            s->settings_msg[0] = '\0';
            lock_screen_lock_now(&s->lock, now_ms);
            break;
        case 6: { /* USB U 盘模式开关 */
            const bool want_enable = s->model ? !s->model->usb_msc_active : true;
            if (s->usb_msc_cb) {
                s->usb_msc_cb(want_enable, s->usb_msc_cb_user);
            }
            snprintf(s->settings_msg, sizeof(s->settings_msg),
                     want_enable ? "已请求开启 U 盘模式" : "已请求退出 U 盘模式");
            break;
        }
        default:
            break;
    }
    sync_settings_model(s);
    ui_pages_render_invalidate();
}

static ui_shell_action_t handle_pin_setup_touch(ui_shell_t* s, int gesture, int x, int y) {
    if (gesture != (int)APP_TOUCH_GESTURE_TAP) return UI_SHELL_HANDLED;
    const char key = lock_screen_pin_hit_test(x, y);
    if (key == 0) return UI_SHELL_HANDLED;

    if (key == 'C') {
        pin_setup_close(s);
        snprintf(s->settings_msg, sizeof(s->settings_msg), "已取消设置 PIN");
        sync_settings_model(s);
        return UI_SHELL_HANDLED;
    }
    if (key == 'B') {
        if (s->pin_setup_len > 0) {
            s->pin_setup_buf[--s->pin_setup_len] = '\0';
            s->pin_setup_dirty = true;
        }
        return UI_SHELL_HANDLED;
    }
    if (key >= '0' && key <= '9') {
        if (s->pin_setup_len < PIN_LOCK_MAX_LEN) {
            s->pin_setup_buf[s->pin_setup_len++] = key;
            s->pin_setup_buf[s->pin_setup_len] = '\0';
            s->pin_setup_msg[0] = '\0';
            s->pin_setup_dirty = true;
        }
        if (s->pin_setup_len < PIN_LOCK_MAX_LEN) {
            return UI_SHELL_HANDLED;
        }
        /* 满 6 位自动按确认处理 */
    } else if (key != 'K') {
        return UI_SHELL_HANDLED;
    }

    if (s->pin_setup_len < PIN_LOCK_MIN_LEN) {
        snprintf(s->pin_setup_msg, sizeof(s->pin_setup_msg), "请输入 4-6 位数字");
        s->pin_setup_dirty = true;
        return UI_SHELL_HANDLED;
    }

    if (s->pin_setup_step == 1) {
        snprintf(s->pin_setup_first, sizeof(s->pin_setup_first), "%s", s->pin_setup_buf);
        memset(s->pin_setup_buf, 0, sizeof(s->pin_setup_buf));
        s->pin_setup_len = 0;
        s->pin_setup_step = 2;
        s->pin_setup_msg[0] = '\0';
        s->pin_setup_dirty = true;
        return UI_SHELL_HANDLED;
    }

    /* 第 2 步：比对两次输入 */
    if (strcmp(s->pin_setup_first, s->pin_setup_buf) == 0) {
        if (pin_lock_set(&s->pin, s->pin_setup_buf, NULL)) {
            s->pin_dirty = true;
            cpet_config_t* cfg = active_cfg(s);
            if (cfg && !cfg->lock_enabled) {
                cfg->lock_enabled = true;
                s->cfg_dirty = true;
            }
            pin_setup_close(s);
            snprintf(s->settings_msg, sizeof(s->settings_msg), "PIN 密码已更新");
            sync_settings_model(s);
            return UI_SHELL_HANDLED;
        }
    }

    /* 两次不一致：回到第 1 步 */
    memset(s->pin_setup_first, 0, sizeof(s->pin_setup_first));
    memset(s->pin_setup_buf, 0, sizeof(s->pin_setup_buf));
    s->pin_setup_len = 0;
    s->pin_setup_step = 1;
    snprintf(s->pin_setup_msg, sizeof(s->pin_setup_msg), "两次输入不一致，请重设");
    s->pin_setup_dirty = true;
    return UI_SHELL_HANDLED;
}

static void render_pin_setup_overlay(ui_shell_t* s, ui_render_t* r) {
    if (!s->pin_setup_dirty) return;
    s->pin_setup_dirty = false;

    const uint16_t bg     = UI_RGB565(8, 12, 22);
    const uint16_t key_bg = UI_RGB565(22, 30, 48);
    const uint16_t key_bd = UI_RGB565(64, 96, 140);
    const uint16_t accent = UI_RGB565(72, 210, 255);

    ui_render_clear(r, bg);
    const char* title = (s->pin_setup_step == 1) ? "设置新 PIN (4-6位)" : "再次输入确认 PIN";
    font_cjk_draw_centered(r, 48, title, UI_RGB565(235, 242, 252), bg, 16);

    for (int i = 0; i < (int)PIN_LOCK_MAX_LEN; ++i) {
        const int dcx = 112 + i * 32;
        const int dcy = 114;
        const uint16_t col = (i < (int)s->pin_setup_len)
                                 ? accent
                                 : ((i < (int)PIN_LOCK_MIN_LEN) ? key_bd : UI_RGB565(38, 48, 68));
        ui_render_fill_rect(r, dcx - 6, dcy - 6, 12, 12, col);
    }

    /* 确认按钮 */
    const bool can_ok = (s->pin_setup_len >= PIN_LOCK_MIN_LEN);
    const uint16_t ok_bg = can_ok ? UI_RGB565(20, 96, 130) : key_bg;
    ui_render_fill_rect(r, 314, 96, 62, 36, ok_bg);
    font_cjk_draw_text(r, 329, 106, "确认",
                       can_ok ? UI_RGB565(255, 255, 255) : UI_RGB565(120, 132, 150),
                       ok_bg, 16);

    if (s->pin_setup_msg[0]) {
        font_cjk_draw_centered(r, 146, s->pin_setup_msg, UI_RGB565(255, 110, 110), bg, 16);
    }

    static const char* kLabels[4][3] = {
        {"1", "2", "3"},
        {"4", "5", "6"},
        {"7", "8", "9"},
        {"取消", "0", "退格"}
    };
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 3; ++col) {
            const int kx = 45 + col * (96 + 16);
            const int ky = 186 + row * (58 + 12);
            ui_render_fill_rect(r, kx, ky, 96, 58, key_bg);
            if (row == 3 && (col == 0 || col == 2)) {
                font_cjk_draw_text(r, kx + 32, ky + 21, kLabels[row][col],
                                   UI_RGB565(190, 205, 225), key_bg, 16);
            } else {
                ui_render_text_scaled(r, kx + 39, ky + 18, kLabels[row][col],
                                      UI_RGB565(245, 250, 255), 3);
            }
        }
    }
}

void ui_shell_init(ui_shell_t* s, ui_pages_model_t* model, kbd_state_t* kbd, uint32_t seed) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->model = model;
    s->kbd = kbd;
    s->page = UI_PAGE_DESKTOP;
    s->cfg = config_store_global();
    ui_theme_store_init(&s->themes);
    ui_theme_set_active(ui_theme_current(&s->themes));
    pet_sprite_init(&s->pet, seed);
    sync_stage(s);
    lock_screen_init(&s->lock, 0);
    pin_lock_init(&s->pin);
    pin_lock_seed(&s->pin, seed);
    if (kbd) kbd_close(kbd);
    s->themes_serial_saved = s->themes.serial;
    sync_settings_model(s);
    ui_pages_render_invalidate();
}

void ui_shell_bind_config(ui_shell_t* s, cpet_config_t* cfg) {
    if (!s) return;
    s->cfg = cfg ? cfg : config_store_global();
    sync_settings_model(s);
    ui_pages_render_invalidate();
}

void ui_shell_set_custom_wallpaper(ui_shell_t* s, const cwp_anim_t* wp) {
    if (!s) return;
    s->custom_wp = wp;
}

void ui_shell_set_music_cb(ui_shell_t* s, ui_music_cb_t cb, void* user) {
    if (!s) return;
    s->music_cb = cb;
    s->music_cb_user = user;
}

void ui_shell_set_usb_msc_cb(ui_shell_t* s, ui_usb_msc_cb_t cb, void* user) {
    if (!s) return;
    s->usb_msc_cb = cb;
    s->usb_msc_cb_user = user;
}

bool ui_shell_config_need_save(const ui_shell_t* s) { return s && s->cfg_dirty; }
void ui_shell_mark_config_saved(ui_shell_t* s) { if (s) s->cfg_dirty = false; }
bool ui_shell_pin_need_save(const ui_shell_t* s) { return s && s->pin_dirty; }
void ui_shell_mark_pin_saved(ui_shell_t* s) { if (s) s->pin_dirty = false; }

bool ui_shell_on_wrist_raise(ui_shell_t* s, uint32_t now_ms) {
    if (!s) return false;
    return lock_screen_on_wrist_raise(&s->lock, now_ms);
}

ui_shell_action_t ui_shell_on_key(ui_shell_t* s, uint8_t key_index, int gesture) {
    if (!s) return UI_SHELL_NONE;
    const uint32_t now_ms = s->lock.last_tick_ms;

    if (lock_screen_is_locked(&s->lock)) {
        if (gesture != (int)APP_KEY_GESTURE_SINGLE) return UI_SHELL_HANDLED;
        lock_screen_on_key(&s->lock, key_index, now_ms);
        return UI_SHELL_HANDLED;
    }

    lock_screen_note_activity(&s->lock, now_ms);
    if (gesture != (int)APP_KEY_GESTURE_SINGLE) return UI_SHELL_NONE;

    if (s->pin_setup_step != 0) {
        if (key_index == 3) {
            pin_setup_close(s);
            snprintf(s->settings_msg, sizeof(s->settings_msg), "已取消设置 PIN");
            sync_settings_model(s);
        }
        return UI_SHELL_HANDLED;
    }

    const bool kbd_on = s->kbd && s->kbd->active;
    if (key_index == 0) {               /* KEY1：切到下一页（顺带收起键盘） */
        if (kbd_on) kbd_close(s->kbd);
        s->page = ui_pages_navigate(s->page, UI_NAV_KEY1_CLICK);
        ui_pages_render_invalidate();
        return UI_SHELL_HANDLED;
    }
    if (key_index == 3) {               /* KEY4：先收键盘，再回桌面 */
        if (kbd_on) {
            kbd_close(s->kbd);
            ui_pages_render_invalidate();
            return UI_SHELL_HANDLED;
        }
        s->page = ui_pages_navigate(s->page, UI_NAV_KEY4_CLICK);
        ui_pages_render_invalidate();
        return UI_SHELL_HANDLED;
    }
    if (s->page == UI_PAGE_MUSIC && !kbd_on) {
        if (key_index == 1) {           /* KEY2：上一首 */
            if (s->music_cb) s->music_cb(UI_MUSIC_ACT_PREV, 0, s->music_cb_user);
            ui_pages_render_invalidate();
            return UI_SHELL_HANDLED;
        }
        if (key_index == 2) {           /* KEY3：播放 / 暂停 */
            if (s->music_cb) s->music_cb(UI_MUSIC_ACT_PLAY_PAUSE, 0, s->music_cb_user);
            ui_pages_render_invalidate();
            return UI_SHELL_HANDLED;
        }
    }

    if (s->page == UI_PAGE_SETTINGS && !kbd_on) {
        if (key_index == 1) {           /* KEY2：设置项向下滚动 */
            s->settings_cursor = (uint8_t)((s->settings_cursor + 1u) % UI_SETTINGS_ITEM_COUNT);
            sync_settings_model(s);
            ui_pages_render_invalidate();
            return UI_SHELL_HANDLED;
        }
        if (key_index == 2) {           /* KEY3：确认当前高亮设置项 */
            apply_settings_item(s, (int)s->settings_cursor, false, now_ms);
            return UI_SHELL_HANDLED;
        }
    }
    return UI_SHELL_NONE;               /* KEY2 说话、KEY3 长按强杀由调用方处理 */
}

ui_shell_action_t ui_shell_on_touch_dir(ui_shell_t* s, int gesture, app_touch_swipe_dir_t dir,
                                        int x, int y, uint32_t now_ms) {
    if (!s) return UI_SHELL_NONE;

    /* 锁屏态优先拦截一切桌面触摸 */
    if (lock_screen_is_locked(&s->lock)) {
        const bool was_locked = true;
        lock_screen_on_touch(&s->lock, gesture, dir, x, y, now_ms, &s->pin);
        if (was_locked && !lock_screen_is_locked(&s->lock)) {
            ui_pages_render_invalidate();
        }
        return UI_SHELL_HANDLED;
    }

    lock_screen_note_activity(&s->lock, now_ms);

    /* 设置页 PIN 两步设置覆盖层优先拦截 */
    if (s->pin_setup_step != 0) {
        return handle_pin_setup_touch(s, gesture, x, y);
    }

    if (s->kbd && s->kbd->active) {
        if (gesture != (int)APP_TOUCH_GESTURE_TAP) return UI_SHELL_NONE;
        const kbd_action_t a = kbd_touch_tap(s->kbd, x, y);
        switch (a) {
            case KBD_ACT_SUBMIT:
                if (s->kbd->text[0] == '\0') return UI_SHELL_HANDLED;
                snprintf(s->submit_text, sizeof(s->submit_text), "%s", s->kbd->text);
                kbd_close(s->kbd);
                ui_pages_render_invalidate();
                return UI_SHELL_SUBMIT_TEXT;
            case KBD_ACT_AI_GUESS:
                return UI_SHELL_AI_GUESS;
            case KBD_ACT_CANCEL:
                kbd_close(s->kbd);
                ui_pages_render_invalidate();
                return UI_SHELL_HANDLED;
            case KBD_ACT_NONE:
                return UI_SHELL_NONE;
            default:
                return UI_SHELL_HANDLED;
        }
    }

    if (gesture == (int)APP_TOUCH_GESTURE_SWIPE) {
        ui_nav_event_t nav = UI_NAV_NONE;
        if (dir == TOUCH_SWIPE_LEFT)       nav = UI_NAV_SWIPE_LEFT;
        else if (dir == TOUCH_SWIPE_RIGHT) nav = UI_NAV_SWIPE_RIGHT;
        else if (dir == TOUCH_SWIPE_NONE)  nav = (x < UI_W / 2) ? UI_NAV_SWIPE_LEFT : UI_NAV_SWIPE_RIGHT;
        if (nav != UI_NAV_NONE) {
            s->page = ui_pages_navigate(s->page, nav);
            ui_pages_render_invalidate();
            return UI_SHELL_HANDLED;
        }
        return UI_SHELL_NONE;
    }

    if (s->page == UI_PAGE_MUSIC && gesture == (int)APP_TOUCH_GESTURE_TAP) {
        int row = -1;
        const ui_music_hit_t hit = ui_pages_music_hit_test(x, y, &row);
        if (hit == UI_MUSIC_HIT_NONE) return UI_SHELL_NONE;
        if (hit == UI_MUSIC_HIT_ROW) {
            if (s->model && row >= 0 && row < (int)s->model->music_list_n) {
                const uint16_t abs_idx = (uint16_t)(s->model->music_list_base + (uint16_t)row);
                s->model->music_index = abs_idx;
                if (s->music_cb) s->music_cb(UI_MUSIC_ACT_PLAY_INDEX, abs_idx, s->music_cb_user);
                ui_pages_render_invalidate();
                return UI_SHELL_HANDLED;
            }
            return UI_SHELL_NONE;
        }
        ui_music_action_t act = UI_MUSIC_ACT_PLAY_PAUSE;
        switch (hit) {
            case UI_MUSIC_HIT_PREV:       act = UI_MUSIC_ACT_PREV;       break;
            case UI_MUSIC_HIT_PLAY_PAUSE: act = UI_MUSIC_ACT_PLAY_PAUSE; break;
            case UI_MUSIC_HIT_NEXT:       act = UI_MUSIC_ACT_NEXT;       break;
            case UI_MUSIC_HIT_VOL_DOWN:   act = UI_MUSIC_ACT_VOL_DOWN;   break;
            case UI_MUSIC_HIT_RESCAN:     act = UI_MUSIC_ACT_RESCAN;     break;
            case UI_MUSIC_HIT_VOL_UP:     act = UI_MUSIC_ACT_VOL_UP;     break;
            default: break;
        }
        if (s->music_cb) s->music_cb(act, 0, s->music_cb_user);
        ui_pages_render_invalidate();
        return UI_SHELL_HANDLED;
    }

    if (s->page == UI_PAGE_SETTINGS &&
        (gesture == (int)APP_TOUCH_GESTURE_TAP || gesture == (int)APP_TOUCH_GESTURE_LONG_PRESS)) {
        const int idx = ui_pages_settings_hit_test(x, y);
        if (idx >= 0) {
            apply_settings_item(s, idx, gesture == (int)APP_TOUCH_GESTURE_LONG_PRESS, now_ms);
            return UI_SHELL_HANDLED;
        }
        return UI_SHELL_NONE;
    }

    if (s->page == UI_PAGE_DESKTOP) {
        int sx, sy, sw, sh;
        ui_pages_desktop_stage(ui_theme_active(), &sx, &sy, &sw, &sh);
        if (x < sx || y < sy || x >= sx + sw || y >= sy + sh) return UI_SHELL_NONE;
        int pg = 0;
        if (gesture == (int)APP_TOUCH_GESTURE_TAP) pg = PET_TOUCH_TAP;
        else if (gesture == (int)APP_TOUCH_GESTURE_LONG_PRESS) pg = PET_TOUCH_LONG;
        else return UI_SHELL_NONE;
        return pet_sprite_touch(&s->pet, now_ms, x - sx, y - sy, pg) != PET_TOUCH_MISS
                   ? UI_SHELL_HANDLED : UI_SHELL_NONE;
    }

    if (s->page == UI_PAGE_CHAT && gesture == (int)APP_TOUCH_GESTURE_TAP && y >= CHAT_BTN_Y && s->kbd) {
        const int slot = (x - CHAT_BTN_X0) / CHAT_BTN_STEP;
        if (slot == 1) kbd_open(s->kbd, KBD_MODE_T9_PINYIN, "");
        else if (slot == 2) kbd_open(s->kbd, KBD_MODE_T9_PINYIN, "帮我写个技能：");
        return UI_SHELL_HANDLED;
    }
    return UI_SHELL_NONE;
}

ui_shell_action_t ui_shell_on_touch(ui_shell_t* s, int gesture, int x, int y, uint32_t now_ms) {
    return ui_shell_on_touch_dir(s, gesture, TOUCH_SWIPE_NONE, x, y, now_ms);
}

void ui_shell_tick(ui_shell_t* s, uint32_t now_ms, const pet_motion_t* motion) {
    if (!s) return;
    lock_screen_tick(&s->lock, now_ms, active_cfg(s), &s->pin);
    if (!lock_screen_is_locked(&s->lock)) {
        sync_stage(s);
        pet_sprite_tick(&s->pet, now_ms, motion);
    }
}

void ui_shell_render(ui_shell_t* s, ui_render_t* r, uint32_t now_ms) {
    if (!s || !r || !s->model) return;
    if (lock_screen_is_locked(&s->lock)) {
        lock_screen_render(&s->lock, r, now_ms, active_cfg(s), &s->pin, s->custom_wp);
        return;
    }
    if (s->pin_setup_step != 0) {
        render_pin_setup_overlay(s, r);
        return;
    }
    const ui_theme_t* t = ui_theme_active();
    s->model->now_ms = now_ms;
    sync_settings_model(s);
    snprintf(s->model->theme_line, sizeof(s->model->theme_line), "%s（可回退 %u 步）",
             t->name, (unsigned)(s->themes.count > 0 ? s->themes.count - 1 : 0));
    ui_pages_render(r, s->page, s->model);
    if (s->page == UI_PAGE_DESKTOP) {
        int sx, sy, sw, sh;
        ui_pages_desktop_stage(t, &sx, &sy, &sw, &sh);
        pet_sprite_render(r, t, &s->pet, sx, sy, now_ms);
    }
    if (s->kbd && s->kbd->active) kbd_render(r, s->kbd);
}

bool ui_shell_apply_reply(ui_shell_t* s, bool has_face, uint8_t face, const char* ui_field,
                          uint32_t now_ms) {
    if (!s) return false;
    if (has_face) {
        if (s->model) s->model->face = face;
        pet_sprite_set_mood_face(&s->pet, face, now_ms);
    }
    if (!ui_field || !ui_field[0]) return false;
    char err[UI_THEME_ERR_MAX];
    const bool ok = ui_theme_apply_ui_field(&s->themes, ui_field, err, sizeof(err));
    s->ui_feedback_ok = ok;
    if (ok) {
        snprintf(s->ui_feedback, sizeof(s->ui_feedback), "界面已更新为「%s」",
                 ui_theme_current(&s->themes)->name);
        ui_pages_render_invalidate();
    } else {
        snprintf(s->ui_feedback, sizeof(s->ui_feedback), "%s", err);
    }
    sync_stage(s);
    return ok;
}

size_t ui_shell_context(const ui_shell_t* s, uint32_t now_ms, char* out, size_t cap) {
    if (!s || !out || cap == 0) return 0;
    out[0] = '\0';
    size_t n = ui_theme_summary(&s->themes, out, cap);
    if (n + 2 < cap) {
        int k = snprintf(out + n, cap - n, " 人现在看的是「%s」页。", ui_page_title(s->page));
        if (k > 0) n += ((size_t)k < cap - n) ? (size_t)k : cap - n - 1;
    }
    if (n + 2 < cap) {
        out[n++] = ' ';
        out[n] = '\0';
        n += pet_sprite_describe(&s->pet, now_ms, out + n, cap - n);
    }
    return cpet_utf8_sanitize_inplace(out, true);
}

bool ui_shell_load_themes(ui_shell_t* s, const char* json, size_t len) {
    if (!s) return false;
    const bool ok = ui_theme_store_from_json(&s->themes, json, len);
    if (ok) {
        s->themes_serial_saved = s->themes.serial;
        sync_stage(s);
        ui_pages_render_invalidate();
    }
    return ok;
}

size_t ui_shell_save_themes(ui_shell_t* s, char* out, size_t cap) {
    if (!s) return 0;
    const size_t n = ui_theme_store_to_json(&s->themes, out, cap);
    if (n) s->themes_serial_saved = s->themes.serial;
    return n;
}

bool ui_shell_themes_need_save(const ui_shell_t* s) {
    return s && s->themes.serial != s->themes_serial_saved;
}
