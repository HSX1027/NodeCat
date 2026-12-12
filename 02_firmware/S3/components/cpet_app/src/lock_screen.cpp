/**
 * @file lock_screen.cpp
 * @brief 手机级四态锁屏状态机与渲染实现（息屏 / AOD 大时钟 / 动态壁纸+左上角时钟 / PIN 九宫格）
 */

#include "lock_screen.h"
#include "font_cjk.h"
#include <stdio.h>
#include <string.h>

/* ── 布局常量（避开 410x502 R=32px 圆角安全区） ─────────────────────────── */
#define AOD_CLOCK_SCALE    8
#define WALL_CLOCK_SCALE   4
#define WALL_CLOCK_X       36
#define WALL_CLOCK_Y       34

#define PIN_GRID_X0        45
#define PIN_GRID_Y0        186
#define PIN_KEY_W          96
#define PIN_KEY_H          58
#define PIN_KEY_GAP_X      16
#define PIN_KEY_GAP_Y      12

#define PIN_OK_X           314
#define PIN_OK_Y           96
#define PIN_OK_W           62
#define PIN_OK_H           36

static const char* kWeekNames[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};

static void clear_pin_input(lock_screen_t* ls) {
    memset(ls->pin_buf, 0, sizeof(ls->pin_buf));
    ls->pin_len = 0;
}

static void enter_state(lock_screen_t* ls, lock_state_t next, uint32_t now_ms) {
    ls->state = next;
    ls->state_enter_ms = now_ms;
    ls->last_activity_ms = now_ms;
    if (next == LOCK_SCREEN_OFF) {
        ls->screen_off_drawn = false;
        ls->anim_active = false;
        clear_pin_input(ls);
    } else if (next == LOCK_AOD_CLOCK) {
        ls->aod_last_min = -1;
        ls->aod_last_sec = -1;
        ls->anim_active = false;
    } else if (next == LOCK_WALLPAPER) {
        ls->anim_active = true;
        ls->anim_start_ms = now_ms;
        clear_pin_input(ls);
        ls->status_msg[0] = '\0';
    } else if (next == LOCK_PIN_ENTRY) {
        clear_pin_input(ls);
        ls->shake_until_ms = 0;
        ls->status_msg[0] = '\0';
        ls->pin_dirty = true;
    } else if (next == LOCK_UNLOCKED) {
        ls->anim_active = false;
        clear_pin_input(ls);
        ls->status_msg[0] = '\0';
    }
}

void lock_screen_init(lock_screen_t* ls, uint32_t now_ms) {
    if (!ls) return;
    memset(ls, 0, sizeof(*ls));
    ls->state = LOCK_UNLOCKED;
    ls->last_activity_ms = now_ms;
    ls->state_enter_ms = now_ms;
    ls->last_tick_ms = now_ms;
    ls->aod_last_min = -1;
    ls->aod_last_sec = -1;
    ls->time.hour = 12;
    ls->time.min = 0;
    ls->time.sec = 0;
    ls->time.month = 12;
    ls->time.day = 5;
    ls->time.wday = 6;
}

void lock_screen_set_time(lock_screen_t* ls, uint8_t hour, uint8_t min, uint8_t sec,
                          uint8_t month, uint8_t day, uint8_t wday) {
    if (!ls) return;
    ls->time.hour  = (uint8_t)(hour % 24u);
    ls->time.min   = (uint8_t)(min % 60u);
    ls->time.sec   = (uint8_t)(sec % 60u);
    ls->time.month = (month >= 1u && month <= 12u) ? month : 1u;
    ls->time.day   = (day >= 1u && day <= 31u) ? day : 1u;
    ls->time.wday  = (uint8_t)(wday % 7u);
}

lock_state_t lock_screen_state(const lock_screen_t* ls) {
    return ls ? ls->state : LOCK_UNLOCKED;
}

bool lock_screen_is_locked(const lock_screen_t* ls) {
    return ls && ls->state != LOCK_UNLOCKED;
}

lock_panel_mode_t lock_screen_panel_mode(const lock_screen_t* ls) {
    if (!ls) return LOCK_PANEL_ON;
    switch (ls->state) {
        case LOCK_SCREEN_OFF: return LOCK_PANEL_OFF;
        case LOCK_AOD_CLOCK:  return LOCK_PANEL_AOD;
        default:              return LOCK_PANEL_ON;
    }
}

