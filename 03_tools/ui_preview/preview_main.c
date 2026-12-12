/**
 * @file preview_main.c
 * @brief 宿主机离屏渲染器：把设备上跑的同一份 UI 代码渲染成 PNG，用于调版式。
 *
 * 为什么需要它
 * ────────────
 * 设备只有一块屏，改一次版式要 编译(30s) + 烧录(20s) + 拔插 + 肉眼判断。
 * 而 ui_render.cpp / gui_pages_registry.c 都只依赖标准 C，
 * 于是可以在 PC 上把同样两个文件编成 exe，输出 PPM 再转 PNG —— 迭代从分钟级降到秒级。
 *
 * 它渲染的**不是"示意图"**，而是设备上逐像素相同的代码：
 *   · ui_render.cpp        画布 / 矩形 / 像素 / 脏矩形
 *   · font_cjk.cpp         真 CPFT 字库（直接读 02_firmware/S3/assets/font16.cpft）
 *   · gui_pages_registry.c 六页版式
 *
 * 用法
 * ────
 *   build.ps1            # 编译
 *   .\ui_preview.exe     # 在 out\ 下输出 page0..page5.ppm / calib.ppm / page_overlay.ppm
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui_render.h"
#include "font_cjk.h"
#include "gui_ctx.h"
#include "gui_pages_registry.h"
#include "ui_panel_geom.h"

/* 与固件一致：ui_render.h 里由驱动头给出，这里独立定义成同一组值 */
#ifndef UI_W
#define UI_W 410
#endif
#ifndef UI_H
#define UI_H 502
#endif

static uint16_t g_fb[UI_W * UI_H];

/* 物理外形遮罩：圆角之外的内容在真屏上看不见（被遮光层吃掉）。
 * 预览时把它涂黑，等价于"按真机看"。R 来自 ui_panel_geom.h 的保守默认值。 */
static void apply_panel_mask(void) {
    for (int y = 0; y < UI_H; ++y) {
        for (int x = 0; x < UI_W; ++x) {
            if (!ui_panel_visible(x, y, UI_PANEL_CORNER_R)) {
                g_fb[y * UI_W + x] = 0x0000;
            }
        }
    }
}

/* 标定页：四角同心 R 环 + 十字，实机看一眼就知道真实圆角半径。
 * 把 UI_PANEL_CORNER_R 改成"恰好贴住屏幕圆角"的那一档即可。 */
static void render_calib(ui_render_t *r) {
    static const int radii[] = {8, 16, 24, 32, 40, 48};
    ui_render_clear(r, 0xFFFF);                       /* 白底最直观 */
    for (int i = 0; i < (int)(sizeof(radii) / sizeof(radii[0])); ++i) {
        const int R = radii[i];
        const uint16_t col = 0x0000;
        /* 四角各画一个 1/4 弧（用像素点近似）*/
        for (int d = 0; d <= R; ++d) {
            for (int s = 0; s < 2; ++s) {
                /* 弧：圆心在 (R,R) 处，点 = 圆心 + R*单位向量 */
                /* 用整数扫描：x 从 0..R，y = R - sqrt(R^2 - (R-x)^2) */
                (void)s;
                const int dx = R - d;
                int dy2 = R * R - dx * dx;
                int dy = 0;
                while ((dy + 1) * (dy + 1) <= dy2) ++dy;
                /* top-left */
                ui_render_pixel(r, d, R - dy, col);
                /* top-right */
                ui_render_pixel(r, UI_W - 1 - d, R - dy, col);
                /* bottom-left */
                ui_render_pixel(r, d, UI_H - 1 - (R - dy), col);
                /* bottom-right */
                ui_render_pixel(r, UI_W - 1 - d, UI_H - 1 - (R - dy), col);
            }
        }
        /* 标号：在左上角弧线附近点一个小方块，条数 = 序号+1 */
        for (int t = 0; t <= i; ++t) {
            ui_render_fill_rect(r, 6, 60 + i * 16, 4, 4, col);
            ui_render_fill_rect(r, 6 + t * 7, 60 + i * 16, 4, 4, col);
        }
    }
    /* 白色安全框：UI_SAFE_X / UI_SAFE_Y */
    ui_render_fill_rect(r, UI_SAFE_X, UI_SAFE_Y, UI_W - 2 * UI_SAFE_X, 1, 0xF800);
    ui_render_fill_rect(r, UI_SAFE_X, UI_H - 1 - UI_SAFE_Y, UI_W - 2 * UI_SAFE_X, 1, 0xF800);
    ui_render_fill_rect(r, UI_SAFE_X, UI_SAFE_Y, 1, UI_H - 2 * UI_SAFE_Y, 0xF800);
    ui_render_fill_rect(r, UI_W - 1 - UI_SAFE_X, UI_SAFE_Y, 1, UI_H - 2 * UI_SAFE_Y, 0xF800);
}

