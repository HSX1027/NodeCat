#ifndef CPET_UI_SHELL_H
#define CPET_UI_SHELL_H

/**
 * @file ui_shell.h
 * @brief 界面交互层：页面导航、软键盘、桌面像素猫、主题修改与回退的统一入口。
 *
 * 为什么单独成一层：
 *   真机胶水（cpet_app_glue.cpp）和 PC 仿真器（02_simulation/ui_sim）必须走同一份交互逻辑，
 *   否则仿真器里能用、真机上不能用的情况会反复出现（旧的 ui_preview/index.html 就是这样漂移的）。
 *   本层不碰硬件、不联网：需要联网的动作（发送对话、AI 猜整句）以返回值交给调用方。
 *
 * 线程：只允许在同一个任务里调用（真机是主循环）。其它任务产生的界面修改
 *       应先放进调用方自己的待处理槽，再由主循环调用 ui_shell_apply_reply()。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui_pages.h"
#include "kbd_t9.h"
#include "ui_theme.h"
#include "pet_sprite.h"
#include "app_touch_gesture.h"
#include "config_store.h"
#include "pin_lock.h"
#include "wallpaper.h"
#include "lock_screen.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UI_SHELL_NONE = 0,       /* 没有处理 */
    UI_SHELL_HANDLED,        /* 界面已更新，调用方无需动作 */
    UI_SHELL_SUBMIT_TEXT,    /* submit_text 已就绪，调用方发起一轮对话 */
    UI_SHELL_AI_GUESS        /* 调用方用 kbd->raw_digits 请求云端猜整句，再调 kbd_apply_ai_guess */
} ui_shell_action_t;

typedef enum {
    UI_MUSIC_ACT_PLAY_PAUSE = 0,
    UI_MUSIC_ACT_NEXT,
    UI_MUSIC_ACT_PREV,
    UI_MUSIC_ACT_PLAY_INDEX,
    UI_MUSIC_ACT_VOL_UP,
    UI_MUSIC_ACT_VOL_DOWN,
    UI_MUSIC_ACT_RESCAN
} ui_music_action_t;

typedef void (*ui_music_cb_t)(ui_music_action_t act, uint16_t index, void* user);
typedef void (*ui_usb_msc_cb_t)(bool enable, void* user);

typedef struct {
    ui_pages_model_t* model;          /* 由调用方持有 */
    kbd_state_t*      kbd;            /* 由调用方持有 */
    ui_page_id_t      page;
    ui_theme_store_t  themes;
    pet_sprite_t      pet;
    char              submit_text[KBD_TEXT_MAX];
    char              ui_feedback[UI_THEME_ERR_MAX]; /* 最近一次界面修改的结果（成功或被拒原因） */
    bool              ui_feedback_ok;
    uint32_t          themes_serial_saved;           /* 与 themes.serial 不同 = 需要持久化 */

    /* 手机级四态锁屏 + 安全 PIN + 动态壁纸挂接 */
    lock_screen_t     lock;
    pin_lock_t        pin;
    cpet_config_t*    cfg;                           /* 外部系统配置指针（默认指向 config_store_global()） */
    const cwp_anim_t* custom_wp;                     /* 可选 TF 卡自定义壁纸（PSRAM 缓冲由外部持有） */
    bool              cfg_dirty;                     /* 配置变更待持久化标志 */
    bool              pin_dirty;                     /* PIN blob 变更待持久化标志 */
    uint8_t           settings_cursor;               /* 设置页当前高亮项 0..5 */
    char              settings_msg[48];              /* 设置页状态提示 */

    /* 设置页 PIN 两步设置流：0=未开启 1=输入新 PIN 2=再次确认新 PIN */
    uint8_t           pin_setup_step;
    char              pin_setup_first[PIN_LOCK_MAX_LEN + 1];
    char              pin_setup_buf[PIN_LOCK_MAX_LEN + 1];
    uint8_t           pin_setup_len;
    char              pin_setup_msg[48];
    bool              pin_setup_dirty;

    /* 音乐页与 USB U 盘模式纯 C 回调（不产生反向依赖） */
    ui_music_cb_t     music_cb;
    void*             music_cb_user;
    ui_usb_msc_cb_t   usb_msc_cb;
    void*             usb_msc_cb_user;
} ui_shell_t;

