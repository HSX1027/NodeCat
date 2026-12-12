/**
 * @file app_scheduler.cpp
 * @brief AI 沙箱多槽调度器（1 前台 + 3 后台 + 系统保留键保护 + pmem 持久化 + 画布原语）实现
 */

#include "app_scheduler.h"
#include "font_cjk.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

void app_scheduler_init(app_scheduler_t* s) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
}

sched_key_policy_t app_scheduler_filter_key(app_scheduler_t* s,
                                            sched_key_id_t key,
                                            sched_key_mode_t mode) {
    /* KEY3 长按：系统紧急强杀当前前台技能 */
    if (key == SCHED_KEY3 && mode == SCHED_KEY_MODE_LONG) {
        if (s && s->fg_running) {
            s->fg_running    = false;
            s->fg_app_id[0]  = '\0';
            s->fg_Kill_count++;
        }
        return SCHED_KEY_KILL_FG_APP;
    }

    /* KEY1（短按/长按切页）、KEY2（长按语音 PTT）、KEY4（短按/长按回桌面/工程菜单）均为系统保留 */
    if (key == SCHED_KEY1) return SCHED_KEY_INTERCEPT_SYS;
    if (key == SCHED_KEY2 && mode == SCHED_KEY_MODE_LONG) return SCHED_KEY_INTERCEPT_SYS;
    if (key == SCHED_KEY4) return SCHED_KEY_INTERCEPT_SYS;

    return SCHED_KEY_PASS_TO_APP;
}

bool app_scheduler_start_fg(app_scheduler_t* s, const char* app_id) {
    if (!s || !app_id || app_id[0] == '\0') return false;
    snprintf(s->fg_app_id, sizeof(s->fg_app_id), "%s", app_id);
    s->fg_running = true;
    return true;
}

void app_scheduler_stop_fg(app_scheduler_t* s) {
    if (!s) return;
    s->fg_running   = false;
    s->fg_app_id[0] = '\0';
}

bool app_scheduler_register_bg(app_scheduler_t* s, const char* app_id,
                               sched_trig_type_t trig_type,
                               uint8_t sensor_id, int32_t threshold,
                               uint32_t period_sec) {
    if (!s || !app_id || app_id[0] == '\0' || trig_type == SCHED_TRIG_NONE) return false;

    /* 若已存在同名后台技能则原地更新 */
    int free_slot = -1;
    for (int i = 0; i < SCHED_BG_SLOTS_MAX; i++) {
        if (s->bg[i].active && strcmp(s->bg[i].app_id, app_id) == 0) {
            free_slot = i;
            break;
        }
        if (!s->bg[i].active && free_slot < 0) {
            free_slot = i;
        }
    }
    if (free_slot < 0) return false;

    sched_bg_slot_t* slot = &s->bg[free_slot];
    slot->active        = true;
    snprintf(slot->app_id, sizeof(slot->app_id), "%s", app_id);
    slot->trig_type     = trig_type;
    slot->sensor_id     = sensor_id;
    slot->threshold     = threshold;
    slot->period_sec    = (period_sec == 0) ? 1u : period_sec;
    slot->last_fire_sec = 0;
    slot->fire_count    = 0;
    return true;
}

bool app_scheduler_unregister_bg(app_scheduler_t* s, const char* app_id) {
    if (!s || !app_id) return false;
    for (int i = 0; i < SCHED_BG_SLOTS_MAX; i++) {
        if (s->bg[i].active && strcmp(s->bg[i].app_id, app_id) == 0) {
            memset(&s->bg[i], 0, sizeof(s->bg[i]));
            return true;
        }
    }
    return false;
}

size_t app_scheduler_poll_bg(app_scheduler_t* s, uint32_t now_sec,
                             uint8_t changed_sensor_id, int32_t sensor_val,
                             const char** out_triggered_ids, size_t max_out) {
    if (!s || !out_triggered_ids || max_out == 0) return 0;
    size_t count = 0;
    for (int i = 0; i < SCHED_BG_SLOTS_MAX && count < max_out; i++) {
        sched_bg_slot_t* slot = &s->bg[i];
        if (!slot->active) continue;

        bool hit = false;
        if (slot->trig_type == SCHED_TRIG_TIMER_SEC) {
            if (slot->last_fire_sec == 0 || (now_sec - slot->last_fire_sec) >= slot->period_sec) {
                hit = true;
            }
        } else if (slot->trig_type == SCHED_TRIG_SENSOR_GT && slot->sensor_id == changed_sensor_id) {
            if (sensor_val > slot->threshold) hit = true;
        } else if (slot->trig_type == SCHED_TRIG_SENSOR_LT && slot->sensor_id == changed_sensor_id) {
            if (sensor_val < slot->threshold) hit = true;
        }

        if (hit) {
            slot->last_fire_sec = now_sec;
            slot->fire_count++;
            out_triggered_ids[count++] = slot->app_id;
        }
    }
    return count;
}

