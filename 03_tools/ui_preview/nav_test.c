/**
 * @file nav_test.c
 * @brief ui_nav 状态机的宿主断言（不需要板子）。
 *
 * 覆盖 178 号文档里可在 PC 验证的闭环：
 *   L1 翻页、L2 应用启动的三条失败路径、L3 对话输入、L5 造功能、BUSY 取消、栈底保护
 *
 * 2026-12-04 追加（TEST 轮，见 180 号文档）：
 *   [GEOM]     触控命中：ui_panel_safe() 对四角/四边之外的点必须 false，
 *              且"安全区 ⊂ 圆角可视区"这条关系必须恒成立（换 UI_PANEL_CORNER_R 后仍成立）
 *   [KBD×NAV]  Nav 与 overlay 组合：KBD 打开时 FOCUS_NEXT/PREV 不得改动底层 focus，
 *              NAV_NEXT 必须被浮层吞掉，BACK 先关浮层且焦点保持
 *   [TOUCH×OVL] 跨层组合：死区点 / 页体轻点 / 提示条轻点 各自先过翻译层
 *              （ui_nav_intent_from_touch），再喂给 dispatch —— 浮层打开时三者
 *              都不许改动底层 screen/overlay/focus
 *   [L4]       设置 -> 滑条浮层（L4 里唯一能上宿主的半条：回读校验必须真机）
 *
 * 用法：由 build_nav_test.ps1 编译并运行，输出 PASS/FAIL 计数。
 */

#include <stdio.h>
#include <string.h>

#include "ui_nav.h"
#include "ui_panel_geom.h"   /* 触控命中判定（与固件同一份头文件，非复制） */

static int g_pass = 0;
static int g_fail = 0;

/* 画布尺寸。ui_panel_geom.h 的 inline 判定内部写的是 410/502 字面量
 * （它不包含 ui_render.h，见 180 号文档「遗留」），这里按同一组值断言；
 * 若哪天屏换了尺寸，本测试会先红 —— 这正是它该做的事。 */
#define GW 410
#define GH 502

/* 触控命中：屏上一个点算不算"可以点"。
 * 固件里 touch_bridge 把坐标归一后交给命中判定，判定口径就是这一个函数。 */
static bool touch_hits(int x, int y) { return ui_panel_safe(x, y); }

static void ok(const char *what, bool cond) {
    if (cond) { printf("  PASS  %s\n", what); g_pass++; }
    else      { printf("  FAIL  %s\n", what); g_fail++; }
}