void lock_screen_note_activity(lock_screen_t* ls, uint32_t now_ms) {
    if (!ls) return;
    ls->last_activity_ms = now_ms;
}

void lock_screen_lock_now(lock_screen_t* ls, uint32_t now_ms) {
    if (!ls) return;
    enter_state(ls, LOCK_SCREEN_OFF, now_ms);
}

void lock_screen_enter_lock(lock_screen_t* ls, bool pin_enabled, uint32_t now_ms) {
    if (!ls) return;
    enter_state(ls, pin_enabled ? LOCK_PIN_ENTRY : LOCK_WALLPAPER, now_ms);
}

void lock_screen_force_unlock(lock_screen_t* ls, uint32_t now_ms) {
    if (!ls) return;
    enter_state(ls, LOCK_UNLOCKED, now_ms);
}

bool lock_screen_on_wrist_raise(lock_screen_t* ls, uint32_t now_ms) {
    if (!ls) return false;
    if (ls->state == LOCK_SCREEN_OFF) {
        enter_state(ls, LOCK_AOD_CLOCK, now_ms);
        return true;
    }
    return false;
}

bool lock_screen_on_key(lock_screen_t* ls, uint8_t key_index, uint32_t now_ms) {
    (void)key_index;
    if (!ls || ls->state == LOCK_UNLOCKED) return false;

    if (ls->state == LOCK_SCREEN_OFF || ls->state == LOCK_AOD_CLOCK) {
        enter_state(ls, LOCK_WALLPAPER, now_ms);
        return true;
    }
    if (ls->state == LOCK_WALLPAPER) {
        /* 亮屏壁纸态按物理键：重计活跃时间（KEY4 可快速息屏） */
        if (key_index == 3) {
            enter_state(ls, LOCK_SCREEN_OFF, now_ms);
        } else {
            ls->last_activity_ms = now_ms;
        }
        return true;
    }
    if (ls->state == LOCK_PIN_ENTRY) {
        if (key_index == 3) {
            enter_state(ls, LOCK_WALLPAPER, now_ms);
        } else {
            ls->last_activity_ms = now_ms;
        }
        return true;
    }
    return true;
}

char lock_screen_pin_hit_test(int x, int y) {
    /* 右上确认键（用于 4/5 位密码确认） */
    if (x >= PIN_OK_X && x < PIN_OK_X + PIN_OK_W &&
        y >= PIN_OK_Y && y < PIN_OK_Y + PIN_OK_H) {
        return 'K';
    }

    if (x < PIN_GRID_X0 || y < PIN_GRID_Y0) return 0;
    const int dx = x - PIN_GRID_X0;
    const int dy = y - PIN_GRID_Y0;
    const int step_x = PIN_KEY_W + PIN_KEY_GAP_X;
    const int step_y = PIN_KEY_H + PIN_KEY_GAP_Y;
    const int col = dx / step_x;
    const int row = dy / step_y;
    if (col < 0 || col >= 3 || row < 0 || row >= 4) return 0;
    if ((dx % step_x) >= PIN_KEY_W || (dy % step_y) >= PIN_KEY_H) return 0;

    static const char kMap[4][3] = {
        {'1', '2', '3'},
        {'4', '5', '6'},
        {'7', '8', '9'},
        {'C', '0', 'B'}
    };
    return kMap[row][col];
}

static void submit_pin(lock_screen_t* ls, pin_lock_t* pin, uint32_t now_ms) {
    if (!pin || !pin_lock_is_enabled(pin)) {
        enter_state(ls, LOCK_UNLOCKED, now_ms);
        return;
    }
    const pin_verify_result_t res = pin_lock_verify(pin, ls->pin_buf);
    if (res == PIN_VERIFY_OK || res == PIN_VERIFY_DISABLED) {
        enter_state(ls, LOCK_UNLOCKED, now_ms);
        return;
    }
    clear_pin_input(ls);
    ls->shake_until_ms = now_ms + LOCK_SHAKE_MS;
    ls->pin_dirty = true;
    if (res == PIN_VERIFY_LOCKED_OUT || pin_lock_is_locked_out(pin)) {
        const uint32_t sec = (pin_lock_lockout_rem_ms(pin) + 999u) / 1000u;
        snprintf(ls->status_msg, sizeof(ls->status_msg), "尝试过多，请等 %us", (unsigned)sec);
    } else if (res == PIN_VERIFY_WRONG) {
        const uint32_t rem = (pin_lock_fail_count(pin) < PIN_LOCK_MAX_FAIL)
                                 ? (PIN_LOCK_MAX_FAIL - pin_lock_fail_count(pin)) : 0u;
        snprintf(ls->status_msg, sizeof(ls->status_msg), "密码错误（剩 %u 次）", (unsigned)rem);
    } else {
        snprintf(ls->status_msg, sizeof(ls->status_msg), "请输入 4-6 位数字");
    }
}