bool app_scheduler_pmem_write(app_scheduler_t* s, uint8_t key, int32_t val) {
    if (!s || key >= SCHED_PMEM_SLOTS) return false;
    s->pmem[key]   = val;
    s->pmem_dirty  = true;
    return true;
}

int32_t app_scheduler_pmem_read(const app_scheduler_t* s, uint8_t key, int32_t def_val) {
    if (!s || key >= SCHED_PMEM_SLOTS) return def_val;
    return s->pmem[key];
}

bool app_scheduler_pmem_to_json(const app_scheduler_t* s, char* out, size_t cap) {
    if (!s || !out || cap < 32) return false;
    JsonDocument doc;
    JsonArray arr = doc["pmem"].to<JsonArray>();
    for (int i = 0; i < SCHED_PMEM_SLOTS; i++) {
        arr.add(s->pmem[i]);
    }
    size_t n = serializeJson(doc, out, cap);
    return (n > 0 && n < cap);
}

bool app_scheduler_pmem_from_json(app_scheduler_t* s, const char* json, size_t len) {
    if (!s || !json || len == 0) return false;
    JsonDocument doc;
    if (deserializeJson(doc, json, len) || !doc["pmem"].is<JsonArrayConst>()) {
        return false;
    }
    JsonArrayConst arr = doc["pmem"].as<JsonArrayConst>();
    int idx = 0;
    for (JsonVariantConst v : arr) {
        if (idx >= SCHED_PMEM_SLOTS) break;
        s->pmem[idx++] = v | 0;
    }
    s->pmem_dirty = false;
    return true;
}

void app_scheduler_cv_clear(ui_render_t* r, uint16_t rgb565) {
    if (!r) return;
    ui_render_fill_rect(r, 16, 48, 368, 380, rgb565);
}

void app_scheduler_cv_rect(ui_render_t* r, int x, int y, int w, int h, uint16_t rgb565) {
    if (!r) return;
    ui_render_fill_rect(r, x, y, w, h, rgb565);
}

void app_scheduler_cv_line(ui_render_t* r, int x0, int y0, int x1, int y1, uint16_t rgb565) {
    if (!r) return;
    int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int sx = (x0 < x1) ? 1 : -1;
    int dy = (y1 > y0) ? -(y1 - y0) : -(y0 - y1);
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;
    for (int step = 0; step < 1024; step++) {
        ui_render_fill_rect(r, x0, y0, 1, 1, rgb565);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void app_scheduler_cv_circle(ui_render_t* r, int cx, int cy, int radius, uint16_t rgb565, bool fill) {
    if (!r || radius <= 0) return;
    if (radius > 200) radius = 200;
    for (int y = -radius; y <= radius; y++) {
        for (int x = -radius; x <= radius; x++) {
            int d2 = x * x + y * y;
            if (fill) {
                if (d2 <= radius * radius) {
                    ui_render_fill_rect(r, cx + x, cy + y, 1, 1, rgb565);
                }
            } else {
                int r_in = (radius > 1) ? (radius - 1) : 0;
                if (d2 <= radius * radius && d2 >= r_in * r_in) {
                    ui_render_fill_rect(r, cx + x, cy + y, 1, 1, rgb565);
                }
            }
        }
    }
}

void app_scheduler_cv_text(ui_render_t* r, int x, int y, const char* text, uint16_t fg, uint16_t bg) {
    if (!r || !text) return;
    font_cjk_draw_text(r, x, y, text, fg, bg, 16);
}

size_t app_scheduler_fmt_value(const char* label, int32_t val, const char* unit, char* out, size_t cap) {
    if (!out || cap == 0) return 0;
    int n = snprintf(out, cap, "%s: %ld%s",
                     label ? label : "", (long)val, unit ? unit : "");
    if (n < 0) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n < cap ? (size_t)n : cap - 1;
}

bool app_scheduler_bind_web_slot(app_scheduler_t* s, uint8_t slot_idx,
                                 const char* service_id, const char* query_or_prompt) {
    if (!s || slot_idx >= SCHED_WEB_SLOTS_MAX ||
        !service_id || service_id[0] == '\0' ||
        !query_or_prompt || query_or_prompt[0] == '\0') {
        return false;
    }
    sched_web_slot_t* ws = &s->web_slots[slot_idx];
    ws->active = true;
    snprintf(ws->service_id, sizeof(ws->service_id), "%s", service_id);
    snprintf(ws->query_or_prompt, sizeof(ws->query_or_prompt), "%s", query_or_prompt);
    ws->trigger_count = 0;
    return true;
}

const sched_web_slot_t* app_scheduler_trigger_web_slot(app_scheduler_t* s, uint8_t slot_idx) {
    if (!s || slot_idx >= SCHED_WEB_SLOTS_MAX || !s->web_slots[slot_idx].active) {
        return NULL;
    }
    s->web_slots[slot_idx].trigger_count++;
    return &s->web_slots[slot_idx];
}