/* ══════════════════════════════════════════════════════════════════════════
 * overlay 演示图（page_overlay.ppm）—— 给肉眼评审用的"壳层三件套"合成图
 *
 * 为什么单出一张：
 *   六页渲染只走 gui_pages_registry.c，**壳层**（TOAST / 底部导航条 / 焦点框）
 *   一行都还没上屏（180 号文档 ④）。而这三件的争议点全在"几何与遮挡关系"：
 *     · TOAST 40 px 够不够放「16 px 中文 + 5x7 英文细节」两行？会不会压住导航条？
 *     · 导航条 6 列在 386 px 安全区里每列多宽？够不够点？
 *     · 焦点框与"当前页高亮"能不能一眼分开？
 *   一张静态图就能把这些吵明白，不必等实机。
 *
 * 边界：本函数只用 ui_render.h 的公开原语，**不改任何渲染源文件**
 *   （gui_pages_registry.c / ui_render.cpp / font_cjk.cpp 一个字节都没动）。
 *   页面本体仍由 gui_pages_render() 出图，overlay 只在它之后叠加。
 *
 * 几何（全部落在 UI_SAFE_X / UI_SAFE_Y 之内，与触控命中口径一致）：
 *   导航条  y = 502-18-44 = 440 .. 483  （高 44 px ≈ 3.55 mm）
 *   每列宽  386/6 ≈ 64 px               （≈ 5.2 mm）
 *   TOAST   y = 440-8-40  = 392 .. 431  （高 40 px，与导航条留 8 px 间隙）
 *   注：HOME 页最后一行内容在 y≈408..415，TOAST 会盖住它 —— 这是 TOAST 的
 *       语义（1.5 s 后自动消失），评审时要确认的是"它只盖次要信息"。
 * ══════════════════════════════════════════════════════════════════════════ */

/* 配色：与 gui_pages_registry.c 顶部同一组设计稿冻结值。
 * 那组宏在 .c 内私有，这里只复制颜色常量、不复制绘制逻辑。 */
#define C_BG      0x0863u
#define C_PANEL   0x10C4u
#define C_PANEL2  0x10E6u
#define C_LINE    0x2982u
#define C_TEXT    0xE77Du
#define C_MUTED   0x8C5Au
#define C_ACCENT  0x465Eu
#define C_ACCENT2 0x7AE7u
#define C_WARN    0xFD62u

#define OVL_M         UI_SAFE_X                             /* 12 */
#define OVL_W         (UI_W - 2 * UI_SAFE_X)                /* 386 */
#define OVL_NAV_H     44
#define OVL_NAV_Y     (UI_H - UI_SAFE_Y - OVL_NAV_H)         /* 440 */
#define OVL_TOAST_H   40
#define OVL_TOAST_Y   (OVL_NAV_Y - 8 - OVL_TOAST_H)          /* 392 */
#define OVL_BASE_PAGE 0        /* HOME：底部没有操作入口，不会被 overlay 遮掉 */
#define OVL_FOCUS_COL 3        /* APPS 列：演示"焦点列 ≠ 当前页列" */