bool lock_screen_on_touch(lock_screen_t* ls, int gesture, app_touch_swipe_dir_t dir,
                          int x, int y, uint32_t now_ms, pin_lock_t* pin) {
    if (!ls || ls->state == LOCK_UNLOCKED) return false;

    if (ls->state == LOCK_SCREEN_OFF) {
        /* 首次轻触（或滑动）唤醒至 AOD 仅时钟态 */
        enter_state(ls, LOCK_AOD_CLOCK, now_ms);
        return true;
    }

    if (ls->state == LOCK_AOD_CLOCK) {
        /* 再次点击/滑动进入动态壁纸态并播放 220ms 缓动转场 */
        enter_state(ls, LOCK_WALLPAPER, now_ms);
        return true;
    }

    if (ls->state == LOCK_WALLPAPER) {
        ls->last_activity_ms = now_ms;
        if (gesture == (int)APP_TOUCH_GESTURE_SWIPE) {
            if (!pin || !pin_lock_is_enabled(pin)) {
                enter_state(ls, LOCK_UNLOCKED, now_ms);
            } else {
                enter_state(ls, LOCK_PIN_ENTRY, now_ms);
            }
            return true;
        }
        return true;
    }

    if (ls->state == LOCK_PIN_ENTRY) {
        ls->last_activity_ms = now_ms;
        if (gesture == (int)APP_TOUCH_GESTURE_SWIPE && dir == TOUCH_SWIPE_RIGHT) {
            enter_state(ls, LOCK_WALLPAPER, now_ms);
            return true;
        }
        if (gesture != (int)APP_TOUCH_GESTURE_TAP) return true;

        const char key = lock_screen_pin_hit_test(x, y);
        if (key == 0) return true;
        if (key == 'C') {
            enter_state(ls, LOCK_WALLPAPER, now_ms);
            return true;
        }
        if (pin && pin_lock_is_locked_out(pin)) {
            const uint32_t sec = (pin_lock_lockout_rem_ms(pin) + 999u) / 1000u;
            snprintf(ls->status_msg, sizeof(ls->status_msg), "尝试过多，请等 %us", (unsigned)sec);
            ls->pin_dirty = true;
            return true;
        }
        if (key == 'B') {
            if (ls->pin_len > 0) {
                ls->pin_buf[--ls->pin_len] = '\0';
                ls->pin_dirty = true;
            }
            return true;
        }
        if (key == 'K') {
            if (ls->pin_len >= PIN_LOCK_MIN_LEN) {
                submit_pin(ls, pin, now_ms);
            } else {
                snprintf(ls->status_msg, sizeof(ls->status_msg), "至少输入 4 位数字");
                ls->pin_dirty = true;
            }
            return true;
        }
        if (key >= '0' && key <= '9') {
            if (ls->pin_len < PIN_LOCK_MAX_LEN) {
                ls->pin_buf[ls->pin_len++] = key;
                ls->pin_buf[ls->pin_len] = '\0';
                ls->status_msg[0] = '\0';
                ls->pin_dirty = true;
                /* 满 6 位自动提交校验 */
                if (ls->pin_len == PIN_LOCK_MAX_LEN) {
                    submit_pin(ls, pin, now_ms);
                }
            }
            return true;
        }
        return true;
    }
    return true;
}

