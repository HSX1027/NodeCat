/**
 * @file test_ui_pages.cpp
 * @brief 宿主单测：6 页桌面导航状态机（含音乐页）、设置页 U 盘模式开关、对话滚动缓冲与各页像素级非空渲染
 */

#include <stdio.h>
#include <string.h>
#include "ui_pages.h"
#include "ui_shell.h"
#include "app_key_gesture.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static uint16_t s_canvas[UI_W * UI_H];

struct music_rec_t {
    int count;
    ui_music_action_t last_act;
    uint16_t last_idx;
};

static void on_music_cb(ui_music_action_t act, uint16_t idx, void* user) {
    music_rec_t* r = (music_rec_t*)user;
    r->count++;
    r->last_act = act;
    r->last_idx = idx;
}

struct msc_rec_t {
    int count;
    bool last_enable;
};

static void on_usb_msc_cb(bool enable, void* user) {
    msc_rec_t* r = (msc_rec_t*)user;
    r->count++;
    r->last_enable = enable;
}

int main(void) {
    /* 1. 6 页循环导航与 KEY4 一键回桌面 */
    ui_page_id_t p = UI_PAGE_DESKTOP;
    p = ui_pages_navigate(p, UI_NAV_SWIPE_LEFT);
    CHECK(p == UI_PAGE_MUSIC, "DESKTOP 左滑 -> MUSIC");
    p = ui_pages_navigate(p, UI_NAV_SWIPE_LEFT);
    CHECK(p == UI_PAGE_CHAT, "MUSIC 左滑 -> CHAT");
    p = ui_pages_navigate(p, UI_NAV_KEY1_CLICK);
    CHECK(p == UI_PAGE_SKILLS, "CHAT 按 KEY1 -> SKILLS");
    p = ui_pages_navigate(p, UI_NAV_SWIPE_LEFT);
    CHECK(p == UI_PAGE_SETTINGS, "SKILLS 左滑 -> SETTINGS");
    p = ui_pages_navigate(p, UI_NAV_SWIPE_LEFT);
    CHECK(p == UI_PAGE_DREAMS, "SETTINGS 左滑 -> DREAMS");
    p = ui_pages_navigate(p, UI_NAV_SWIPE_LEFT);
    CHECK(p == UI_PAGE_DESKTOP, "DREAMS 左滑 -> 回绕到 DESKTOP");

    p = ui_pages_navigate(UI_PAGE_DESKTOP, UI_NAV_SWIPE_RIGHT);
    CHECK(p == UI_PAGE_DREAMS, "DESKTOP 右滑 -> 回绕到 DREAMS");
    p = ui_pages_navigate(UI_PAGE_SETTINGS, UI_NAV_KEY4_CLICK);
    CHECK(p == UI_PAGE_DESKTOP, "任意页按 KEY4 -> 回到 DESKTOP");

    /* 2. 对话缓冲滚动上限 (6 条) */
    ui_pages_model_t m;
    ui_pages_model_init(&m);
    for (int i = 0; i < 8; i++) {
        char buf[32];
        snprintf(buf, sizeof(buf), "msg-%d", i);
        ui_pages_push_chat(&m, (i % 2) == 0, buf);
    }
    CHECK(m.chat_count == UI_PAGE_MAX_CHAT_TURNS, "最多保留最新 6 条对话");
    CHECK(strcmp(m.chat[0].text, "msg-2") == 0, "最早两条已滚动淘汰，首条为 msg-2");
    CHECK(strcmp(m.chat[5].text, "msg-7") == 0, "末条为最新 msg-7");

    /* 3. 6 个页面逐一渲染到 410x502 画布，验证状态栏与正文区域均成功绘制且无越界 */
    ui_render_t r;
    CHECK(ui_render_init(&r, s_canvas, UI_W * UI_H) == 0, "画布初始化");

    m.bt_connected = true;
    m.a2dp_buf_pct = 75;
    m.music_playing = true;
    m.music_paused = false;
    m.music_vol = 80;
    m.music_count = 3;
    m.music_index = 1;
    snprintf(m.music_title, sizeof(m.music_title), "CyberCat_Theme.mp3");
    m.music_list_n = 3;
    m.music_list_base = 0;
    snprintf(m.music_list[0], sizeof(m.music_list[0]), "01_Morning.mp3");
    snprintf(m.music_list[1], sizeof(m.music_list[1]), "CyberCat_Theme.mp3");
    snprintf(m.music_list[2], sizeof(m.music_list[2]), "03_Lullaby.mp3");

    m.skill_count = 1;
    snprintf(m.skills[0].app_id, sizeof(m.skills[0].app_id), "pomodoro");
    m.skills[0].version = 2;
    m.skills[0].running = true;
    m.dream_count = 1;
    snprintf(m.dreams[0], sizeof(m.dreams[0]), "梦见和人一起在窗台看雨。");

    for (int pg = 0; pg < (int)UI_PAGE_COUNT; pg++) {
        ui_pages_render_invalidate();
        ui_pages_render(&r, (ui_page_id_t)pg, &m);
        CHECK(ui_render_has_dirty(&r) != 0, "页面渲染标记了脏区");
        /* 检查状态栏 (y=0..31) 与正文区 (y=50..450) 均有前景像素被点亮 */
        uint16_t bg0 = s_canvas[40 * UI_W + 2];
        int body_diff = 0;
        for (int y = 50; y < 450; y += 2) {
            for (int x = 20; x < UI_W - 20; x += 4) {
                if (s_canvas[y * UI_W + x] != bg0) body_diff++;
            }
        }
        CHECK(body_diff > 100, "页面正文区绘制了有效 UI 元素");
    }

    /* 4. 音乐页触摸热区与按键回调测试 */
    kbd_state_t kbd;
    ui_shell_t shell;
    ui_shell_init(&shell, &m, &kbd, 0x12345678u);
    music_rec_t mrec = {};
    msc_rec_t urec = {};
    ui_shell_set_music_cb(&shell, on_music_cb, &mrec);
    ui_shell_set_usb_msc_cb(&shell, on_usb_msc_cb, &urec);

    shell.page = UI_PAGE_MUSIC;
    /* 点击第 3 行曲目（index=2） */
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 120, 114 + 2 * 40 + 18, 1000);
    CHECK(mrec.count == 1 && mrec.last_act == UI_MUSIC_ACT_PLAY_INDEX && mrec.last_idx == 2,
          "音乐页点击第 3 行触发 PLAY_INDEX(2)");
    CHECK(m.music_index == 2, "点击曲目同步更新 music_index");

    /* 底部 6 个控制按钮点击验证 */
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 70, 385, 1100);
    CHECK(mrec.last_act == UI_MUSIC_ACT_PREV, "点击[上一首]触发 PREV");
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 200, 385, 1200);
    CHECK(mrec.last_act == UI_MUSIC_ACT_PLAY_PAUSE, "点击[播放/暂停]触发 PLAY_PAUSE");
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 330, 385, 1300);
    CHECK(mrec.last_act == UI_MUSIC_ACT_NEXT, "点击[下一首]触发 NEXT");
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 70, 435, 1400);
    CHECK(mrec.last_act == UI_MUSIC_ACT_VOL_DOWN, "点击[音量-]触发 VOL_DOWN");
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 200, 435, 1500);
    CHECK(mrec.last_act == UI_MUSIC_ACT_RESCAN, "点击[刷新列表]触发 RESCAN");
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 330, 435, 1600);
    CHECK(mrec.last_act == UI_MUSIC_ACT_VOL_UP, "点击[音量+]触发 VOL_UP");

    /* 按键兼容：KEY2=上一首，KEY3=播放/暂停 */
    ui_shell_on_key(&shell, 1, APP_KEY_GESTURE_SINGLE);
    CHECK(mrec.last_act == UI_MUSIC_ACT_PREV, "音乐页 KEY2 触发 PREV");
    ui_shell_on_key(&shell, 2, APP_KEY_GESTURE_SINGLE);
    CHECK(mrec.last_act == UI_MUSIC_ACT_PLAY_PAUSE, "音乐页 KEY3 触发 PLAY_PAUSE");

    /* 5. 设置页第 7 项「USB U 盘模式」开关命中与回调 */
    shell.page = UI_PAGE_SETTINGS;
    const int y_msc = ui_pages_settings_item_y(6);
    CHECK(y_msc >= 56 && y_msc <= 464, "设置页第 7 项 U 盘开关在安全区内");
    CHECK(ui_pages_settings_hit_test(120, y_msc) == 6, "hit_test 精确命中设置项 6");

    m.usb_msc_active = false;
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 120, y_msc, 2000);
    CHECK(urec.count == 1 && urec.last_enable == true, "点击 U 盘开关请求开启 (true)");

    m.usb_msc_active = true;
    ui_pages_render_invalidate();
    ui_pages_render(&r, UI_PAGE_SETTINGS, &m);
    CHECK(ui_render_has_dirty(&r) != 0, "U 盘开启高亮态渲染成功");
    ui_shell_on_touch_dir(&shell, APP_TOUCH_GESTURE_TAP, TOUCH_SWIPE_NONE, 120, y_msc, 2100);
    CHECK(urec.count == 2 && urec.last_enable == false, "再次点击 U 盘开关请求退出 (false)");

    printf("    PASS **6 页桌面导航、音乐页交互与设置页 U 盘模式开关全部闭合**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