/* 1 px 描边矩形（x,y,w,h 为外框） */
static void ovl_frame(ui_render_t *r, int x, int y, int w, int h, uint16_t col) {
    ui_render_fill_rect(r, x, y, w, 1, col);
    ui_render_fill_rect(r, x, y + h - 1, w, 1, col);
    ui_render_fill_rect(r, x, y, 1, h, col);
    ui_render_fill_rect(r, x + w - 1, y, 1, h, col);
}

/* 在 [x0,x1) 内水平居中画一行（不越过左边界） */
static void ovl_text_center(ui_render_t *r, int x0, int x1, int y,
                            const char *s, uint16_t col, uint8_t scale) {
    const int tw = ui_render_text_width_scaled(s, scale);
    int tx = x0 + ((x1 - x0) - tw) / 2;
    if (tx < x0) tx = x0;
    ui_render_text_scaled(r, tx, y, s, col, scale);
}

/* 焦点框：2 px 紫框 + 四角加粗短杠。
 * 与"当前页高亮"（青色顶条 + 青色底）刻意用不同色/不同形状，
 * 这样"焦点在哪"和"现在在哪一页"不会混。 */
static void ovl_focus_ring(ui_render_t *r, int x, int y, int w, int h) {
    ui_render_fill_rect(r, x, y, w, 2, C_ACCENT2);
    ui_render_fill_rect(r, x, y + h - 2, w, 2, C_ACCENT2);
    ui_render_fill_rect(r, x, y, 2, h, C_ACCENT2);
    ui_render_fill_rect(r, x + w - 2, y, 2, h, C_ACCENT2);
    {
        const int t = 6;
        ui_render_fill_rect(r, x, y, t, 3, C_TEXT);
        ui_render_fill_rect(r, x + w - t, y, t, 3, C_TEXT);
        ui_render_fill_rect(r, x, y + h - 3, t, 3, C_TEXT);
        ui_render_fill_rect(r, x + w - t, y + h - 3, t, 3, C_TEXT);
    }
}

/* 底部导航条：6 列（= GUI_PAGES_COUNT），当前页高亮，焦点列套紫框。 */
static void ovl_nav_bar(ui_render_t *r, int cur_page, int focus_col) {
    const int y = OVL_NAV_Y, h = OVL_NAV_H, x0 = OVL_M, w = OVL_W;

    ui_render_fill_rect(r, x0, y, w, h, C_PANEL);
    ui_render_fill_rect(r, x0, y, w, 1, C_LINE);

    for (int i = 0; i < GUI_PAGES_COUNT; ++i) {
        /* 列边界用整数比例，避免累计误差；宽度在 64/65 之间摆动，差异 ≤1 px */
        const int cx0 = x0 + (w * i) / GUI_PAGES_COUNT;
        const int cx1 = x0 + (w * (i + 1)) / GUI_PAGES_COUNT;
        const int cw  = cx1 - cx0;
        const bool cur = (i == cur_page);
        const bool foc = (i == focus_col);

        if (i > 0) ui_render_fill_rect(r, cx0, y + 8, 1, h - 16, C_LINE);  /* 列分隔 */

        /* 当前页：顶部 3 px 青色条 */
        if (cur) ui_render_fill_rect(r, cx0 + 10, y + 1, cw - 20, 3, C_ACCENT);

        /* 状态点：当前页=青，焦点列=紫，其余=描边灰 */
        {
            const uint16_t dot = cur ? C_ACCENT : (foc ? C_ACCENT2 : C_LINE);
            ui_render_fill_rect(r, (cx0 + cx1) / 2 - 2, y + 9, 4, 4, dot);
        }

        /* 页名（5x7 字号 2 = 10x14；SETUP 5 字符 = 60 px，64 px 列放得下） */
        ovl_text_center(r, cx0, cx1, y + 21, gui_pages_label(i),
                        cur ? C_ACCENT : C_MUTED, 2);

        if (foc) ovl_focus_ring(r, cx0 + 2, y + 3, cw - 4, h - 6);
    }
}