void ui_shell_init(ui_shell_t* s, ui_pages_model_t* model, kbd_state_t* kbd, uint32_t seed);

/** 绑定外部系统配置与可选 TF 卡自定义壁纸 */
void ui_shell_bind_config(ui_shell_t* s, cpet_config_t* cfg);
void ui_shell_set_custom_wallpaper(ui_shell_t* s, const cwp_anim_t* wp);

/** 注册音乐页控制回调与设置页 USB U 盘模式开关回调 */
void ui_shell_set_music_cb(ui_shell_t* s, ui_music_cb_t cb, void* user);
void ui_shell_set_usb_msc_cb(ui_shell_t* s, ui_usb_msc_cb_t cb, void* user);

/** 导航键：KEY1 单击切页，KEY4 单击收起键盘或回桌面。锁屏态下拦截并转交 lock_screen。 */
ui_shell_action_t ui_shell_on_key(ui_shell_t* s, uint8_t key_index, int gesture);

/** 触摸手势（屏幕像素坐标，带显式滑动方向）。锁屏态下拦截除救援外的一切桌面交互。 */
ui_shell_action_t ui_shell_on_touch_dir(ui_shell_t* s, int gesture, app_touch_swipe_dir_t dir,
                                        int x, int y, uint32_t now_ms);

/** 触摸手势兼容入口（gesture 为 app_touch_gesture_t：1 单击 2 滑动 3 长按）。 */
ui_shell_action_t ui_shell_on_touch(ui_shell_t* s, int gesture, int x, int y, uint32_t now_ms);

/** 抬手亮屏事件（息屏下唤醒 AOD 时钟） */
bool ui_shell_on_wrist_raise(ui_shell_t* s, uint32_t now_ms);

/** 配置与 PIN 持久化脏标志（供 S3/main 写入 NVS） */
bool ui_shell_config_need_save(const ui_shell_t* s);
void ui_shell_mark_config_saved(ui_shell_t* s);
bool ui_shell_pin_need_save(const ui_shell_t* s);
void ui_shell_mark_pin_saved(ui_shell_t* s);

/** 每帧：推进像素猫（motion 可为 NULL）。 */
void ui_shell_tick(ui_shell_t* s, uint32_t now_ms, const pet_motion_t* motion);

/** 画整屏：当前页 + 桌面像素猫 + 软键盘。 */
void ui_shell_render(ui_shell_t* s, ui_render_t* r, uint32_t now_ms);

/**
 * @brief 应用一轮对话回复里与界面有关的部分。
 * @param has_face/face  对话情绪（hardware_hal.h 的 Face 编码），用于像素猫的底色表情
 * @param ui_field       信封里的 ui 字段（空串 = 不改界面）
 * @return 界面是否被修改（被拒时返回 false，原因在 s->ui_feedback 与下一轮上下文里）
 */
bool ui_shell_apply_reply(ui_shell_t* s, bool has_face, uint8_t face, const char* ui_field,
                          uint32_t now_ms);

/** 注入每轮对话的界面与桌面猫上下文。 */
size_t ui_shell_context(const ui_shell_t* s, uint32_t now_ms, char* out, size_t cap);

/** 主题历史持久化。 */
bool   ui_shell_load_themes(ui_shell_t* s, const char* json, size_t len);
size_t ui_shell_save_themes(ui_shell_t* s, char* out, size_t cap);
bool   ui_shell_themes_need_save(const ui_shell_t* s);

#ifdef __cplusplus
}
#endif

#endif /* CPET_UI_SHELL_H */