void lock_screen_tick(lock_screen_t* ls, uint32_t now_ms,
                      const cpet_config_t* cfg, pin_lock_t* pin) {
    if (!ls) return;
    const uint32_t dt_ms = (now_ms >= ls->last_tick_ms) ? (now_ms - ls->last_tick_ms) : 0u;
    ls->last_tick_ms = now_ms;

    if (pin && dt_ms > 0) {
        const uint32_t before_sec = (pin_lock_lockout_rem_ms(pin) + 999u) / 1000u;
        pin_lock_tick(pin, dt_ms);
        const uint32_t after_sec = (pin_lock_lockout_rem_ms(pin) + 999u) / 1000u;
        if (ls->state == LOCK_PIN_ENTRY && before_sec != after_sec) {
            if (after_sec == 0) {
                ls->status_msg[0] = '\0';
            } else {
                snprintf(ls->status_msg, sizeof(ls->status_msg), "尝试过多，请等 %us", (unsigned)after_sec);
            }
            ls->pin_dirty = true;
        }
    }

    const bool lock_en = cfg ? cfg->lock_enabled : false;
    const uint32_t screen_off_ms = (cfg && cfg->screen_off_sec > 0)
                                       ? ((uint32_t)cfg->screen_off_sec * 1000u)
                                       : 0u;
    const uint32_t aod_timeout_ms = (cfg && cfg->aod_timeout_sec > 0)
                                        ? ((uint32_t)cfg->aod_timeout_sec * 1000u)
                                        : 8000u;

    if (ls->state == LOCK_UNLOCKED) {
        if (lock_en && screen_off_ms > 0 && (now_ms - ls->last_activity_ms) >= screen_off_ms) {
            enter_state(ls, LOCK_SCREEN_OFF, now_ms);
        }
        return;
    }

    if (ls->state == LOCK_AOD_CLOCK) {
        if ((now_ms - ls->state_enter_ms) >= aod_timeout_ms) {
            enter_state(ls, LOCK_SCREEN_OFF, now_ms);
        }
        return;
    }

    if (ls->state == LOCK_WALLPAPER) {
        if (ls->anim_active && (now_ms - ls->anim_start_ms) >= LOCK_TRANSITION_MS) {
            ls->anim_active = false;
        }
        const uint32_t wp_off_ms = (screen_off_ms > 0) ? screen_off_ms : 20000u;
        if ((now_ms - ls->last_activity_ms) >= wp_off_ms) {
            enter_state(ls, LOCK_SCREEN_OFF, now_ms);
        }
        return;
    }

    if (ls->state == LOCK_PIN_ENTRY) {
        const uint32_t pin_off_ms = (screen_off_ms > 0) ? screen_off_ms : 20000u;
        if ((now_ms - ls->last_activity_ms) >= pin_off_ms) {
            enter_state(ls, LOCK_SCREEN_OFF, now_ms);
        }
    }
}

/* ── 渲染辅助 ─────────────────────────────────────────────────────────────── */

static void draw_round_box(ui_render_t* r, int x, int y, int w, int h,
                           uint16_t fill, uint16_t border) {
    ui_render_fill_rect(r, x + 2, y, w - 4, h, fill);
    ui_render_fill_rect(r, x, y + 2, w, h - 4, fill);
    ui_render_fill_rect(r, x + 2, y, w - 4, 1, border);
    ui_render_fill_rect(r, x + 2, y + h - 1, w - 4, 1, border);
    ui_render_fill_rect(r, x, y + 2, 1, h - 4, border);
    ui_render_fill_rect(r, x + w - 1, y + 2, 1, h - 4, border);
}

static void draw_circle_filled(ui_render_t* r, int cx, int cy, int rad, uint16_t color) {
    for (int dy = -rad; dy <= rad; ++dy) {
        for (int dx = -rad; dx <= rad; ++dx) {
            if (dx * dx + dy * dy <= rad * rad) {
                ui_render_pixel(r, cx + dx, cy + dy, color);
            }
        }
    }
}

static void draw_circle_ring(ui_render_t* r, int cx, int cy, int rad, uint16_t color) {
    const int r_out2 = rad * rad;
    const int r_in2  = (rad - 2) * (rad - 2);
    for (int dy = -rad; dy <= rad; ++dy) {
        for (int dx = -rad; dx <= rad; ++dx) {
            const int d2 = dx * dx + dy * dy;
            if (d2 <= r_out2 && d2 >= r_in2) {
                ui_render_pixel(r, cx + dx, cy + dy, color);
            }
        }
    }
}

static void render_aod(lock_screen_t* ls, ui_render_t* r) {
    /* 脏区优化：仅在切入或时钟分/秒变化时重绘 */
    if (ls->aod_last_min == (int16_t)ls->time.min &&
        ls->aod_last_sec == (int16_t)ls->time.sec) {
        return;
    }
    ls->aod_last_min = (int16_t)ls->time.min;
    ls->aod_last_sec = (int16_t)ls->time.sec;

    ui_render_clear(r, UI_RGB565(0, 0, 0));

    char hhmm[8];
    snprintf(hhmm, sizeof(hhmm), "%02u:%02u", (unsigned)ls->time.hour, (unsigned)ls->time.min);
    ui_render_text_centered_scaled(r, 178, hhmm, UI_RGB565(225, 232, 245), AOD_CLOCK_SCALE);

    char date_line[32];
    snprintf(date_line, sizeof(date_line), "%02u月%02u日 %s",
             (unsigned)ls->time.month, (unsigned)ls->time.day,
             kWeekNames[ls->time.wday % 7u]);
    font_cjk_draw_centered(r, 254, date_line, UI_RGB565(130, 145, 165), UI_RGB565(0, 0, 0), 16);
}

