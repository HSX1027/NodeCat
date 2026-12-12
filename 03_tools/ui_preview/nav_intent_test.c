/**
 * @file nav_intent_test.c
 * @brief 输入翻译层（手势/按键 -> ui_intent_t）的宿主断言。
 *
 * 为什么单独一个文件：`nav_test.c` 断言的是**状态机**（dispatch/浮层/栈），
 * 这里断言的是**翻译层**（谁按了什么 -> 什么意图 -> 什么动作），
 * 两层分开跑，谁的改动坏了哪一层一眼就能看出来。
 *
 * 覆盖：
 *   [CODE]  编码与 touch_gesture_t / app_key_gesture_t 逐值对齐
 *   [KEY]   K1..K4 × 单击/长按/双击 -> 意图
 *   [TOUCH] 三带命中 + 长按/滑动方向
 *   [DEAD]  死区（圆角外 / 安全边距外）一律不产生意图 —— L 号：避免假命中
 *   [E2E]   从触摸层一路走到 dispatch：翻 6 次回 HOME
 *   [BUSY]  调用方先开 BUSY，失败必须回列表可重试
 *   [VIEW]  只读访问器
 *
 * 用法（无需板子）：
 *   g++ -O1 -std=c++17 -w -I <v55>\main nav_intent_test.c <v55>\main\ui_nav.c -o nav_intent_test.exe
 */

#include <stdio.h>
#include <string.h>

#include "ui_nav.h"
#include "ui_panel_geom.h"
#include "ui_render.h"     /* UI_W / UI_H：与 ui_panel_geom.h 的 410/502 是同一块屏 */

static int g_pass = 0;
static int g_fail = 0;

static void ok(const char *what, bool cond) {
    if (cond) { printf("  PASS  %s\n", what); g_pass++; }
    else      { printf("  FAIL  %s\n", what); g_fail++; }
}