int main(void) {
    printf("== ui_nav skeleton assertions ==\n");

    /* ── L1 翻页闭环：翻 6 次回原点 ───────────────────────────────── */
    {
        printf("\n[L1] 翻页闭环\n");
        ui_nav_t n; ui_nav_init(&n);
        ok("初始在 HOME", n.screen == UI_SCR_HOME);
        for (int i = 0; i < (int)UI_SCR_COUNT; i++) {
            ui_nav_dispatch(&n, UI_INTENT_NAV_NEXT, 1000);
        }
        ok("NAV_NEXT x6 回到 HOME", n.screen == UI_SCR_HOME);
        ok("栈不无限增长（<=4）", n.depth <= UI_NAV_STACK_MAX);

        ui_nav_dispatch(&n, UI_INTENT_NAV_PREV, 1000);
        ok("NAV_PREV 环绕到 SETTINGS", n.screen == UI_SCR_SETTINGS);
    }

    /* ── 栈底保护：HOME 再按 BACK 不应出事 ────────────────────────── */
    {
        printf("\n[栈] 栈底保护\n");
        ui_nav_t n; ui_nav_init(&n);
        const ui_nav_action_t a = ui_nav_dispatch(&n, UI_INTENT_BACK, 1000);
        ok("栈底 BACK 返回 NONE", a == UI_ACT_NONE);
        ok("栈底 BACK 后仍在 HOME", n.screen == UI_SCR_HOME);
    }

    /* ── L2 应用启动：空列表 -> 造功能 ────────────────────────────── */
    {
        printf("\n[L2a] APPS 空列表 -> 造功能\n");
        ui_nav_t n; ui_nav_init(&n);
        n.screen = UI_SCR_APPS; n.stack[0] = UI_SCR_APPS;
        ui_nav_set_focus_count(&n, UI_SCR_APPS, 0);
        const ui_nav_action_t a = ui_nav_dispatch(&n, UI_INTENT_ACTIVATE, 1000);
        ok("ACTIVATE -> BUILD_APP", a == UI_ACT_BUILD_APP);
        ok("同时打开 KBD 浮层", n.overlay == UI_OVL_KBD);
    }

    /* ── L2 应用启动：有列表 -> OPEN_APP ──────────────────────────── */
    {
        printf("\n[L2b] APPS 有 3 个应用\n");
        ui_nav_t n; ui_nav_init(&n);
        n.screen = UI_SCR_APPS; n.stack[0] = UI_SCR_APPS;
        ui_nav_set_focus_count(&n, UI_SCR_APPS, 4);   /* 0=造功能, 1..3=应用 */
        ui_nav_dispatch(&n, UI_INTENT_FOCUS_NEXT, 1000);  /* focus=1 */
        const ui_nav_action_t a = ui_nav_dispatch(&n, UI_INTENT_ACTIVATE, 1000);
        ok("ACTIVATE -> OPEN_APP", a == UI_ACT_OPEN_APP);
        ok("pending_app = focus-1 = 0", n.pending_app == 0);
    }

    /* ── L2 失败路径：失败后必须回到列表且可重试 ──────────────────── */
    {
        printf("\n[L2c] 启动失败的恢复\n");
        ui_nav_t n; ui_nav_init(&n);
        n.screen = UI_SCR_APPS; n.stack[0] = UI_SCR_APPS;
        ui_nav_set_focus_count(&n, UI_SCR_APPS, 2);
        n.overlay = UI_OVL_BUSY;                 /* 假装已在启动中 */
        ui_nav_app_failed(&n, "NO CAPABILITY", 1000);
        ok("失败后清掉 BUSY 浮层", n.overlay == UI_OVL_NONE);
        ok("失败后不在运行态", !n.app_running);
        ok("失败给出 toast", ui_nav_toast_active(&n, 1100));
        /* 可重试：再按一次 ACTIVATE 仍能得到 OPEN_APP */
        n.focus = 1;
        const ui_nav_action_t a2 = ui_nav_dispatch(&n, UI_INTENT_ACTIVATE, 1200);
        ok("失败后仍可重试（OPEN_APP）", a2 == UI_ACT_OPEN_APP);
    }

    /* ── L2 成功路径 + 退出 ───────────────────────────────────────── */
    {
        printf("\n[L2d] 启动成功 -> 退出\n");
        ui_nav_t n; ui_nav_init(&n);
        n.screen = UI_SCR_APPS; n.stack[0] = UI_SCR_APPS;
        ui_nav_app_started(&n, 2);
        ok("进入运行态", n.app_running && ui_nav_running_app(&n) == 2);
        const ui_nav_action_t a = ui_nav_dispatch(&n, UI_INTENT_BACK, 1300);
        ok("BACK -> QUIT_APP", a == UI_ACT_QUIT_APP);
        ui_nav_app_stopped(&n);
        ok("退出后回空闲", !n.app_running && ui_nav_running_app(&n) == -1);
    }

    /* ── BUSY 取消：不能立刻关，要发取消信号 ──────────────────────── */
    {
        printf("\n[BUSY] 取消语义\n");
        ui_nav_t n; ui_nav_init(&n);
        n.overlay = UI_OVL_BUSY;
        const ui_nav_action_t a = ui_nav_dispatch(&n, UI_INTENT_BACK, 1400);
        ok("BUSY 中 BACK 不直接关浮层", n.overlay == UI_OVL_BUSY);
        ok("置 cancel_pending", n.cancel_pending);
        ok("返回 TOAST（提示取消中）", a == UI_ACT_TOAST);
    }

    /* ── L3 对话闭环：打开输入法并可退回 ──────────────────────────── */
    {
        printf("\n[L3] 对话输入\n");
        ui_nav_t n; ui_nav_init(&n);
        n.screen = UI_SCR_CHAT; n.stack[0] = UI_SCR_CHAT;
        const ui_nav_action_t a = ui_nav_dispatch(&n, UI_INTENT_ACTIVATE, 1500);
        ok("CHAT ACTIVATE -> OPEN_OVL", a == UI_ACT_OPEN_OVL);
        ok("浮层是 KBD", n.overlay == UI_OVL_KBD);
        const ui_nav_action_t b = ui_nav_dispatch(&n, UI_INTENT_BACK, 1600);
        ok("BACK -> CLOSE_OVL", b == UI_ACT_CLOSE_OVL);
        ok("浮层已关", n.overlay == UI_OVL_NONE);
    }

    /* ── L6 降级：ENV 点未接项 -> 说明浮层 ───────────────────────── */
    {
        printf("\n[L6] 降级说明\n");
        ui_nav_t n; ui_nav_init(&n);
        n.screen = UI_SCR_ENV; n.stack[0] = UI_SCR_ENV;
        const ui_nav_action_t a = ui_nav_dispatch(&n, UI_INTENT_ACTIVATE, 1700);
        ok("ENV ACTIVATE -> OPEN_OVL", a == UI_ACT_OPEN_OVL);
        ok("浮层是 INFO", n.overlay == UI_OVL_INFO);
    }

    /* ── NAV_HOME 全局：清栈 + 清浮层 ────────────────────────────── */
    {
        printf("\n[HOME] 全局回首页\n");
        ui_nav_t n; ui_nav_init(&n);
        ui_nav_dispatch(&n, UI_INTENT_NAV_NEXT, 1800);
        ui_nav_dispatch(&n, UI_INTENT_NAV_NEXT, 1800);
        n.overlay = UI_OVL_INFO;
        const ui_nav_action_t a = ui_nav_dispatch(&n, UI_INTENT_NAV_HOME, 1900);
        ok("NAV_HOME -> RENDER", a == UI_ACT_RENDER);
        ok("回 HOME", n.screen == UI_SCR_HOME);
        ok("栈深=1", n.depth == 1);
        ok("浮层清空", n.overlay == UI_OVL_NONE);
    }

    /* ── toast 过期 ─────────────────────────────────────────────── */
    {
        printf("\n[TOAST] 计时\n");
        ui_nav_t n; ui_nav_init(&n);
        ui_nav_toast(&n, "HELLO", 2000);
        ok("刚设置时有效", ui_nav_toast_active(&n, 2100));
        ok("超过 1.5s 失效", !ui_nav_toast_active(&n, 2000 + UI_NAV_TOAST_MS + 10));
    }

    /* ══════════════════════════════════════════════════════════════════════
     * [GEOM] 触控命中：安全区 + 圆角（179 号文档 §七-3 / 180 号文档 ①）
     *
     * 为什么这条要在宿主机测，而不是等实机：
     *   圆角外/安全边距外的点如果被判成"可点"，用户点到的是遮光层下面的死区，
     *   表现成"偶尔点不动"——这种缺陷在实机上极难复现，但在 PC 上是纯几何，
     *   可以逐像素断言。
     * ══════════════════════════════════════════════════════════════════════ */
    {
        printf("\n[GEOM] 触控命中：四角/四边外不可命中\n");

        /* 1) 四个角（遮光层吃掉的位置）必须全部落空 */
        ok("左上角 (0,0) 不可命中",                 !touch_hits(0, 0));
        ok("右上角 (409,0) 不可命中",               !touch_hits(GW - 1, 0));
        ok("左下角 (0,501) 不可命中",               !touch_hits(0, GH - 1));
        ok("右下角 (409,501) 不可命中",             !touch_hits(GW - 1, GH - 1));

        /* 2) 四条边刚出去 1 px 也必须落空（安全边距是硬边界） */
        ok("左边 x=UI_SAFE_X-1 不可命中",           !touch_hits(UI_SAFE_X - 1, 250));
        ok("右边 x=410-UI_SAFE_X 不可命中",         !touch_hits(GW - UI_SAFE_X, 250));
        ok("上边 y=UI_SAFE_Y-1 不可命中",           !touch_hits(205, UI_SAFE_Y - 1));
        ok("下边 y=502-UI_SAFE_Y 不可命中",         !touch_hits(205, GH - UI_SAFE_Y));

        /* 3) 四条边刚进去 1 px 必须命中（否则安全区等于白缩了） */
        ok("左边 x=UI_SAFE_X 命中",                 touch_hits(UI_SAFE_X, 250));
        ok("右边 x=409-UI_SAFE_X 命中",             touch_hits(GW - 1 - UI_SAFE_X, 250));
        ok("上边 y=UI_SAFE_Y 命中",                 touch_hits(205, UI_SAFE_Y));
        ok("下边 y=483 命中",                       touch_hits(205, GH - 1 - UI_SAFE_Y));

        /* 4) 画布之外一律不命中（触摸驱动越界值时不能变成"点中左上角"） */
        ok("x=-1 不可命中",                         !touch_hits(-1, 250));
        ok("x=410 不可命中",                        !touch_hits(GW, 250));
        ok("y=-1 不可命中",                         !touch_hits(205, -1));
        ok("y=502 不可命中",                        !touch_hits(205, GH));

        printf("\n[GEOM] 安全区与圆角的关系\n");

        /* 5) ui_panel_visible 的圆角确实在起作用（不是恒真函数）：
         *    R=26 时像素 (2,2) 在圆外，(24,2) 已在圆内，(26,0) 走直边。 */
        ok("圆角外 (2,2) 不可见 @R=26",             !ui_panel_visible(2, 2, UI_PANEL_CORNER_R));
        ok("圆内 (24,2) 可见 @R=26",                ui_panel_visible(24, 2, UI_PANEL_CORNER_R));
        ok("直边 (26,0) 可见 @R=26",                ui_panel_visible(26, 0, UI_PANEL_CORNER_R));
        ok("圆角外的画布边 (0,0) 不可见",           !ui_panel_visible(0, 0, UI_PANEL_CORNER_R));

        /* 6) 标定值变大后判定必须跟着收紧：把 R 当参数扫一遍安全矩形，
         *    统计"在安全矩形内、却在 R 圆外"的像素（= 会被遮光层吃掉的角）。
         *    R=26 时必须为 0（当前圆角没侵入安全区，两者互不重叠）；
         *    R=60 时必须 > 0（圆角吃进安全区 ⇒ 实机标定出更大的 R 时，
         *    必须同步缩 UI_SAFE_X/Y，不能只看"还在边距内"就放行）。
         *    这条同时守住"圆角判定没被删掉"——删掉后 R=60 那一半立刻红。 */
        ok("R=60 时安全区角 (12,18) 已落到遮光层里",
           !ui_panel_visible(UI_SAFE_X, UI_SAFE_Y, 60));
        {
            int cut26 = 0, cut60 = 0;
            for (int y = UI_SAFE_Y; y < GH - UI_SAFE_Y; ++y) {
                for (int x = UI_SAFE_X; x < GW - UI_SAFE_X; ++x) {
                    if (!ui_panel_visible(x, y, 26)) ++cut26;
                    if (!ui_panel_visible(x, y, 60)) ++cut60;
                }
            }
            ok("R=26 时圆角不侵入安全区（切角像素=0）", cut26 == 0);
            ok("R=60 时圆角侵入安全区（切角像素>0）", cut60 > 0);
            printf("        圆角切掉的像素: R26=%d  R60=%d\n", cut26, cut60);
        }

        /* 7) 恒等式：safe ⇒ visible(UI_PANEL_CORNER_R)。
         *    这是"安全区永远在可视区内"的可执行证明：将来有人把 UI_SAFE_X/Y 调小
         *    或把 R 调大而没有同步，这条会立刻红。 */
        {
            int safe_cnt = 0, unsafe_cnt = 0, violation = 0;
            for (int y = 0; y < GH; ++y) {
                for (int x = 0; x < GW; ++x) {
                    if (!ui_panel_safe(x, y)) { ++unsafe_cnt; continue; }
                    ++safe_cnt;
                    if (!ui_panel_visible(x, y, UI_PANEL_CORNER_R)) ++violation;
                }
            }
            /* R=26 时圆角弧完全落在安全区之外 ⇒ 安全区就是矩形 386x466。
             * 于是"死区比例"可精确算出（12.6%），不是拍脑袋。 */
            ok("安全像素数 = 386*466（圆角未侵入安全区）", safe_cnt == 386 * 466);
            ok("safe => visible 无一处违反", violation == 0);
            ok("死区 < 15%（安全边距的代价可接受）",
               unsafe_cnt * 100 < GW * GH * 15);
            printf("        safe=%d unsafe=%d (dead %.1f%%) violation=%d\n",
                   safe_cnt, unsafe_cnt,
                   100.0 * (double)unsafe_cnt / (double)(GW * GH), violation);
        }
    }

    /* ══════════════════════════════════════════════════════════════════════
     * [KBD×NAV] Nav 与 overlay 组合（180 号文档 ①）
     *
     * 要守的不变量：**浮层独占输入**。
     *   · KBD 打开时 FOCUS_NEXT/PREV 只能重绘，不能改底层 focus
     *     （否则"用户正在打字"和"列表选中项"会互相打脸）；
     *   · NAV_NEXT/PREV 必须被吞掉（否则打字时把页面翻走）；
     *   · BACK 先关浮层，且焦点保持 —— 关掉键盘回到列表时，选中的还是那一项；
     *   · NAV_HOME 是唯一例外：全局回首页，连浮层一起清。
     * ══════════════════════════════════════════════════════════════════════ */
    {
        printf("\n[KBD×NAV] KBD 打开时 FOCUS 不动底层焦点\n");
        ui_nav_t n; ui_nav_init(&n);
        n.screen = UI_SCR_APPS; n.stack[0] = UI_SCR_APPS;
        ui_nav_set_focus_count(&n, UI_SCR_APPS, 4);

        /* focus=0 = "让 AI 造一个" ⇒ ACTIVATE 打开键盘 */
        const ui_nav_action_t a = ui_nav_dispatch(&n, UI_INTENT_ACTIVATE, 3000);
        ok("focus=0 ACTIVATE -> BUILD_APP", a == UI_ACT_BUILD_APP);
        ok("KBD 已打开", n.overlay == UI_OVL_KBD);

        const int f0 = n.focus;
        const ui_nav_action_t r1 = ui_nav_dispatch(&n, UI_INTENT_FOCUS_NEXT, 3010);
        ok("KBD 下 FOCUS_NEXT 不改焦点", n.focus == f0);
        ok("KBD 下 FOCUS_NEXT 仍返回 RENDER（浮层要重绘）", r1 == UI_ACT_RENDER);

        for (int i = 0; i < 5; ++i) {
            ui_nav_dispatch(&n, UI_INTENT_FOCUS_PREV, 3020);
        }
        ok("KBD 下连按 5 次 FOCUS_PREV 焦点仍不动", n.focus == f0);

        /* NAV_NEXT 在浮层下必须被吞：不翻页、不关浮层、动作 NONE */
        const ui_scr_t scr_before = n.screen;
        const ui_nav_action_t r2 = ui_nav_dispatch(&n, UI_INTENT_NAV_NEXT, 3030);
        ok("KBD 下 NAV_NEXT 不翻页", n.screen == scr_before);
        ok("KBD 下 NAV_NEXT 不关浮层", n.overlay == UI_OVL_KBD);
        ok("KBD 下 NAV_NEXT 返回 NONE", r2 == UI_ACT_NONE);

        /* ACTIVATE 交给浮层（提交），不得二次打开或改焦点 */
        const ui_nav_action_t r3 = ui_nav_dispatch(&n, UI_INTENT_ACTIVATE, 3040);
        ok("KBD 下 ACTIVATE -> RENDER（交给浮层处理）", r3 == UI_ACT_RENDER);
        ok("KBD 下 ACTIVATE 不改焦点", n.focus == f0);

        /* BACK 关浮层，焦点保持 */
        const ui_nav_action_t r4 = ui_nav_dispatch(&n, UI_INTENT_BACK, 3050);
        ok("BACK -> CLOSE_OVL", r4 == UI_ACT_CLOSE_OVL);
        ok("浮层已关", n.overlay == UI_OVL_NONE);
        ok("关浮层后焦点保持", n.focus == f0);

        /* 浮层关掉之后，焦点才允许移动 */
        ui_nav_dispatch(&n, UI_INTENT_FOCUS_NEXT, 3060);
        ok("浮层关掉后 FOCUS_NEXT 生效", n.focus == f0 + 1);
    }

    /* NAV_HOME 是浮层的唯一例外：连浮层一起清，回栈底 */
    {
        printf("\n[KBD×HOME] NAV_HOME 压过浮层\n");
        ui_nav_t n; ui_nav_init(&n);
        n.screen = UI_SCR_APPS; n.stack[0] = UI_SCR_APPS;
        ui_nav_set_focus_count(&n, UI_SCR_APPS, 4);
        ui_nav_dispatch(&n, UI_INTENT_ACTIVATE, 4000);        /* 打开 KBD */
        ok("前置：KBD 已打开", n.overlay == UI_OVL_KBD);
        const ui_nav_action_t a = ui_nav_dispatch(&n, UI_INTENT_NAV_HOME, 4010);
        ok("KBD 下 NAV_HOME -> RENDER", a == UI_ACT_RENDER);
        ok("KBD 被清掉（取舍：未提交输入丢弃，见 180 号文档）", n.overlay == UI_OVL_NONE);
        ok("回 HOME 且栈深=1", n.screen == UI_SCR_HOME && n.depth == 1);
    }

    /* ══════════════════════════════════════════════════════════════════════
     * [L4] 设置 -> 亮度滑条：宿主能验的只有"开/关浮层 + 焦点不被穿透"，
     *      回读校验（|读回-设定|>容差 ⇒ 恢复旧值）必须真机。
     * ══════════════════════════════════════════════════════════════════════ */
    {
        printf("\n[L4] 设置 -> 滑条浮层（宿主部分）\n");
        ui_nav_t n; ui_nav_init(&n);
        n.screen = UI_SCR_SETTINGS; n.stack[0] = UI_SCR_SETTINGS;
        ui_nav_set_focus_count(&n, UI_SCR_SETTINGS, 4);

        const ui_nav_action_t a = ui_nav_dispatch(&n, UI_INTENT_ACTIVATE, 5000);
        ok("SETTINGS ACTIVATE -> OPEN_OVL", a == UI_ACT_OPEN_OVL);
        ok("浮层是 SLIDER", n.overlay == UI_OVL_SLIDER);

        const int f0 = n.focus;
        ui_nav_dispatch(&n, UI_INTENT_FOCUS_NEXT, 5010);
        ok("滑条下 FOCUS_NEXT 不改底层焦点", n.focus == f0);

        const ui_nav_action_t b = ui_nav_dispatch(&n, UI_INTENT_BACK, 5020);
        ok("BACK -> CLOSE_OVL", b == UI_ACT_CLOSE_OVL);
        ok("浮层已关", n.overlay == UI_OVL_NONE);
    }

    /* ══════════════════════════════════════════════════════════════════════
     * [TOUCH×OVL] 跨层组合：翻译层 + 状态机
     *
     * 单测各自绿 ≠ 组合绿。两条规则分属两层：
     *   · 翻译层 `ui_nav_intent_from_touch()`：死区点不产生意图（那里有自己的断言）
     *   · 状态机 `ui_nav_dispatch()`：有浮层时浮层独占输入
     * 这里只验"两层接起来之后"的不变量。若哪天调用方把原始触摸绕过翻译层直接
     * 喂给 dispatch，或者死区返回值被当成 ACTIVATE，这一组会先红。
     * ══════════════════════════════════════════════════════════════════════ */
    {
        printf("\n[TOUCH×OVL] 死区点 / 页体轻点 / 提示条轻点 + KBD\n");
        ui_nav_t n; ui_nav_init(&n);
        n.screen = UI_SCR_APPS; n.stack[0] = UI_SCR_APPS;
        ui_nav_set_focus_count(&n, UI_SCR_APPS, 4);
        ui_nav_dispatch(&n, UI_INTENT_ACTIVATE, 6000);         /* focus=0 -> 开 KBD */
        ok("前置：KBD 已打开", n.overlay == UI_OVL_KBD);

        const int f0 = n.focus;

        /* 1) 死区（左上角，圆角 + 边距之外）：翻译层与状态机都必须是"什么都不发生" */
        const ui_intent_t dead =
            ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, UI_NAV_DIR_NONE, 3, 3);
        ok("死区点 -> 意图 NONE", dead == UI_INTENT_NONE);
        ok("死区点 -> 动作 NONE", ui_nav_dispatch(&n, dead, 6010) == UI_ACT_NONE);
        ok("死区点不关浮层", n.overlay == UI_OVL_KBD);
        ok("死区点不改焦点", n.focus == f0);

        /* 2) 页体轻点（有效点）= ACTIVATE：浮层吃掉，只重绘 */
        const ui_intent_t tap =
            ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, UI_NAV_DIR_NONE, 205, 250);
        ok("页体轻点 -> 意图 ACTIVATE", tap == UI_INTENT_ACTIVATE);
        ok("KBD 下页体轻点 -> RENDER", ui_nav_dispatch(&n, tap, 6020) == UI_ACT_RENDER);
        ok("KBD 下页体轻点不改焦点", n.focus == f0);

        /* 3) 提示条轻点（= NAV_NEXT）：浮层必须吞掉，不许翻页 */
        const ui_intent_t bottom =
            ui_nav_intent_from_touch(UI_NAV_TOUCH_TAP, UI_NAV_DIR_NONE, 205, 470);
        ok("提示条轻点 -> 意图 NAV_NEXT", bottom == UI_INTENT_NAV_NEXT);
        const ui_scr_t scr0 = n.screen;
        ok("KBD 下提示条轻点不翻页",
           ui_nav_dispatch(&n, bottom, 6030) == UI_ACT_NONE && n.screen == scr0);
    }

    printf("\n================ RESULT ================\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