static void render_wallpaper_state(lock_screen_t* ls, ui_render_t* r, uint32_t now_ms,
                                   const cpet_config_t* cfg, const cwp_anim_t* custom_wp) {
    /* 220ms ease-out 缓动插值（Q8 定点：0..256） */
    uint32_t ease_q8 = 256u;
    if (ls->anim_active) {
        uint32_t el = now_ms - ls->anim_start_ms;
        if (el >= LOCK_TRANSITION_MS) {
            ls->anim_active = false;
            ease_q8 = 256u;
        } else {
            const uint32_t t_q8 = (el * 256u) / LOCK_TRANSITION_MS;
            const uint32_t inv = 256u - t_q8;
            ease_q8 = 256u - ((inv * inv) >> 8);
        }
    }

    const uint8_t wp_id = cfg ? cfg->wallpaper_id : 0u;
    const uint8_t fade_alpha = (uint8_t)((ease_q8 >= 255u) ? 255u : ease_q8);
    wallpaper_render(r, wp_id, custom_wp, now_ms, fade_alpha);

    /* 时钟从居中大号平滑滑到左上角（避开 R=32px 圆角安全区 x=36, y=34） */
    const int aod_x = (UI_W - (5 * UI_FONT_ADVANCE * AOD_CLOCK_SCALE)) / 2; /* 85 */
    const int aod_y = 178;
    const int cx = aod_x + (((WALL_CLOCK_X - aod_x) * (int)ease_q8) >> 8);
    const int cy = aod_y + (((WALL_CLOCK_Y - aod_y) * (int)ease_q8) >> 8);
    uint8_t sc = (uint8_t)(AOD_CLOCK_SCALE - (((AOD_CLOCK_SCALE - WALL_CLOCK_SCALE) * (int)ease_q8) >> 8));
    if (sc < WALL_CLOCK_SCALE) sc = WALL_CLOCK_SCALE;

    char hhmm[8];
    snprintf(hhmm, sizeof(hhmm), "%02u:%02u", (unsigned)ls->time.hour, (unsigned)ls->time.min);
    /* 轻微暗影提高壁纸前景可读性 */
    ui_render_text_scaled(r, cx + 1, cy + 1, hhmm, UI_RGB565(0, 0, 0), sc);
    ui_render_text_scaled(r, cx, cy, hhmm, UI_RGB565(245, 250, 255), sc);

    if (ease_q8 >= 192u) {
        char date_line[32];
        snprintf(date_line, sizeof(date_line), "%02u/%02u %s",
                 (unsigned)ls->time.month, (unsigned)ls->time.day,
                 kWeekNames[ls->time.wday % 7u]);
        font_cjk_draw_text(r, WALL_CLOCK_X, WALL_CLOCK_Y + (int)sc * UI_FONT_H + 6,
                           date_line, UI_RGB565(180, 210, 235), UI_RGB565(0, 0, 0), 16);

        /* 底部“上滑解锁”微动提示 */
        const int bob = (int)((now_ms / 180u) % 6u) - 3;
        const int hint_y = 448 + (bob < 0 ? -bob : bob);
        ui_render_fill_rect(r, UI_W / 2 - 28, hint_y - 8, 56, 3, UI_RGB565(160, 220, 255));
        font_cjk_draw_centered(r, hint_y, "上滑解锁", UI_RGB565(200, 225, 245), UI_RGB565(0, 0, 0), 16);
    }
}

