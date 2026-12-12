/* 宿主机渲染 harness：把设备侧"显示桥 + 触摸 + ui_shell"换成假实现，
 * 于是 gui_shell_glue.c 可以 **原样** 在 PC 上跑，overlay 直接出像素。
 * 这是验证工具，不进固件，也不在仓库里。 */
#include <chrono>
#include <cstdlib>
#include <cstring>

#include "esp_err.h"
#include "esp_timer.h"
#include "ui_display_bridge.h"
#include "touch_bridge.h"

/* 真源头文件（只为了拿到类型，实现全部是假的） */
#include "ui_shell.h"

/* ── esp_timer ─────────────────────────────────────────────────────── */
static int64_t g_now_us = 0;
int64_t esp_timer_get_time(void) { return g_now_us; }
void host_set_time_us(int64_t v) { g_now_us = v; }

/* ── 显示桥：一块 PSRAM 等价的画布 ─────────────────────────────────── */
static uint16_t *g_canvas = nullptr;
static ui_render_t g_r;
static bool g_ready = false;
static int g_brightness = -1;

esp_err_t ui_display_bridge_init(void) {
    if (g_canvas) return ESP_OK;
    g_canvas = (uint16_t *)calloc((size_t)UI_W * UI_H, sizeof(uint16_t));
    if (!g_canvas) return ESP_FAIL;
    ui_render_init(&g_r, g_canvas, (size_t)UI_W * UI_H);
    g_ready = true;
    return ESP_OK;
}
bool ui_display_bridge_ready(void) { return g_ready; }
ui_render_t *ui_display_bridge_canvas(size_t *pixels) {
    if (pixels) *pixels = (size_t)UI_W * UI_H;
    return g_ready ? &g_r : nullptr;
}
int ui_display_bridge_flush(void) {
    if (!g_ready) return 0;
    ui_render_clear_dirty(&g_r);
    return 1;
}
void ui_display_bridge_stats(uint32_t *frames, uint32_t *last_frame_ms, uint32_t *last_px) {
    if (frames) *frames = 1;
    if (last_frame_ms) *last_frame_ms = 0;
    if (last_px) *last_px = (uint32_t)UI_W * UI_H;
}
esp_err_t ui_display_bridge_set_brightness(uint8_t percent) {
    g_brightness = (int)percent;
    return ESP_OK;
}
int host_brightness(void) { return g_brightness; }

/* ── 触摸：假装在线（屏上提示条才会写 TAP=OK）────────────────────────── */
bool touch_bridge_present(void) { return true; }

/* ── ui_shell / 模型 / 像素猫：全部空实现（本 harness 只验证 Shell 层）── */
extern "C" {
void ui_shell_init(ui_shell_t *s, ui_pages_model_t *m, kbd_state_t *k, uint32_t seed) {
    (void)seed;
    memset(s, 0, sizeof(*s));
    s->model = m;
    s->kbd = k;
    s->page = UI_PAGE_DESKTOP;
}
ui_shell_action_t ui_shell_on_key(ui_shell_t *s, uint8_t key_index, int gesture) {
    (void)s; (void)key_index; (void)gesture;
    return UI_SHELL_NONE;
}
ui_shell_action_t ui_shell_on_touch(ui_shell_t *s, int gesture, int x, int y, uint32_t now_ms) {
    (void)s; (void)gesture; (void)x; (void)y; (void)now_ms;
    return UI_SHELL_NONE;
}
void ui_shell_tick(ui_shell_t *s, uint32_t now_ms, const pet_motion_t *motion) {
    (void)s; (void)now_ms; (void)motion;
}
bool ui_shell_load_themes(ui_shell_t *s, const char *json, size_t len) {
    (void)s; (void)json; (void)len;
    return false;
}
size_t ui_shell_save_themes(ui_shell_t *s, char *out, size_t cap) {
    (void)s; (void)out; (void)cap;
    return 0;
}
bool ui_shell_themes_need_save(const ui_shell_t *s) { (void)s; return false; }

void ui_pages_model_init(ui_pages_model_t *m) {
    memset(m, 0, sizeof(*m));
    m->brightness = 80;
    m->face = 0;
}
void ui_pages_push_chat(ui_pages_model_t *m, bool is_user, const char *text) {
    (void)m; (void)is_user; (void)text;
}
void pet_sprite_set_mood_face(pet_sprite_t *p, uint8_t face, uint32_t now_ms) {
    (void)now_ms;
    if (p) p->mood_expr = face;
}
}