/* TOAST：左侧 4 px 严重度条 + 中文主行（16 px）+ 英文细节行（5x7）+ 剩余时间条。
 * 中文主行是有意为之：CPFT 字库在 boot 已挂载（BOOT.C6_5），overlay 层的文案
 * 是给用户看的结果反馈，本来就该是中文；页面层仍按契约 D11 走 ASCII。
 * 倒计时用 "1.5S" 表达"正在倒数"，静态图给不出真进度。 */
static void ovl_toast(ui_render_t *r, const char *title_cjk, const char *detail_ascii) {
    const int x = OVL_M, y = OVL_TOAST_Y, w = OVL_W, h = OVL_TOAST_H;

    ui_render_fill_rect(r, x, y, w, h, C_PANEL2);
    ovl_frame(r, x, y, w, h, C_ACCENT);
    ui_render_fill_rect(r, x + 1, y + 2, 4, h - 4, C_WARN);   /* 严重度条 */

    /* 中文主行：16 px 字库（真机同款），左对齐，右侧留 60 px 给倒计时 */
    font_cjk_draw_text(r, x + 12, y + 7, title_cjk, C_TEXT, C_PANEL2, 16);
    {
        const char *cd = "1.5S";
        const int tw = ui_render_text_width(cd);
        ui_render_text(r, x + w - 8 - tw, y + 9, cd, C_MUTED);
    }
    /* 英文细节行：技术原因（串口日志里能对上同一个 token） */
    ui_render_text(r, x + 12, y + 26, detail_ascii, C_MUTED);

    /* 不再画"倒计时进度条"：试过两版，2 px 的条紧贴细节行时看起来像给文字
     * 画了下划线（像被截断）。1.5 s 的 toast 用右上角 "1.5S" 表达就够了，
     * 装饰越少越不会让人误判"这行字是不是被切了"。 */
}

static void render_overlay_demo(ui_render_t *r, const gui_ctx_t *ctx) {
    /* 1) 先出真实页面（与设备同一份代码），overlay 叠加在上面 */
    ui_render_clear(r, C_BG);
    gui_pages_render(OVL_BASE_PAGE, r, ctx);

    /* 2) 底部导航条要**顶替**旧的键位提示条：先把提示条整段抹掉（否则
     *    470..501 的提示文字会从导航条下面露出来 —— 第一版就是这样翻的车）。 */
    ui_render_fill_rect(r, 0, OVL_NAV_Y, UI_W, UI_H - OVL_NAV_Y, C_BG);

    /* 3) TOAST：解释 HOME 上 TEMP/HUM/PRESS 三个 NOT FIT 的原因（L6 降级闭环）。
     *    文案与被盖住的页面数据自洽，演示图里不出现"假理由"。 */
    ovl_toast(r, "温度传感器未贴：显示 NOT FIT",
              "NO SHT40 ON BOARD - NO FAKE VALUE");

    /* 4) 底部导航条 + 5) 焦点框（焦点在 APPS 列，当前页仍是 HOME） */
    ovl_nav_bar(r, OVL_BASE_PAGE, OVL_FOCUS_COL);

    /* 6) 图注：标明这是"合成演示图"而不是某一页的真实版式。
     *    位置在 UI_SAFE_Y 之外（y=488），颜色比任何 UI 文字都暗。 */
    {
        const char *cap = "[ANNOT] TOAST + NAV BAR + FOCUS RING";
        const int tw = ui_render_text_width(cap);
        ui_render_text(r, (UI_W - tw) / 2, 488, cap, C_LINE);
    }
}

static void write_ppm(const char *path, const uint16_t *px, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", path); return; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        const uint16_t c = px[i];
        const unsigned r5 = (c >> 11) & 0x1F;
        const unsigned g6 = (c >> 5) & 0x3F;
        const unsigned b5 = c & 0x1F;
        fputc((int)((r5 * 255 + 15) / 31), f);
        fputc((int)((g6 * 255 + 31) / 63), f);
        fputc((int)((b5 * 255 + 15) / 31), f);
    }
    fclose(f);
}