static void render_pin_entry(lock_screen_t* ls, ui_render_t* r, uint32_t now_ms,
                             const pin_lock_t* pin) {
    const bool shaking = (ls->shake_until_ms > now_ms);
    if (!ls->pin_dirty && !shaking) return;
    if (!shaking) ls->pin_dirty = false;

    const uint16_t bg     = UI_RGB565(8, 12, 22);
    const uint16_t key_bg = UI_RGB565(22, 30, 48);
    const uint16_t key_bd = UI_RGB565(64, 96, 140);
    const uint16_t accent = UI_RGB565(72, 210, 255);
    const uint16_t warn   = UI_RGB565(255, 96, 96);

    ui_render_clear(r, bg);
    font_cjk_draw_centered(r, 48, "输入密码解锁", UI_RGB565(235, 242, 252), bg, 16);

    /* 4-6 位圆点指示器（错误时左右抖动） */
    int shake_dx = 0;
    if (shaking) {
        shake_dx = (((now_ms / 35u) & 1u) ? 8 : -8);
    }
    const int dot_start_x = 112 + shake_dx;
    for (int i = 0; i < (int)PIN_LOCK_MAX_LEN; ++i) {
        const int dcx = dot_start_x + i * 32;
        const int dcy = 114;
        if (i < (int)ls->pin_len) {
            draw_circle_filled(r, dcx, dcy, 8, accent);
        } else {
            draw_circle_ring(r, dcx, dcy, 8, (i < (int)PIN_LOCK_MIN_LEN) ? key_bd : UI_RGB565(38, 48, 68));
        }
    }

    /* 确认按钮（输入 >=4 位时高亮） */
    const bool can_ok = (ls->pin_len >= PIN_LOCK_MIN_LEN) && (!pin || !pin_lock_is_locked_out(pin));
    draw_round_box(r, PIN_OK_X, PIN_OK_Y, PIN_OK_W, PIN_OK_H,
                   can_ok ? UI_RGB565(20, 96, 130) : key_bg,
                   can_ok ? accent : key_bd);
    font_cjk_draw_text(r, PIN_OK_X + 15, PIN_OK_Y + 10, "确认",
                       can_ok ? UI_RGB565(255, 255, 255) : UI_RGB565(120, 132, 150),
                       can_ok ? UI_RGB565(20, 96, 130) : key_bg, 16);

    /* 状态提示（错误/剩余次数/锁定倒计时） */
    if (ls->status_msg[0]) {
        font_cjk_draw_centered(r, 146, ls->status_msg, warn, bg, 16);
    } else if (pin && pin_lock_is_locked_out(pin)) {
        char buf[32];
        snprintf(buf, sizeof(buf), "已锁定，请等 %us",
                 (unsigned)((pin_lock_lockout_rem_ms(pin) + 999u) / 1000u));
        font_cjk_draw_centered(r, 146, buf, warn, bg, 16);
    }

    /* 4x3 九宫格 */
    static const char* kLabels[4][3] = {
        {"1", "2", "3"},
        {"4", "5", "6"},
        {"7", "8", "9"},
        {"取消", "0", "退格"}
    };
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 3; ++col) {
            const int kx = PIN_GRID_X0 + col * (PIN_KEY_W + PIN_KEY_GAP_X);
            const int ky = PIN_GRID_Y0 + row * (PIN_KEY_H + PIN_KEY_GAP_Y);
            draw_round_box(r, kx, ky, PIN_KEY_W, PIN_KEY_H, key_bg, key_bd);
            if (row == 3 && (col == 0 || col == 2)) {
                font_cjk_draw_text(r, kx + 32, ky + 21, kLabels[row][col],
                                   UI_RGB565(190, 205, 225), key_bg, 16);
            } else {
                ui_render_text_scaled(r, kx + (PIN_KEY_W - 18) / 2, ky + (PIN_KEY_H - 21) / 2,
                                      kLabels[row][col], UI_RGB565(245, 250, 255), 3);
            }
        }
    }
}

void lock_screen_render(lock_screen_t* ls, ui_render_t* r, uint32_t now_ms,
                        const cpet_config_t* cfg, const pin_lock_t* pin,
                        const cwp_anim_t* custom_wp) {
    if (!ls || !r || !r->canvas || ls->state == LOCK_UNLOCKED) return;

    switch (ls->state) {
        case LOCK_SCREEN_OFF:
            /* 刷新优化：仅黑屏一次，之后不重复标脏推屏 */
            if (!ls->screen_off_drawn) {
                ui_render_clear(r, UI_RGB565(0, 0, 0));
                ls->screen_off_drawn = true;
            }
            break;
        case LOCK_AOD_CLOCK:
            render_aod(ls, r);
            break;
        case LOCK_WALLPAPER:
            render_wallpaper_state(ls, r, now_ms, cfg, custom_wp);
            break;
        case LOCK_PIN_ENTRY:
            render_pin_entry(ls, r, now_ms, pin);
            break;
        default:
            break;
    }
}