int main(void) {
    printf("== ui_nav intent mapping assertions ==\n");

    /* ── 编码对齐 ─────────────────────────────────────────────────── */
    {
        printf("\n[CODE] 编码与平台头逐值对齐\n");
        /* touch_gesture_t: NONE=0 TAP=1 SWIPE=2 LONG_PRESS=3
         * app_key_gesture_t: NONE=0 SINGLE=1 LONG=2 DOUBLE=3
         * 两个空间不同，这里逐值钉死，改任何一边都会在这里炸。 */
        ok("TAP=1",         UI_NAV_TOUCH_TAP == 1);
        ok("SWIPE=2",       UI_NAV_TOUCH_SWIPE == 2);
        ok("LONG_PRESS=3",  UI_NAV_TOUCH_LONG_PRESS == 3);
        ok("KEY SINGLE=1",  UI_NAV_KEY_SINGLE == 1);
        ok("KEY LONG=2",    UI_NAV_KEY_LONG == 2);
        ok("KEY DOUBLE=3",  UI_NAV_KEY_DOUBLE == 3);
        ok("DIR LEFT=1",    UI_NAV_DIR_LEFT == 1);
        ok("DIR RIGHT=2",   UI_NAV_DIR_RIGHT == 2);
        /* 三带分界必须由几何真源算出（不是拍的数）：
         *   上带下沿 = UI_SAFE_Y + 状态栏卡(32)；下带上沿 = UI_H - UI_SAFE_Y - 提示条卡(32) */
        ok("ZONE TOP = UI_SAFE_Y+32", UI_NAV_ZONE_TOP_H == UI_SAFE_Y + 32);
        ok("ZONE HINT = UI_H-UI_SAFE_Y-32", UI_NAV_ZONE_HINT_Y == UI_H - UI_SAFE_Y - 32);
        ok("两带都在安全区内",
           UI_NAV_ZONE_TOP_H > UI_SAFE_Y && UI_NAV_ZONE_HINT_Y < UI_H - UI_SAFE_Y);
    }

    /* ── 按键 ─────────────────────────────────────────────────────── */
    {
        printf("\n[KEY] K1..K4 -> 意图\n");
        ok("K1 单击 = NAV_NEXT",    ui_nav_intent_from_key(0, UI_NAV_KEY_SINGLE) == UI_INTENT_NAV_NEXT);
        ok("K1 长按 = NAV_PREV",    ui_nav_intent_from_key(0, UI_NAV_KEY_LONG) == UI_INTENT_NAV_PREV);
        ok("K1 双击 = ACTIVATE",    ui_nav_intent_from_key(0, UI_NAV_KEY_DOUBLE) == UI_INTENT_ACTIVATE);
        ok("K2 单击 = FOCUS_NEXT",  ui_nav_intent_from_key(1, UI_NAV_KEY_SINGLE) == UI_INTENT_FOCUS_NEXT);
        ok("K2 长按 = LONG",        ui_nav_intent_from_key(1, UI_NAV_KEY_LONG) == UI_INTENT_LONG);
        ok("K3 单击 = FOCUS_PREV",  ui_nav_intent_from_key(2, UI_NAV_KEY_SINGLE) == UI_INTENT_FOCUS_PREV);
        ok("K3 长按 = BACK",        ui_nav_intent_from_key(2, UI_NAV_KEY_LONG) == UI_INTENT_BACK);
        ok("K4 单击 = NAV_HOME",    ui_nav_intent_from_key(3, UI_NAV_KEY_SINGLE) == UI_INTENT_NAV_HOME);
        ok("K4 长按 = BACK",        ui_nav_intent_from_key(3, UI_NAV_KEY_LONG) == UI_INTENT_BACK);
        ok("不存在的键 = NONE",     ui_nav_intent_from_key(9, UI_NAV_KEY_SINGLE) == UI_INTENT_NONE);
        ok("未构成手势 = NONE",     ui_nav_intent_from_key(0, 0) == UI_INTENT_NONE);
    }

    /* ── 触摸三带 ─────────────────────────────────────────────────── */
    {
        printf("\n[TOUCH] 三带 + 长按 + 滑动方向\n");
        ok("页体轻点 = ACTIVATE",  ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, UI_NAV_DIR_NONE, 205, 250) == UI_INTENT_ACTIVATE);
        ok("状态栏卡轻点 = BACK",  ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, UI_NAV_DIR_NONE, 205, 30) == UI_INTENT_BACK);
        ok("页体上沿(60) = ACTIVATE", ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, UI_NAV_DIR_NONE, 205, 60) == UI_INTENT_ACTIVATE);
        ok("提示条卡轻点 = NAV_NEXT", ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, UI_NAV_DIR_NONE, 205, 468) == UI_INTENT_NAV_NEXT);
        ok("长按 = NAV_PREV",      ui_nav_intent_from_touch(UI_NAV_TOUCH_LONG_PRESS, UI_NAV_DIR_NONE, 205, 250) == UI_INTENT_NAV_PREV);
        ok("左滑 = NAV_PREV",      ui_nav_intent_from_touch(UI_NAV_TOUCH_SWIPE, UI_NAV_DIR_LEFT, 205, 250) == UI_INTENT_NAV_PREV);
        ok("右滑 = NAV_NEXT",      ui_nav_intent_from_touch(UI_NAV_TOUCH_SWIPE, UI_NAV_DIR_RIGHT, 205, 250) == UI_INTENT_NAV_NEXT);
        ok("方向未知按右滑",       ui_nav_intent_from_touch(UI_NAV_TOUCH_SWIPE, UI_NAV_DIR_NONE, 205, 250) == UI_INTENT_NAV_NEXT);
        ok("手势 0 = NONE",        ui_nav_intent_from_touch(0, UI_NAV_DIR_NONE, 205, 250) == UI_INTENT_NONE);
    }

    /* ── 死区 ─────────────────────────────────────────────────────── */
    {
        printf("\n[DEAD] 圆角外 / 安全区外 = 假命中，必须丢弃\n");
        /* 四个角：R=26 的圆角之外 */
        ok("左上 (0,0)",        ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, 0, 0, 0) == UI_INTENT_NONE);
        ok("右上 (409,0)",      ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, 0, 409, 0) == UI_INTENT_NONE);
        ok("左下 (0,501)",      ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, 0, 0, 501) == UI_INTENT_NONE);
        ok("右下 (409,501)",    ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, 0, 409, 501) == UI_INTENT_NONE);
        /* 安全边距（UI_SAFE_X=12 / UI_SAFE_Y=18）之外 */
        ok("左边距内 (5,250)",  ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, 0, 5, 250) == UI_INTENT_NONE);
        ok("右边距内 (405,250)",ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, 0, 405, 250) == UI_INTENT_NONE);
        ok("上边距内 (205,8)",  ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, 0, 205, 8) == UI_INTENT_NONE);
        /* 底部提示条 470..501，但安全区止于 483 */
        ok("提示条安全段 (205,475) 有效", ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, 0, 205, 475) == UI_INTENT_NAV_NEXT);
        ok("提示条超安全区 (205,495) 无效",
           ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, 0, 205, 495) == UI_INTENT_NONE);
        /* 死区对长按/滑动同样有效（不能"换个手势就绕过"）*/
        ok("死区长按也丢弃",    ui_nav_intent_from_touch(UI_NAV_TOUCH_LONG_PRESS, 0, 0, 501) == UI_INTENT_NONE);
        ok("死区滑动也丢弃",    ui_nav_intent_from_touch(UI_NAV_TOUCH_SWIPE, UI_NAV_DIR_LEFT, 2, 2) == UI_INTENT_NONE);
        /* 同一条规则由 ui_panel_safe 提供，不是这里另写一套 */
        ok("与 ui_panel_safe 一致", ui_panel_safe(205, 250) && !ui_panel_safe(0, 0));
    }

    /* ── 端到端：从触摸层翻页 ──────────────────────────────────────── */
    {
        printf("\n[E2E] 触摸层 -> dispatch 翻页闭环\n");
        ui_nav_t n; ui_nav_init(&n);
        int all_render = 1;
        for (int i = 0; i < (int)UI_SCR_COUNT; ++i) {
            const ui_intent_t in = ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, 0, 205, 475);
            if (ui_nav_dispatch(&n, in, 1000) != UI_ACT_RENDER) all_render = 0;
        }
        ok("6 次提示条轻点都产生 RENDER", all_render);
        ok("翻 6 次回 HOME", n.screen == UI_SCR_HOME);
        ok("栈深不超过上限", n.depth <= UI_NAV_STACK_MAX);

        /* 死区点击必须**什么都不发生**（不换页、不给动作）*/
        const ui_intent_t dead = ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, 0, 1, 1);
        ok("死区点 -> 意图 NONE", dead == UI_INTENT_NONE);
        ok("死区点 -> 动作 NONE", ui_nav_dispatch(&n, dead, 1000) == UI_ACT_NONE);
        ok("死区点不改屏幕", n.screen == UI_SCR_HOME);

        /* K4 单击 -> 回 HOME；K1 单击 -> 下一页 */
        ok("K1 单击翻到 PET", ui_nav_dispatch(&n, ui_nav_intent_from_key(0, 1), 1000) == UI_ACT_RENDER &&
                              n.screen == UI_SCR_PET);
        ok("K4 单击回 HOME", ui_nav_dispatch(&n, ui_nav_intent_from_key(3, 1), 1000) == UI_ACT_RENDER &&
                             n.screen == UI_SCR_HOME);
    }

    /* ── BUSY：调用方先开，失败必须回列表可重试 ────────────────────── */
    {
        printf("\n[BUSY] begin_busy 与失败恢复\n");
        ui_nav_t n; ui_nav_init(&n);
        n.screen = UI_SCR_APPS; n.stack[0] = UI_SCR_APPS;
        ui_nav_set_focus_count(&n, UI_SCR_APPS, 3);
        ui_nav_begin_busy(&n);
        ok("begin_busy 置 BUSY", ui_nav_overlay(&n) == UI_OVL_BUSY);
        ok("BUSY 中 BACK 只发取消信号",
           ui_nav_dispatch(&n, UI_INTENT_BACK, 1000) == UI_ACT_TOAST && n.cancel_pending);
        ok("取消中仍停在 BUSY（等确认）", ui_nav_overlay(&n) == UI_OVL_BUSY);
        ui_nav_app_failed(&n, "APP RUNTIME NOT LINKED", 1100);
        ok("失败清浮层", ui_nav_overlay(&n) == UI_OVL_NONE);
        ok("失败不在运行态", !n.app_running && ui_nav_running_app(&n) == -1);
        ok("失败给 toast 且未过期", ui_nav_toast_active(&n, 1200));
        ok("toast 文本 = 失败原因",
           strcmp(ui_nav_toast_text(&n), "APP RUNTIME NOT LINKED") == 0);
        /* 可重试：再点一次仍然走到 OPEN_APP */
        n.focus = 1;
        ok("失败后仍可重试", ui_nav_dispatch(&n, UI_INTENT_ACTIVATE, 1300) == UI_ACT_OPEN_APP);
    }

    /* ── 只读视图 ─────────────────────────────────────────────────── */
    {
        printf("\n[VIEW] 只读访问器\n");
        ui_nav_t n; ui_nav_init(&n);
        ok("初始 screen=HOME", ui_nav_screen(&n) == UI_SCR_HOME);
        ok("初始 overlay=NONE", ui_nav_overlay(&n) == UI_OVL_NONE);
        ok("初始 focus=0", ui_nav_focus(&n) == 0);
        ok("focus_count 未设置=0", ui_nav_focus_count_of(&n, UI_SCR_APPS) == 0);
        ok("focus_count 越界=0", ui_nav_focus_count_of(&n, (ui_scr_t)99) == 0);
        ok("toast 文本空串", strcmp(ui_nav_toast_text(&n), "") == 0);
        ok("NULL 安全",
           ui_nav_screen(NULL) == UI_SCR_HOME && ui_nav_overlay(NULL) == UI_OVL_NONE &&
           ui_nav_focus(NULL) == 0 && ui_nav_focus_count_of(NULL, UI_SCR_HOME) == 0 &&
           strcmp(ui_nav_toast_text(NULL), "") == 0);
        ui_nav_set_focus_count(&n, UI_SCR_APPS, 4);
        ok("focus_count 设置生效", ui_nav_focus_count_of(&n, UI_SCR_APPS) == 4);
    }

    printf("\n================ RESULT ================\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
