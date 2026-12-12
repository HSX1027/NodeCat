#ifndef CPET_LOCK_SCREEN_H
#define CPET_LOCK_SCREEN_H

/**
 * @file lock_screen.h
 * @brief 手机级四态锁屏状态机与渲染（息屏 / AOD 大时钟 / 动态壁纸+左上角时钟 / 4-6位 PIN 九宫格）
 *
 * 状态流转：
 *   UNLOCKED --(超时/手动锁屏)--> SCREEN_OFF
 *   SCREEN_OFF --(轻触/抬手)--> AOD_CLOCK
 *   SCREEN_OFF --(物理按键)--> WALLPAPER (带 220ms 时钟转场动效)
 *   AOD_CLOCK --(再触/物理按键)--> WALLPAPER (220ms ease-out 居中→左上角 + 壁纸渐现)
 *   AOD_CLOCK --(超时 aod_timeout_sec)--> SCREEN_OFF
 *   WALLPAPER --(滑动)--> 若未启用 PIN 则 UNLOCKED，否则 PIN_ENTRY
 *   WALLPAPER --(超时)--> SCREEN_OFF
 *   PIN_ENTRY --(校验成功)--> UNLOCKED
 *   PIN_ENTRY --(取消/右滑)--> WALLPAPER
 *
 * 注：锁屏仅输出面板显示/亮度意图（panel_mode），绝不停蓝牙音频。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_touch_gesture.h"
#include "config_store.h"
#include "pin_lock.h"
#include "ui_render.h"
#include "wallpaper.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LOCK_TRANSITION_MS   220u
#define LOCK_SHAKE_MS        360u

typedef enum {
    LOCK_UNLOCKED   = 0,
    LOCK_SCREEN_OFF = 1,
    LOCK_AOD_CLOCK  = 2,
    LOCK_WALLPAPER  = 3,
    LOCK_PIN_ENTRY  = 4
} lock_state_t;

typedef enum {
    LOCK_PANEL_ON  = 0,   /* 正常亮屏 */
    LOCK_PANEL_AOD = 1,   /* AOD 低亮度黑底时钟 */
    LOCK_PANEL_OFF = 2    /* 面板熄屏（不断蓝牙音频） */
} lock_panel_mode_t;

typedef struct {
    uint8_t hour;   /* 0..23 */
    uint8_t min;    /* 0..59 */
    uint8_t sec;    /* 0..59 */
    uint8_t month;  /* 1..12 */
    uint8_t day;    /* 1..31 */
    uint8_t wday;   /* 0=Sun..6=Sat */
} lock_time_t;

typedef struct {
    lock_state_t state;
    uint32_t     last_activity_ms;
    uint32_t     state_enter_ms;
    uint32_t     last_tick_ms;

    /* 时钟转场动效（AOD/SCREEN_OFF -> WALLPAPER，220ms ease-out） */
    bool         anim_active;
    uint32_t     anim_start_ms;

    /* PIN 输入缓冲（纯临时输入态，解锁/离开即清空） */
    char         pin_buf[PIN_LOCK_MAX_LEN + 1];
    uint8_t      pin_len;
    uint32_t     shake_until_ms;
    char         status_msg[40];

    /* 渲染脏区优化跟踪 */
    bool         screen_off_drawn;
    int16_t      aod_last_min;
    int16_t      aod_last_sec;
    bool         pin_dirty;

    lock_time_t  time;
} lock_screen_t;

void lock_screen_init(lock_screen_t* ls, uint32_t now_ms);

/** 注入当前本地时间（由 S3/main 或测试脚本调用） */
void lock_screen_set_time(lock_screen_t* ls, uint8_t hour, uint8_t min, uint8_t sec,
                          uint8_t month, uint8_t day, uint8_t wday);

/** 查询状态与面板电源意图 */
lock_state_t      lock_screen_state(const lock_screen_t* ls);
bool              lock_screen_is_locked(const lock_screen_t* ls);
lock_panel_mode_t lock_screen_panel_mode(const lock_screen_t* ls);

/** 在 UNLOCKED 状态下有用户交互时重置无操作超时计时器 */
void lock_screen_note_activity(lock_screen_t* ls, uint32_t now_ms);

/** 手动立即锁屏（进入 LOCK_SCREEN_OFF） */
void lock_screen_lock_now(lock_screen_t* ls, uint32_t now_ms);

/** 开机/亮屏态直接进入锁屏（有 PIN 进密码页，无 PIN 进壁纸解锁页） */
void lock_screen_enter_lock(lock_screen_t* ls, bool pin_enabled, uint32_t now_ms);

/** 外部救援强制解锁（与 pin_lock_force_clear 配套） */
void lock_screen_force_unlock(lock_screen_t* ls, uint32_t now_ms);

/** 抬手亮屏事件（仅在 LOCK_SCREEN_OFF 下触发 -> LOCK_AOD_CLOCK） */
bool lock_screen_on_wrist_raise(lock_screen_t* ls, uint32_t now_ms);

/** 物理按键事件（key_index 0..3）：返回 true 表示被锁屏消费 */
bool lock_screen_on_key(lock_screen_t* ls, uint8_t key_index, uint32_t now_ms);

/**
 * @brief 触摸事件入口（返回 true 表示被锁屏拦截消费）。
 * @param gesture app_touch_gesture_t（1=TAP, 2=SWIPE, 3=LONG_PRESS）
 * @param dir     app_touch_swipe_dir_t（滑动方向，非滑动传 TOUCH_SWIPE_NONE）
 * @param x,y     屏幕像素坐标（0..UI_W-1, 0..UI_H-1）
 */
bool lock_screen_on_touch(lock_screen_t* ls, int gesture, app_touch_swipe_dir_t dir,
                          int x, int y, uint32_t now_ms, pin_lock_t* pin);

/** 周期驱动（自动息屏/AOD 超时/PIN 冷却倒计时/220ms 过渡动画完成检查） */
void lock_screen_tick(lock_screen_t* ls, uint32_t now_ms,
                      const cpet_config_t* cfg, pin_lock_t* pin);

/**
 * @brief 渲染当前锁屏画面到画布（仅在 lock_screen_is_locked() 时调用）。
 *        内置脏区优化：SCREEN_OFF 仅黑屏一次；AOD 仅时钟变化或切入时重绘。
 */
void lock_screen_render(lock_screen_t* ls, ui_render_t* r, uint32_t now_ms,
                        const cpet_config_t* cfg, const pin_lock_t* pin,
                        const cwp_anim_t* custom_wp);

/** 辅助：根据坐标命中九宫格按键（返回 '0'..'9'，'C'=取消，'B'=退格，'K'=确认，0=未命中） */
char lock_screen_pin_hit_test(int x, int y);

#ifdef __cplusplus
}
#endif

#endif /* CPET_LOCK_SCREEN_H */
