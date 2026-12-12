/**
 * @file test_lock_screen.cpp
 * @brief 宿主单测：手机级四态锁屏完整流转 + 220ms 缓动转场 + 脏区优化 + 设置页交互与 PIN 两步设置流
 */

#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
#include "lock_screen.h"
#include "ui_shell.h"
#include "app_key_gesture.h"
#include "app_touch_gesture.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { ++g_pass; } \
    else { ++g_fail; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static void tap_pin_char(ui_shell_t* s, char ch, uint32_t now_ms) {
    int x = 0, y = 0;
    if (ch == 'K') { x = 330; y = 110; }
    else {
        static const char kMap[4][3] = {
            {'1','2','3'}, {'4','5','6'}, {'7','8','9'}, {'C','0','B'}
        };
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 3; ++c) {
                if (kMap[r][c] == ch) {
                    x = 45 + c * (96 + 16) + 48;
                    y = 186 + r * (58 + 12) + 29;
                }
            }
        }
    }
    CHECK(lock_screen_pin_hit_test(x, y) == ch, "九宫格命中测试准确");
    ui_shell_on_touch_dir(s, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, x, y, now_ms);
}

int main(void) {
    printf("=== test_lock_screen 单元测试 ===\n");

    std::vector<uint16_t> canvas(UI_W * UI_H, 0);
    ui_render_t r;
    CHECK(ui_render_init(&r, canvas.data(), canvas.size()) == 0, "画布初始化成功");

    cpet_config_t cfg;
    config_store_init_defaults(&cfg);
    cfg.lock_enabled = true;
    cfg.screen_off_sec = 30;
    cfg.aod_timeout_sec = 8;
    cfg.wallpaper_id = WP_STARFIELD;

    ui_pages_model_t model;
    ui_pages_model_init(&model);
    kbd_state_t kbd;
    memset(&kbd, 0, sizeof(kbd));
    kbd_close(&kbd);

    ui_shell_t shell;
    ui_shell_init(&shell, &model, &kbd, 12345);
    ui_shell_bind_config(&shell, &cfg);
    lock_screen_set_time(&shell.lock, 9, 41, 0, 12, 5, 6);

    /* 1. UNLOCKED 超时自动进 SCREEN_OFF + 黑屏仅标脏一次 */
    ui_shell_tick(&shell, 0, nullptr);
    CHECK(lock_screen_state(&shell.lock) == LOCK_UNLOCKED, "初始为 UNLOCKED");
    ui_shell_tick(&shell, 29999, nullptr);
    CHECK(lock_screen_state(&shell.lock) == LOCK_UNLOCKED, "29.999s 尚未息屏");
    ui_shell_tick(&shell, 30000, nullptr);
    CHECK(lock_screen_state(&shell.lock) == LOCK_SCREEN_OFF, "30s 超时进入 LOCK_SCREEN_OFF");
    CHECK(lock_screen_panel_mode(&shell.lock) == LOCK_PANEL_OFF, "面板电源意图 = OFF");

    ui_render_clear_dirty(&r);
    ui_shell_render(&shell, &r, 30000);
    CHECK(ui_render_has_dirty(&r) == 1, "SCREEN_OFF 首次渲染标脏黑屏");
    ui_render_clear_dirty(&r);
    ui_shell_render(&shell, &r, 30016);
    CHECK(ui_render_has_dirty(&r) == 0, "SCREEN_OFF 后续帧不重复标脏");

    /* 2. SCREEN_OFF -> 首次轻触 -> AOD_CLOCK -> AOD 超时回 SCREEN_OFF */
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 200, 250, 31000);
    CHECK(lock_screen_state(&shell.lock) == LOCK_AOD_CLOCK, "首次轻触进入 AOD_CLOCK");
    CHECK(lock_screen_panel_mode(&shell.lock) == LOCK_PANEL_AOD, "面板电源意图 = AOD");

    ui_render_clear_dirty(&r);
    ui_shell_render(&shell, &r, 31000);
    CHECK(ui_render_has_dirty(&r) == 1, "AOD 首次切入标脏绘制时钟");
    ui_render_clear_dirty(&r);
    ui_shell_render(&shell, &r, 31016);
    CHECK(ui_render_has_dirty(&r) == 0, "AOD 同分同秒不重复标脏");

    ui_shell_tick(&shell, 39000, nullptr);
    CHECK(lock_screen_state(&shell.lock) == LOCK_SCREEN_OFF, "AOD 超时 8s 回到 SCREEN_OFF");

    /* 3. 抬手唤醒 -> AOD -> 再点击 -> WALLPAPER (220ms 缓动) -> 无 PIN 滑动直接解锁 */
    CHECK(ui_shell_on_wrist_raise(&shell, 40000), "SCREEN_OFF 下抬手唤醒成功");
    CHECK(lock_screen_state(&shell.lock) == LOCK_AOD_CLOCK, "抬手进入 AOD_CLOCK");

    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 200, 250, 41000);
    CHECK(lock_screen_state(&shell.lock) == LOCK_WALLPAPER, "再点屏幕进入 LOCK_WALLPAPER");
    CHECK(shell.lock.anim_active, "启动 220ms 缓动转场动画");
    ui_shell_render(&shell, &r, 41100);
    CHECK(shell.lock.anim_active, "100ms 时动画仍在进行");
    ui_shell_render(&shell, &r, 41250);
    CHECK(!shell.lock.anim_active, "超过 220ms 动画自然结束");

    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_SWIPE, TOUCH_SWIPE_UP, 200, 120, 42000);
    CHECK(lock_screen_state(&shell.lock) == LOCK_UNLOCKED, "未设 PIN 时上滑直接解锁");

    /* 4. 物理按键在 SCREEN_OFF 下直进 WALLPAPER */
    lock_screen_lock_now(&shell.lock, 43000);
    CHECK(lock_screen_state(&shell.lock) == LOCK_SCREEN_OFF, "手动锁屏进 SCREEN_OFF");
    ui_shell_tick(&shell, 43100, nullptr);
    ui_shell_on_key(&shell, 0, APP_KEY_GESTURE_SINGLE);
    CHECK(lock_screen_state(&shell.lock) == LOCK_WALLPAPER, "物理按键直进 LOCK_WALLPAPER");
    CHECK(shell.page == UI_PAGE_DESKTOP, "锁屏态按键不穿透切页");
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_SWIPE, TOUCH_SWIPE_UP, 200, 120, 43200);
    CHECK(lock_screen_state(&shell.lock) == LOCK_UNLOCKED, "再次解锁回桌面");

    /* 5. 设置页触摸交互 + PIN 两步设置流 + 息屏/AOD/壁纸循环 */
    shell.page = UI_PAGE_SETTINGS;
    ui_shell_render(&shell, &r, 44000);
    ui_render_clear_dirty(&r);
    ui_shell_render(&shell, &r, 44016);
    CHECK(ui_render_has_dirty(&r) == 0, "静态设置页内容未变时跳过冗余全屏清屏");

    /* 点击项 2：息屏时间 30 -> 60 */
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 100, ui_pages_settings_item_y(2), 45000);
    CHECK(cfg.screen_off_sec == 60, "点击息屏时间 30s -> 60s");
    CHECK(ui_shell_config_need_save(&shell), "配置已标脏待持久化");

    /* 点击项 3：AOD 8 -> 15 */
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 100, ui_pages_settings_item_y(3), 45100);
    CHECK(cfg.aod_timeout_sec == 15, "点击 AOD 8s -> 15s");

    /* 点击项 4：壁纸 0 -> 1 */
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 100, ui_pages_settings_item_y(4), 45200);
    CHECK(cfg.wallpaper_id == WP_AURORA, "点击动态壁纸切换到 WP_AURORA");

    /* 点击项 1：进入 PIN 两步设置流，设置 4 位 PIN "2468" */
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 100, ui_pages_settings_item_y(1), 45300);
    CHECK(shell.pin_setup_step == 1, "进入 PIN 设置第 1 步");
    tap_pin_char(&shell, '2', 45400);
    tap_pin_char(&shell, '4', 45420);
    tap_pin_char(&shell, '6', 45440);
    tap_pin_char(&shell, '8', 45460);
    tap_pin_char(&shell, 'K', 45480);
    CHECK(shell.pin_setup_step == 2, "确认第 1 步进入第 2 步再次确认");
    tap_pin_char(&shell, '2', 45500);
    tap_pin_char(&shell, '4', 45520);
    tap_pin_char(&shell, '6', 45540);
    tap_pin_char(&shell, '8', 45560);
    tap_pin_char(&shell, 'K', 45580);
    CHECK(shell.pin_setup_step == 0 && pin_lock_is_enabled(&shell.pin), "两次一致完成 PIN 设置");
    CHECK(ui_shell_pin_need_save(&shell), "PIN blob 已标脏待持久化");

    /* 6. 点击项 5 立即锁屏 -> 亮屏 -> 上滑进 PIN_ENTRY -> 输错/取消/输对解锁 */
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 100, ui_pages_settings_item_y(5), 46000);
    CHECK(lock_screen_state(&shell.lock) == LOCK_SCREEN_OFF, "点击立即锁屏进入 SCREEN_OFF");
    ui_shell_tick(&shell, 46100, nullptr);
    ui_shell_on_key(&shell, 0, APP_KEY_GESTURE_SINGLE);
    CHECK(lock_screen_state(&shell.lock) == LOCK_WALLPAPER, "按键进 WALLPAPER");
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_SWIPE, TOUCH_SWIPE_UP, 200, 120, 46200);
    CHECK(lock_screen_state(&shell.lock) == LOCK_PIN_ENTRY, "有 PIN 时上滑进入 PIN_ENTRY");

    /* 输错一次 -> 仍在 PIN_ENTRY 且触发抖动 */
    tap_pin_char(&shell, '1', 46300);
    tap_pin_char(&shell, '1', 46320);
    tap_pin_char(&shell, '1', 46340);
    tap_pin_char(&shell, '1', 46360);
    tap_pin_char(&shell, 'K', 46380);
    CHECK(lock_screen_state(&shell.lock) == LOCK_PIN_ENTRY, "输错停留在 PIN_ENTRY");
    CHECK(pin_lock_fail_count(&shell.pin) == 1, "失败计数 = 1");
    CHECK(shell.lock.shake_until_ms > 46380, "触发错误抖动动效");

    /* 右滑取消回到 WALLPAPER */
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_SWIPE, TOUCH_SWIPE_RIGHT, 350, 250, 46500);
    CHECK(lock_screen_state(&shell.lock) == LOCK_WALLPAPER, "PIN 页右滑返回 WALLPAPER");

    /* 再上滑进 PIN_ENTRY 并输入正确 2468 + 确认解锁 */
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_SWIPE, TOUCH_SWIPE_UP, 200, 120, 46600);
    CHECK(lock_screen_state(&shell.lock) == LOCK_PIN_ENTRY, "再次进入 PIN_ENTRY");
    tap_pin_char(&shell, '2', 46700);
    tap_pin_char(&shell, '4', 46720);
    tap_pin_char(&shell, '6', 46740);
    tap_pin_char(&shell, '8', 46760);
    tap_pin_char(&shell, 'K', 46780);
    CHECK(lock_screen_state(&shell.lock) == LOCK_UNLOCKED, "正确 PIN 解锁成功");

    /* 7. 滑动方向助手核验 */
    {
        app_touch_state_t ts;
        app_touch_state_init(&ts);
        app_touch_gesture_t g; uint8_t reg;
        app_touch_feed(&ts, 1, 2000, 3000, 100, nullptr, &g, &reg);
        app_touch_feed(&ts, 2, 2050, 1000, 200, nullptr, &g, &reg);
        CHECK(g == APP_TOUCH_GESTURE_SWIPE && app_touch_swipe_dir(&ts) == TOUCH_SWIPE_UP, "上滑方向识别");

        app_touch_feed(&ts, 1, 2000, 1000, 300, nullptr, &g, &reg);
        app_touch_feed(&ts, 2, 2050, 3000, 400, nullptr, &g, &reg);
        CHECK(g == APP_TOUCH_GESTURE_SWIPE && app_touch_swipe_dir(&ts) == TOUCH_SWIPE_DOWN, "下滑方向识别");

        app_touch_feed(&ts, 1, 3000, 2000, 500, nullptr, &g, &reg);
        app_touch_feed(&ts, 2, 1000, 2050, 600, nullptr, &g, &reg);
        CHECK(g == APP_TOUCH_GESTURE_SWIPE && app_touch_swipe_dir(&ts) == TOUCH_SWIPE_LEFT, "左滑方向识别");

        app_touch_feed(&ts, 1, 1000, 2000, 700, nullptr, &g, &reg);
        app_touch_feed(&ts, 2, 3000, 2050, 800, nullptr, &g, &reg);
        CHECK(g == APP_TOUCH_GESTURE_SWIPE && app_touch_swipe_dir(&ts) == TOUCH_SWIPE_RIGHT, "右滑方向识别");
    }

    printf("========================================\n");
    printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
    printf("========================================\n");
    return g_fail == 0 ? 0 : 1;
}