static uint8_t *load_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return NULL; }
    uint8_t *p = (uint8_t *)malloc((size_t)n);
    if (!p) { fclose(f); return NULL; }
    size_t got = fread(p, 1, (size_t)n, f);
    fclose(f);
    *out_len = got;
    return p;
}

int main(int argc, char **argv) {
    const char *font_path = (argc > 1) ? argv[1] : "font16.cpft";

    size_t flen = 0;
    uint8_t *blob = load_file(font_path, &flen);
    if (blob) {
        const bool ok = font_cjk_mount_blob(blob, flen);
        printf("font: %s  %zu B  mount=%d\n", font_path, flen, (int)ok);
    } else {
        printf("font: NOT FOUND (%s) —— 中文会走合成兜底\n", font_path);
    }

    ui_render_t r;
    memset(&r, 0, sizeof(r));
    r.canvas = g_fb;
    r.canvas_pixels = UI_W * UI_H;

    /* 构造一份"有真值"的快照，用来检查版式（设备上电量/时间现在多为未接） */
    gui_ctx_t ctx;
    gui_ctx_init(&ctx);
    ctx.now_ms = 4170000u;      /* 1h09m30s 开机，供动画相位用 */
    ctx.uptime_ms = 4170000u;
    ctx.time_valid = true;
    ctx.hour = 11;
    ctx.minute = 24;

    ctx.life.face = 0;
    ctx.life.mood = 72;
    ctx.life.energy = 64;
    ctx.life.fatigue = 21;
    ctx.life.emotion_valid = true;
    snprintf(ctx.life.mood_name, sizeof(ctx.life.mood_name), "%s", "HAPPY");

    ctx.status.batt_pct.v = CPET_VALID;
    ctx.status.batt_pct.i = 85;
    ctx.status.batt_mv.v = CPET_VALID;
    ctx.status.batt_mv.i = 4012;
    ctx.status.charging.v = CPET_VALID;
    ctx.status.charging.i = 0;
    ctx.status.storage.v = CPET_VALID;
    ctx.status.storage.i = 1;
    ctx.status.font.v = CPET_VALID;
    ctx.status.font.i = 1;
    ctx.status.wifi.v = CPET_VALID;
    ctx.status.wifi.i = 2;
    ctx.status.a2dp.v = CPET_ABSENT;
    ctx.status.pico.v = CPET_ABSENT;
    ctx.status.temp_c.v = CPET_ABSENT;     /* 未贴传感器：必须显示 NOT FIT */
    ctx.status.hum_pct.v = CPET_ABSENT;
    ctx.status.press_hpa.v = CPET_ABSENT;
    ctx.status.ms = ctx.now_ms;

    const int n = gui_pages_count();
    printf("pages: %d\n", n);
    for (int p = 0; p < n; p++) {
        memset(g_fb, 0, sizeof(g_fb));
        ui_render_clear(&r, 0x0863);
        gui_pages_render(p, &r, &ctx);
        char name[64];
        snprintf(name, sizeof(name), "page%d.ppm", p);
        apply_panel_mask();
        write_ppm(name, g_fb, UI_W, UI_H);
        printf("  wrote %-12s  title=%s\n", name, gui_pages_title(p));
    }

    /* 标定页：四角同心 R 环，实机看一眼就知道真实圆角半径 */
    memset(g_fb, 0, sizeof(g_fb));
    render_calib(&r);
    write_ppm("calib.ppm", g_fb, UI_W, UI_H);
    printf("  wrote %-12s  title=CALIB\n", "calib.ppm");

    /* overlay 演示图：TOAST + 底部导航条 + 焦点框（壳层三件套）
     * 套物理遮罩输出，等价于"真机上看到的样子"。 */
    memset(g_fb, 0, sizeof(g_fb));
    render_overlay_demo(&r, &ctx);
    apply_panel_mask();
    write_ppm("page_overlay.ppm", g_fb, UI_W, UI_H);
    printf("  wrote %-12s  title=OVERLAY DEMO (toast+nav+focus)\n", "page_overlay.ppm");
    return 0;
}
