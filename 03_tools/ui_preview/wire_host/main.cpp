/* 宿主机 overlay 渲染驱动：走**真实**的 gui_shell_glue 输入路径
 * （dispatch_intent -> ui_nav_dispatch -> overlay 绘制），把每一状态存成 PPM。
 * 这样"overlay 画在哪、多大、会不会压住页体/彼此"是像素证据，不是口头描述。 */
#include <cstdio>
#include <cstring>

#include "gui_shell_glue.h"
#include "ui_display_bridge.h"
#include "ui_nav.h"

/* stubs_impl.cpp 提供的探针 */
void host_set_time_us(int64_t v);
int host_brightness(void);

static uint32_t g_T = 200000;

static void advance(uint32_t ms) {
    g_T += ms;
    host_set_time_us((int64_t)g_T * 1000);
}

static void save_ppm(const char *path) {
    ui_render_t *r = ui_display_bridge_canvas(nullptr);
    if (!r || !r->canvas) {
        printf("!! no canvas\n");
        return;
    }
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", UI_W, UI_H);
    for (int i = 0; i < UI_W * UI_H; ++i) {
        const uint16_t p = r->canvas[i];
        const unsigned char rgb[3] = {
            (unsigned char)(((p >> 11) & 0x1F) * 255 / 31),
            (unsigned char)(((p >> 5) & 0x3F) * 255 / 63),
            (unsigned char)((p & 0x1F) * 255 / 31),
        };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    printf("  saved %s\n", path);
}

static void render(const char *why) {
    gui_shell_glue_tick(g_T);
    printf("  [%s] screen=%d running=%d\n", why, gui_shell_glue_screen(),
           (int)gui_shell_glue_app_running());
}

static void intent(ui_intent_t in) { gui_shell_glue_dispatch_intent((int)in, g_T); }

int main(void) {
    host_set_time_us((int64_t)g_T * 1000);
    if (gui_shell_glue_init() != ESP_OK) {
        printf("!! glue init failed\n");
        return 1;
    }
    gui_shell_glue_set_brightness(80);
    gui_shell_glue_set_identity("CAT", "OWNER");
    gui_shell_glue_set_face(0, "HAPPY");

    /* W0 · HOME 基线（overlay 不画时页面必须原样） */
    render("home");
    save_ppm("w0_home.ppm");

    /* W1 · APPS：列表空 -> 焦点 0 = 造功能入口（注册表自己画焦点框） */
    intent(UI_INTENT_NAV_NEXT);   /* PET */
    intent(UI_INTENT_NAV_NEXT);   /* ENV */
    intent(UI_INTENT_NAV_NEXT);   /* APPS */
    render("apps");
    save_ppm("w1_apps_focus_build.ppm");

    /* W2 · ACTIVATE -> BUILD_APP -> KBD 浮层 */
    intent(UI_INTENT_ACTIVATE);
    render("kbd");
    save_ppm("w2_kbd.ppm");
    intent(UI_INTENT_BACK);       /* 关浮层 */
    advance(2000);                /* 让上一轮的 toast 过期，避免污染后续取证 */

    /* W3 · 给两个应用后启动：v55 未链接 -> 必须 Toast 原因（不许假装成功） */
    {
        ui_skill_item_t apps[2];
        memset(apps, 0, sizeof(apps));
        strcpy(apps[0].app_id, "clock");
        strcpy(apps[1].app_id, "timer");
        gui_shell_glue_set_apps(apps, 2);
    }
    render("apps2");
    intent(UI_INTENT_FOCUS_NEXT);  /* focus=1 -> 第 1 个应用 */
    intent(UI_INTENT_ACTIVATE);    /* OPEN_APP -> check/admit/start 全不可用 */
    render("toast");
    save_ppm("w3_toast.ppm");
    printf("  runtime_linked=%d  (0 = 弱链接降级路径生效)\n",
           (int)gui_shell_glue_app_runtime_linked());
    advance(2000);                 /* toast 过期 */

    /* W4 · ENV -> INFO 浮层（降级原因） */
    intent(UI_INTENT_NAV_HOME);
    intent(UI_INTENT_NAV_NEXT);    /* PET */
    intent(UI_INTENT_NAV_NEXT);    /* ENV */
    intent(UI_INTENT_ACTIVATE);    /* INFO */
    render("info");
    save_ppm("w4_info.ppm");
    intent(UI_INTENT_BACK);

    /* W5 · SETTINGS -> SLIDER（K2/K3 调值，真的写背光） */
    intent(UI_INTENT_NAV_NEXT);    /* APPS */
    intent(UI_INTENT_NAV_NEXT);    /* CHAT */
    intent(UI_INTENT_NAV_NEXT);    /* SETTINGS */
    intent(UI_INTENT_ACTIVATE);    /* SLIDER */
    intent(UI_INTENT_FOCUS_NEXT);  /* +5% */
    intent(UI_INTENT_FOCUS_NEXT);  /* +5% */
    render("slider");
    save_ppm("w5_slider.ppm");
    printf("  brightness commanded = %d%% (80+5+5)\n", host_brightness());
    intent(UI_INTENT_BACK);

    /* W6 · BUSY（A4 异步造应用时由调用方持有） */
    gui_shell_glue_set_busy(true);
    render("busy");
    save_ppm("w6_busy.ppm");
    gui_shell_glue_set_busy(false);

    printf("done\n");
    return 0;
}
