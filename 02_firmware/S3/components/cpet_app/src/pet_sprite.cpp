/**
 * @file pet_sprite.cpp
 * @brief 桌面像素小猫：行为状态机、触摸与 IMU 反应、表情与绘制（见 pet_sprite.h）。
 */

#include "pet_sprite.h"
#include "utf8_safe.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* const kActNames[PET_ACT__COUNT] = {
    "idle", "walk", "sit", "sleep", "jump", "dizzy", "react", "groom", "slide"};
static const char* const kExprNames[PET_EXP__COUNT] = {
    "normal", "happy", "sad", "angry", "sleepy", "surprised", "dizzy", "curious", "content"};

const char* pet_sprite_action_name(uint8_t a) { return a < PET_ACT__COUNT ? kActNames[a] : "?"; }
const char* pet_sprite_expr_name(uint8_t e) { return e < PET_EXP__COUNT ? kExprNames[e] : "?"; }

/* ── 随机数（LCG，可复现）────────────────────────────────────────────── */
static uint32_t rnd(pet_sprite_t* p) {
    p->rng = p->rng * 1664525u + 1013904223u;
    return p->rng >> 8;
}
static int rnd_range(pet_sprite_t* p, int lo, int hi) {
    if (hi <= lo) return lo;
    return lo + (int)(rnd(p) % (uint32_t)(hi - lo + 1));
}

static void set_event(pet_sprite_t* p, uint32_t now, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
static void set_event(pet_sprite_t* p, uint32_t now, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(p->last_event, sizeof(p->last_event), fmt, ap);
    va_end(ap);
    p->last_event_ms = now;
}

static void set_fx(pet_sprite_t* p, uint32_t now, uint8_t fx, uint32_t dur) {
    p->fx = fx;
    p->fx_start = now;
    p->fx_until = now + dur;
}

static void set_expr(pet_sprite_t* p, uint32_t now, uint8_t e, uint32_t dur) {
    p->expr = e;
    p->expr_until = now + dur;
}

static int cat_w(const pet_sprite_t* p) { return 16 * (int)p->scale; }
static int ground_y(const pet_sprite_t* p) { return p->stage_h - 10; }
static float min_x(const pet_sprite_t* p) {
    const float m = (float)cat_w(p) / 2.0f + 6.0f;
    return m * 2.0f > (float)p->stage_w ? (float)p->stage_w / 2.0f : m;
}
static float max_x(const pet_sprite_t* p) {
    const float m = (float)p->stage_w - (float)cat_w(p) / 2.0f - 6.0f;
    return m < min_x(p) ? min_x(p) : m;
}
static void clamp_x(pet_sprite_t* p) {
    if (p->x < min_x(p)) p->x = min_x(p);
    if (p->x > max_x(p)) p->x = max_x(p);
    if (p->target_x < min_x(p)) p->target_x = min_x(p);
    if (p->target_x > max_x(p)) p->target_x = max_x(p);
}

/* ── 初始化与配置 ─────────────────────────────────────────────────────── */
void pet_sprite_init(pet_sprite_t* p, uint32_t seed) {
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->rng = seed ? seed : 0x1234567u;
    p->scale = 5;
    p->stage_w = 394;
    p->stage_h = 220;
    p->x = p->target_x = (float)p->stage_w / 2.0f;
    p->facing = 1;
    p->action = PET_ACT_IDLE;
    p->mood_expr = PET_EXP_NORMAL;
}

void pet_sprite_set_stage(pet_sprite_t* p, int stage_w, int stage_h, uint8_t scale) {
    if (!p) return;
    if (stage_w < 32) stage_w = 32;
    if (stage_h < 32) stage_h = 32;
    if (scale < 1) scale = 1;
    if (p->stage_w == stage_w && p->stage_h == stage_h && p->scale == scale) return;
    const float rel = p->stage_w > 0 ? p->x / (float)p->stage_w : 0.5f;
    p->stage_w = stage_w;
    p->stage_h = stage_h;
    p->scale = scale;
    p->x = rel * (float)stage_w;
    clamp_x(p);
}

void pet_sprite_set_mood_face(pet_sprite_t* p, uint8_t face, uint32_t now) {
    if (!p) return;
    switch (face) {
        case 0: /* HAPPY */
            p->mood_expr = PET_EXP_HAPPY;
            if (p->action != PET_ACT_SLEEP && p->action != PET_ACT_DIZZY) {
                set_fx(p, now, PET_FX_NOTE, 1600);
                if (p->jump_h <= 0.0f) p->jump_v = 260.0f;
            }
            break;
        case 1: p->mood_expr = PET_EXP_SAD; break;
        case 2: p->mood_expr = PET_EXP_SLEEPY; break;
        case 3:
            p->mood_expr = PET_EXP_ANGRY;
            set_fx(p, now, PET_FX_ANGER, 1500);
            break;
        case 4:
            p->mood_expr = PET_EXP_SLEEPY;
            if (p->action != PET_ACT_DIZZY) {
                p->action = PET_ACT_SLEEP;
                p->action_until = now + 30000;
            }
            break;
        default: p->mood_expr = PET_EXP_NORMAL; break;
    }
}

/* ── 行为选择 ─────────────────────────────────────────────────────────── */
static void choose_next(pet_sprite_t* p, uint32_t now) {
    int w_idle = 30, w_walk = 32, w_sit = 14, w_groom = 9, w_jump = 7, w_sleep = 8;
    if (p->mood_expr == PET_EXP_SLEEPY) { w_sleep = 45; w_jump = 1; }
    if (p->mood_expr == PET_EXP_HAPPY) { w_jump = 16; w_walk = 36; w_sleep = 3; }
    if (p->mood_expr == PET_EXP_SAD) { w_sit = 30; w_walk = 15; w_jump = 1; }
    if (p->mood_expr == PET_EXP_ANGRY) { w_groom = 20; w_jump = 0; w_sleep = 2; }
    if (p->annoy > 40.0f) { w_groom = 25; w_jump = 0; }
    const int total = w_idle + w_walk + w_sit + w_groom + w_jump + w_sleep;
    int pick = (int)(rnd(p) % (uint32_t)total);

    if ((pick -= w_idle) < 0) {
        p->action = PET_ACT_IDLE;
        p->action_until = now + (uint32_t)rnd_range(p, 1500, 4000);
    } else if ((pick -= w_walk) < 0) {
        float t = (float)rnd_range(p, (int)min_x(p), (int)max_x(p));
        if (fabsf(t - p->x) < 40.0f) t = (p->x < (float)p->stage_w / 2.0f) ? max_x(p) : min_x(p);
        p->target_x = t;
        p->action = PET_ACT_WALK;
        p->action_until = now + 15000;
    } else if ((pick -= w_sit) < 0) {
        p->action = PET_ACT_SIT;
        p->action_until = now + (uint32_t)rnd_range(p, 3000, 8000);
    } else if ((pick -= w_groom) < 0) {
        p->action = PET_ACT_GROOM;
        p->action_until = now + (uint32_t)rnd_range(p, 2000, 3500);
    } else if ((pick -= w_jump) < 0) {
        p->action = PET_ACT_JUMP;
        p->jump_v = 330.0f;
        p->action_until = now + 700;
    } else {
        p->action = PET_ACT_SLEEP;
        p->action_until = now + (uint32_t)rnd_range(p, 12000, 30000);
    }
}

/* ── 每帧推进 ─────────────────────────────────────────────────────────── */
void pet_sprite_tick(pet_sprite_t* p, uint32_t now, const pet_motion_t* m) {
    if (!p) return;
    if (!p->started) {
        p->started = true;
        p->last_tick_ms = now;
        p->action_until = now + 1500;
        p->next_blink = now + 2000;
    }
    uint32_t dtms = now - p->last_tick_ms;
    if (dtms > 200) dtms = 200;
    const float dt = (float)dtms / 1000.0f;
    p->last_tick_ms = now;
    p->anim_ms += dtms;

    p->annoy -= dt * 4.0f;
    if (p->annoy < 0.0f) p->annoy = 0.0f;
    if (now - p->last_poke_ms > 3000u) p->poke_count = 0;

    /* IMU：甩动 -> 头晕；失重；稳定倾斜 -> 滑动 */
    bool shaking = false;
    float tilt = 0.0f;
    if (m && m->valid) {
        const float ax = (float)m->accel_mg[0] / 1000.0f;
        const float ay = (float)m->accel_mg[1] / 1000.0f;
        const float az = (float)m->accel_mg[2] / 1000.0f;
        const float amag = sqrtf(ax * ax + ay * ay + az * az);
        const float gx = (float)m->gyro_mdps[0] / 1000.0f;
        const float gy = (float)m->gyro_mdps[1] / 1000.0f;
        const float gz = (float)m->gyro_mdps[2] / 1000.0f;
        const float gmag = sqrtf(gx * gx + gy * gy + gz * gz);
        float shake = 0.0f;
        if (gmag > 180.0f) shake += (gmag - 180.0f) / 350.0f;
        if (fabsf(amag - 1.0f) > 0.45f && amag >= 0.35f) shake += (fabsf(amag - 1.0f) - 0.45f) * 1.6f;
        if (shake > 0.05f) {
            p->dizzy += shake * dt * 70.0f;
            shaking = true;
        }
        if (amag < 0.35f) {
            const uint32_t before = p->freefall_ms;
            p->freefall_ms += dtms;
            if (before < 120 && p->freefall_ms >= 120) {
                set_expr(p, now, PET_EXP_SURPRISED, 1200);
                set_fx(p, now, PET_FX_BANG, 900);
                if (p->action == PET_ACT_SLEEP) p->action = PET_ACT_IDLE;
                set_event(p, now, "失重了一下（被抛起来或掉落）");
            }
        } else {
            if (p->freefall_ms >= 120 && p->jump_h <= 0.0f) p->jump_v = 220.0f;
            p->freefall_ms = 0;
        }
        if (fabsf(amag - 1.0f) < 0.3f && !shaking) tilt = ax;
    }
    p->tilt_g = tilt;
    if (!shaking) p->dizzy -= dt * 14.0f;
    if (p->dizzy < 0.0f) p->dizzy = 0.0f;
    if (p->dizzy > 100.0f) p->dizzy = 100.0f;

    if (p->dizzy >= 60.0f && p->action != PET_ACT_DIZZY) {
        p->action = PET_ACT_DIZZY;
        p->action_until = now + 3000;
        p->vx = 0.0f;
        p->dizzy_times++;
        set_fx(p, now, PET_FX_SPIRAL, 3000);
        set_event(p, now, "被甩晕了（第 %u 次）", (unsigned)p->dizzy_times);
    }

    const bool can_slide = p->action != PET_ACT_DIZZY &&
                           (p->action != PET_ACT_SLEEP || fabsf(tilt) > 0.6f);
    if (can_slide && fabsf(tilt) > 0.35f) {
        if (p->action != PET_ACT_SLIDE) {
            p->action = PET_ACT_SLIDE;
            set_expr(p, now, PET_EXP_SURPRISED, 800);
            if (now - p->last_event_ms > 5000u || strncmp(p->last_event, "设备被倾斜", 15) != 0) {
                set_event(p, now, "设备被倾斜，你滑向了%s边", tilt > 0 ? "右" : "左");
            }
        }
        p->vx = tilt * 320.0f;
        p->facing = p->vx > 0 ? 1 : -1;
        p->action_until = now + 400;
    }

    /* 动作推进 */
    const float speed = 14.0f * (float)p->scale;
    switch (p->action) {
        case PET_ACT_WALK: {
            const float dx = p->target_x - p->x;
            const float v = speed * ((p->annoy > 60.0f) ? 1.8f : 1.0f);
            if (fabsf(dx) <= v * dt || fabsf(dx) < 2.0f) {
                p->x = p->target_x;
                p->action = PET_ACT_IDLE;
                p->action_until = now + (uint32_t)rnd_range(p, 1500, 3500);
            } else {
                p->facing = dx > 0 ? 1 : -1;
                p->x += (dx > 0 ? v : -v) * dt;
            }
            if ((int32_t)(now - p->action_until) > 0) p->action = PET_ACT_IDLE;
            break;
        }
        case PET_ACT_SLIDE:
            p->x += p->vx * dt;
            if (p->x <= min_x(p) || p->x >= max_x(p)) p->vx = 0.0f;
            if ((int32_t)(now - p->action_until) > 0) {
                p->action = PET_ACT_SIT;
                p->action_until = now + 2000;
                p->vx = 0.0f;
            }
            break;
        case PET_ACT_DIZZY:
            if ((int32_t)(now - p->action_until) > 0) {
                if (p->dizzy < 30.0f) {
                    p->action = PET_ACT_SIT;
                    p->action_until = now + 2500;
                    set_expr(p, now, PET_EXP_SAD, 1500);
                } else {
                    p->action_until = now + 500;
                }
            }
            break;
        case PET_ACT_JUMP:
        case PET_ACT_REACT:
            if ((int32_t)(now - p->action_until) > 0 && p->jump_h <= 0.0f) {
                p->action = PET_ACT_IDLE;
                p->action_until = now + (uint32_t)rnd_range(p, 1000, 2500);
            }
            break;
        default:
            if ((int32_t)(now - p->action_until) > 0) choose_next(p, now);
            break;
    }

    if (p->jump_h > 0.0f || p->jump_v > 0.0f) {
        p->jump_v -= 900.0f * dt;
        p->jump_h += p->jump_v * dt;
        if (p->jump_h <= 0.0f) { p->jump_h = 0.0f; p->jump_v = 0.0f; }
        /* 跳高不超过活动区顶部，猫不会画到状态栏或气泡上 */
        const float max_jump = (float)(ground_y(p) - cat_w(p) - 4);
        if (p->jump_h > max_jump) {
            p->jump_h = max_jump > 0.0f ? max_jump : 0.0f;
            if (p->jump_v > 0.0f) p->jump_v = 0.0f;
        }
    }
    clamp_x(p);

    if ((int32_t)(now - p->next_blink) >= 0) {
        p->blink_until = now + 140;
        p->next_blink = now + (uint32_t)rnd_range(p, 2200, 5200);
    }
    if (p->fx && (int32_t)(now - p->fx_until) > 0) p->fx = PET_FX_NONE;
}

/* ── 触摸 ────────────────────────────────────────────────────────────── */
void pet_sprite_bounds(const pet_sprite_t* p, int* x0, int* y0, int* x1, int* y1) {
    if (!p) return;
    const int w = cat_w(p);
    const int left = (int)p->x - w / 2;
    const int top = ground_y(p) - w - (int)p->jump_h;
    if (x0) *x0 = left;
    if (y0) *y0 = top;
    if (x1) *x1 = left + w;
    if (y1) *y1 = top + w;
}

pet_touch_result_t pet_sprite_touch(pet_sprite_t* p, uint32_t now, int lx, int ly, int gesture) {
    if (!p) return PET_TOUCH_MISS;
    if (lx < 0 || ly < 0 || lx >= p->stage_w || ly >= p->stage_h) return PET_TOUCH_MISS;
    int x0, y0, x1, y1;
    pet_sprite_bounds(p, &x0, &y0, &x1, &y1);
    const int mg = 2 * (int)p->scale;
    const bool on_cat = lx >= x0 - mg && lx < x1 + mg && ly >= y0 - mg && ly < y1 + mg;

    if (on_cat && gesture == PET_TOUCH_LONG) {
        p->annoy -= 35.0f;
        if (p->annoy < 0.0f) p->annoy = 0.0f;
        p->dizzy -= 30.0f;
        if (p->dizzy < 0.0f) p->dizzy = 0.0f;
        p->total_strokes++;
        set_fx(p, now, PET_FX_HEART, 1500);
        if (p->action == PET_ACT_SLEEP) {
            set_event(p, now, "睡着时被摸了摸，睡得更香了");
        } else {
            set_expr(p, now, PET_EXP_CONTENT, 3000);
            if (p->action == PET_ACT_WALK) p->action = PET_ACT_SIT;
            p->action_until = now + 3000;
            set_event(p, now, "被摸了摸，挺舒服");
        }
        return PET_TOUCH_STROKED;
    }

    if (on_cat && gesture == PET_TOUCH_TAP) {
        if (now - p->last_poke_ms > 3000u) p->poke_count = 0;
        if (p->poke_count < 255) p->poke_count++;
        p->last_poke_ms = now;
        p->total_pokes++;
        if (p->action == PET_ACT_SLEEP) {
            p->action = PET_ACT_REACT;
            p->action_until = now + 900;
            p->annoy += 30.0f;
            set_expr(p, now, PET_EXP_ANGRY, 2500);
            set_fx(p, now, PET_FX_ANGER, 1500);
            set_event(p, now, "睡着时被戳醒了，有起床气");
        } else {
            p->annoy += 14.0f;
            if (p->annoy >= 70.0f) {
                set_expr(p, now, PET_EXP_ANGRY, 3000);
                set_fx(p, now, PET_FX_ANGER, 1500);
                p->target_x = (lx < p->stage_w / 2) ? max_x(p) : min_x(p);
                p->action = PET_ACT_WALK;
                p->action_until = now + 8000;
                set_event(p, now, "3 秒内被戳了 %u 下，烦了，走开了", (unsigned)p->poke_count);
            } else if (p->annoy >= 40.0f) {
                set_expr(p, now, PET_EXP_ANGRY, 1200);
                set_fx(p, now, PET_FX_SWEAT, 1000);
                p->action = PET_ACT_REACT;
                p->action_until = now + 600;
                set_event(p, now, "被戳了 %u 下，有点不耐烦", (unsigned)p->poke_count);
            } else {
                set_expr(p, now, p->mood_expr == PET_EXP_HAPPY ? PET_EXP_HAPPY : PET_EXP_SURPRISED, 700);
                set_fx(p, now, p->mood_expr == PET_EXP_HAPPY ? PET_FX_HEART : PET_FX_BANG, 800);
                if (p->jump_h <= 0.0f) p->jump_v = 220.0f;
                p->action = PET_ACT_REACT;
                p->action_until = now + 600;
                set_event(p, now, "被人戳了一下");
            }
        }
        if (p->annoy > 100.0f) p->annoy = 100.0f;
        p->facing = (lx < (int)p->x) ? -1 : 1;
        return PET_TOUCH_POKED;
    }

    if (!on_cat && gesture == PET_TOUCH_TAP) {
        if (p->action == PET_ACT_SLEEP) {
            set_event(p, now, "人点屏幕想叫你，你在睡觉，没醒");
            return PET_TOUCH_IGNORED;
        }
        if (p->annoy >= 55.0f || p->action == PET_ACT_DIZZY) {
            if (p->action != PET_ACT_DIZZY) {
                set_expr(p, now, PET_EXP_ANGRY, 1000);
                set_fx(p, now, PET_FX_ANGER, 900);
            }
            set_event(p, now, "人叫你过去，你%s，没理", p->action == PET_ACT_DIZZY ? "还晕着" : "还在气头上");
            return PET_TOUCH_IGNORED;
        }
        p->target_x = (float)lx;
        clamp_x(p);
        p->action = PET_ACT_WALK;
        p->action_until = now + 8000;
        set_expr(p, now, PET_EXP_CURIOUS, 1500);
        set_fx(p, now, PET_FX_QUESTION, 900);
        set_event(p, now, "人点了点屏幕叫你过去");
        return PET_TOUCH_CALLED;
    }
    return PET_TOUCH_MISS;
}

pet_expr_t pet_sprite_expr(const pet_sprite_t* p, uint32_t now) {
    if (!p) return PET_EXP_NORMAL;
    if (p->action == PET_ACT_DIZZY) return PET_EXP_DIZZY;
    if (p->expr_until && (int32_t)(now - p->expr_until) < 0) return (pet_expr_t)p->expr;
    if (p->action == PET_ACT_SLEEP) return PET_EXP_SLEEPY;
    if (p->action == PET_ACT_GROOM) return PET_EXP_CONTENT;
    return (pet_expr_t)p->mood_expr;
}

/* ── 描述 ────────────────────────────────────────────────────────────── */
size_t pet_sprite_describe(const pet_sprite_t* p, uint32_t now, char* out, size_t cap) {
    if (!p || !out || cap == 0) return 0;
    static const char* const kDoing[PET_ACT__COUNT] = {
        "在发呆", "在走动", "坐着", "在睡觉", "在跳", "头晕，原地打转", "在对人的动作做反应", "在舔毛", "被倾斜得往一边滑"};
    int n = snprintf(out, cap, "[桌面小猫] 你此刻在屏幕上%s", kDoing[p->action % PET_ACT__COUNT]);
    size_t used = n > 0 ? ((size_t)n < cap ? (size_t)n : cap - 1) : 0;
#define APPEND(...) do { if (used + 1 < cap) { int k = snprintf(out + used, cap - used, __VA_ARGS__); \
        if (k > 0) used += ((size_t)k < cap - used) ? (size_t)k : cap - used - 1; } } while (0)
    if (p->annoy >= 40.0f) APPEND("，有点烦");
    if (p->dizzy >= 30.0f && p->action != PET_ACT_DIZZY) APPEND("，还有点晕");
    if (p->last_event[0] && now - p->last_event_ms < 120000u) {
        APPEND("。最近：%s（%u 秒前）", p->last_event, (unsigned)((now - p->last_event_ms) / 1000u));
    }
    APPEND("。开机以来被戳 %u 次、被摸 %u 次、被甩晕 %u 次。",
           (unsigned)p->total_pokes, (unsigned)p->total_strokes, (unsigned)p->dizzy_times);
#undef APPEND
    return cpet_utf8_sanitize_inplace(out, true);
}

/* ── 绘制 ────────────────────────────────────────────────────────────── */
static char sprite_at(const ui_theme_t* t, int col, int row) {
    if (t->has_sprite) return t->sprite[row * UI_THEME_SPRITE_W + col];
    const char* line = ui_theme_default_sprite_row(row);
    return line ? line[col] : '.';
}

static void tline(ui_render_t* r, int x0, int y0, int x1, int y1, int th, uint16_t c) {
    if (th < 1) th = 1;
    const int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    const int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    const int h = th / 2;
    for (int guard = 0; guard < 2000; guard++) {
        ui_render_fill_rect(r, x0 - h, y0 - h, th, th, c);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

typedef struct { int x0, y0, x1, y1; bool any; } box_t;
static void box_add(box_t* b, int x0, int y0, int x1, int y1) {
    if (!b->any) { b->x0 = x0; b->y0 = y0; b->x1 = x1; b->y1 = y1; b->any = true; return; }
    if (x0 < b->x0) b->x0 = x0;
    if (y0 < b->y0) b->y0 = y0;
    if (x1 > b->x1) b->x1 = x1;
    if (y1 > b->y1) b->y1 = y1;
}

enum { EYE_OPEN = 0, EYE_LINE, EYE_HAPPY, EYE_CONTENT, EYE_BIG, EYE_ANGRY, EYE_SAD, EYE_X, EYE_HALF };

static const uint8_t kHeart7[6] = {0x36, 0x7F, 0x7F, 0x3E, 0x1C, 0x08};

static void draw_heart(ui_render_t* r, int cx, int cy, int u, uint16_t c) {
    for (int j = 0; j < 6; j++)
        for (int i = 0; i < 7; i++)
            if ((kHeart7[j] >> (6 - i)) & 1) ui_render_fill_rect(r, cx - 7 * u / 2 + i * u, cy - 3 * u + j * u, u, u, c);
}

void pet_sprite_render(ui_render_t* r, const ui_theme_t* t, const pet_sprite_t* p,
                       int sx, int sy, uint32_t now) {
    if (!r || !t || !p) return;
    const int s = p->scale;
    const int u = s / 2 > 1 ? s / 2 : 1;
    const int W = 16 * s;
    const uint32_t a = p->anim_ms;
    const bool walking = p->action == PET_ACT_WALK || p->action == PET_ACT_SLIDE;
    const bool sleeping = p->action == PET_ACT_SLEEP;

    int bob = 0, head_bob = 0, jitter = 0;
    if (walking) bob = ((a / 160u) & 1u) ? -u : 0;
    else if (p->action == PET_ACT_IDLE || p->action == PET_ACT_SIT || sleeping || p->action == PET_ACT_GROOM) {
        const uint32_t period = sleeping ? 2400u : 1800u;
        head_bob = ((a % period) < period / 2) ? 0 : (s / 4 > 1 ? s / 4 : 1);
    }
    if (p->action == PET_ACT_DIZZY) jitter = (int)(sinf((float)a / 90.0f) * (float)s);

    const int ground = sy + ground_y(p);
    const int left = sx + (int)p->x - W / 2 + jitter;
    const int top = ground - W - (int)p->jump_h + bob;
    const int dirx = p->facing >= 0 ? 1 : -1;

    const uint16_t c_out = ui_theme_565(t->pet_outline);
    const uint16_t c_body = ui_theme_565(t->pet_body);
    const uint16_t c_light = ui_theme_565(t->pet_light);
    const uint16_t c_eye = ui_theme_565(t->pet_eye);
    const uint16_t c_nose = ui_theme_565(t->pet_nose);
    const uint16_t c_acc = ui_theme_565(t->pet_acc);
    const uint32_t hl_rgb = ui_theme_contrast(t->pet_eye, 0xFFFFFF) >= 2.0f ? 0xFFFFFF : t->pet_body;
    const uint16_t c_hl = ui_theme_565(hl_rgb);

    /* 影子 */
    {
        float shrink = p->jump_h / 120.0f;
        if (shrink > 0.5f) shrink = 0.5f;
        const int sw = (int)((float)W * 0.7f * (1.0f - shrink));
        const uint16_t c_sh = ui_theme_565(ui_theme_mix(t->bg, t->pet_outline, 70));
        const int scx = sx + (int)p->x + jitter;
        ui_render_fill_rect(r, scx - sw / 2, ground - 1, sw, s > 2 ? s / 2 + 1 : 2, c_sh);
        ui_render_fill_rect(r, scx - sw / 2 + s, ground - 1 + (s > 2 ? s / 2 + 1 : 2), sw - 2 * s, s > 3 ? s / 3 : 1, c_sh);
    }

    /* 尾巴（只给内置造型画；自定义造型自己画尾巴） */
    if (!t->has_sprite) {
        const int out = -dirx;
        const int bx = left + (dirx > 0 ? 2 : 13) * s + s / 2;
        const int by = top + 13 * s + s / 2;
        int pts[4][2];
        if (sleeping) {
            pts[0][0] = bx; pts[0][1] = by;
            pts[1][0] = bx + out * 2 * s; pts[1][1] = by + s;
            pts[2][0] = bx + out * 3 * s; pts[2][1] = by + 2 * s;
            pts[3][0] = bx + out * 1 * s; pts[3][1] = by + 2 * s + s / 2;
        } else {
            const float wag = sinf((float)a / (walking ? 160.0f : 420.0f));
            pts[0][0] = bx; pts[0][1] = by;
            pts[1][0] = bx + out * 2 * s; pts[1][1] = by - s / 2;
            pts[2][0] = bx + out * 3 * s + (int)(wag * (float)s * 0.6f); pts[2][1] = by - 3 * s;
            pts[3][0] = bx + out * 2 * s + (int)(wag * (float)s * 1.4f); pts[3][1] = by - 5 * s;
        }
        const int tb = s - 1 > 2 ? s - 1 : 2;
        for (int i = 0; i < 3; i++) tline(r, pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1], tb + 2, c_out);
        for (int i = 0; i < 3; i++) tline(r, pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1], tb, c_body);
    }

    /* 表情 -> 眼睛画法 */
    const pet_expr_t e = pet_sprite_expr(p, now);
    int mode;
    switch (e) {
        case PET_EXP_HAPPY: mode = EYE_HAPPY; break;
        case PET_EXP_CONTENT: mode = EYE_CONTENT; break;
        case PET_EXP_SAD: mode = EYE_SAD; break;
        case PET_EXP_ANGRY: mode = EYE_ANGRY; break;
        case PET_EXP_SLEEPY: mode = sleeping ? EYE_LINE : EYE_HALF; break;
        case PET_EXP_SURPRISED: mode = EYE_BIG; break;
        case PET_EXP_DIZZY: mode = EYE_X; break;
        default: mode = EYE_OPEN; break;
    }
    const bool blink = (int32_t)(now - p->blink_until) < 0;
    if (blink && (mode == EYE_OPEN || mode == EYE_SAD || mode == EYE_ANGRY)) mode = EYE_LINE;
    const bool hide_eyes = !(mode == EYE_OPEN || mode == EYE_SAD || mode == EYE_ANGRY);

    /* 精灵本体：先画身体（第 10 行起），再画头（可随呼吸下沉 head_bob） */
    box_t eye_l = {0, 0, 0, 0, false}, eye_r = {0, 0, 0, 0, false}, nose = {0, 0, 0, 0, false};
    for (int pass = 0; pass < 2; pass++) {
        const int r0 = pass == 0 ? 10 : 0, r1 = pass == 0 ? 16 : 10;
        for (int row = r0; row < r1; row++) {
            const int yoff = (row < 10) ? head_bob : 0;
            for (int col = 0; col < 16; col++) {
                const int src = dirx > 0 ? col : 15 - col;
                char c = sprite_at(t, src, row);
                if (c == '.' || c == '\0') continue;
                const int px = left + col * s, py = top + row * s + yoff;
                if (c == 'e' || c == 'w') {
                    box_add(col < 8 ? &eye_l : &eye_r, px, py, px + s, py + s);
                    if (hide_eyes) c = 'b';
                }
                if (c == 'n') box_add(&nose, px, py, px + s, py + s);
                uint16_t col565;
                switch (c) {
                    case 'o': col565 = c_out; break;
                    case 'l': col565 = c_light; break;
                    case 'e': col565 = c_eye; break;
                    case 'w': col565 = c_hl; break;
                    case 'n': col565 = c_nose; break;
                    case 'a': col565 = c_acc; break;
                    default: col565 = c_body; break;
                }
                ui_render_fill_rect(r, px, py, s, s, col565);
            }
        }
    }

    /* 眼睛 */
    const int th = s / 2 > 2 ? s / 2 : 2;
    const box_t* eyes[2] = {&eye_l, &eye_r};
    for (int i = 0; i < 2; i++) {
        const box_t* b = eyes[i];
        if (!b->any) continue;
        const int bw = b->x1 - b->x0, bh = b->y1 - b->y0;
        const int cx = (b->x0 + b->x1) / 2;
        const bool is_left = (i == 0);
        const int outer_x = is_left ? b->x0 - u : b->x1 + u;
        const int inner_x = is_left ? b->x1 + u / 2 : b->x0 - u / 2;
        switch (mode) {
            case EYE_LINE:
                ui_render_fill_rect(r, b->x0 - u / 2, b->y0 + bh * 3 / 5 - th / 2, bw + u, th, c_eye);
                break;
            case EYE_HALF:
                ui_render_fill_rect(r, b->x0, b->y0 + bh / 2, bw, bh - bh / 2, c_eye);
                ui_render_fill_rect(r, b->x0 - u / 2, b->y0 + bh / 2 - th / 2, bw + u, th, c_out);
                break;
            case EYE_HAPPY:
                tline(r, b->x0 - u / 2, b->y1 - 1, cx, b->y0, th, c_eye);
                tline(r, cx, b->y0, b->x1 + u / 2 - 1, b->y1 - 1, th, c_eye);
                break;
            case EYE_CONTENT:
                tline(r, b->x0 - u / 2, b->y0 + bh / 3, cx, b->y1 - 1, th, c_eye);
                tline(r, cx, b->y1 - 1, b->x1 + u / 2 - 1, b->y0 + bh / 3, th, c_eye);
                break;
            case EYE_BIG:
                ui_render_fill_rect(r, b->x0 - u, b->y0 - u, bw + 2 * u, bh + 2 * u, c_eye);
                ui_render_fill_rect(r, b->x0 - u + 1, b->y0 - u + 1, u > 1 ? u : 1, u > 1 ? u : 1, c_hl);
                break;
            case EYE_X:
                tline(r, b->x0 - u / 2, b->y0 - u / 2, b->x1 + u / 2 - 1, b->y1 + u / 2 - 1, th, c_eye);
                tline(r, b->x1 + u / 2 - 1, b->y0 - u / 2, b->x0 - u / 2, b->y1 + u / 2 - 1, th, c_eye);
                break;
            case EYE_ANGRY: {
                /* 内侧低、外侧高的斜线，把线上方的眼睛遮掉 */
                const int y_out = b->y0 - u / 2, y_in = b->y0 + bh / 2;
                for (int xx = b->x0; xx < b->x1; xx++) {
                    const int span = inner_x - outer_x;
                    const int yy = span ? y_out + (y_in - y_out) * (xx - outer_x) / span : y_in;
                    if (yy > b->y0) ui_render_fill_rect(r, xx, b->y0, 1, yy - b->y0, c_body);
                }
                tline(r, outer_x, y_out, inner_x, y_in, th, c_out);
                break;
            }
            case EYE_SAD: {
                ui_render_fill_rect(r, b->x0, b->y0, bw, bh / 3, c_body);
                tline(r, outer_x, b->y0 + bh / 4, inner_x, b->y0 - u, th, c_out);
                if (!is_left) {
                    const uint16_t c_tear = ui_theme_565(0x7DD3FC);
                    const int ty = b->y1 + u + (int)((a / 60u) % (uint32_t)(3 * s));
                    ui_render_fill_rect(r, b->x1 - u, ty, u, u, c_tear);
                    ui_render_fill_rect(r, b->x1 - u - u / 2, ty + u, 2 * u, u + 1, c_tear);
                }
                break;
            }
            default:
                break;
        }
    }

    /* 嘴（在鼻子下面） */
    if (nose.any) {
        const int my = nose.y1 + 1;
        const int ncx = (nose.x0 + nose.x1) / 2;
        const int mth = s / 3 > 1 ? s / 3 : 1;
        switch (e) {
            case PET_EXP_HAPPY:
            case PET_EXP_CONTENT:
                tline(r, nose.x0 - s / 2, my, ncx, my + u, mth, c_out);
                tline(r, ncx, my + u, nose.x1 + s / 2, my, mth, c_out);
                break;
            case PET_EXP_SAD:
                tline(r, nose.x0 - s / 2, my + u, ncx, my, mth, c_out);
                tline(r, ncx, my, nose.x1 + s / 2, my + u, mth, c_out);
                break;
            case PET_EXP_ANGRY:
                ui_render_fill_rect(r, nose.x0 - s / 2, my + u / 2, (nose.x1 - nose.x0) + s, mth, c_out);
                break;
            case PET_EXP_SURPRISED:
                ui_render_fill_rect(r, ncx - u / 2, my, u + 1, u + 1, c_out);
                break;
            default:
                break;
        }
    }

    /* 配件（16x16 网格坐标，朝向翻转） */
    {
        auto gx = [&](int col) { return left + (dirx > 0 ? col : 15 - col) * s; };
        const int hb = head_bob;
        switch (t->pet_accessory) {
            case PET_ACC_ANTENNA: {
                const int ax = left + W / 2 - (u > 1 ? u / 2 : 0);
                ui_render_fill_rect(r, ax, top - 2 * s + hb, u > 1 ? u : 1, 5 * s, c_out);
                const bool lit = ((a / 700u) & 1u) == 0u;
                ui_render_fill_rect(r, left + W / 2 - s / 2 - 1, top - 3 * s + hb, s + 2, s + 2, c_out);
                ui_render_fill_rect(r, left + W / 2 - s / 2, top - 3 * s + 1 + hb, s, s, lit ? c_acc : c_light);
                break;
            }
            case PET_ACC_BOW: {
                const int bcx = gx(12) + s / 2, bcy = top + 2 * s + s / 2 + hb;
                static const char* kBow[3] = {"aa.aa", "aaaaa", "aa.aa"};
                for (int j = 0; j < 3; j++)
                    for (int i = 0; i < 5; i++)
                        if (kBow[j][i] == 'a') ui_render_fill_rect(r, bcx - 5 * u / 2 + i * u, bcy - 3 * u / 2 + j * u, u, u, c_acc);
                ui_render_fill_rect(r, bcx - u / 2, bcy - u / 2, u, u, ui_theme_565(ui_theme_mix(t->pet_acc, t->pet_outline, 110)));
                break;
            }
            case PET_ACC_HEADPHONES:
                ui_render_fill_rect(r, left + 3 * s, top + 2 * s + hb, 10 * s, u > 1 ? u : 1, c_acc);
                ui_render_fill_rect(r, left + 1 * s, top + 3 * s + hb, u > 1 ? u : 1, 3 * s, c_acc);
                ui_render_fill_rect(r, left + 15 * s - u, top + 3 * s + hb, u > 1 ? u : 1, 3 * s, c_acc);
                ui_render_fill_rect(r, left - u, top + 6 * s + hb, 2 * s, 3 * s, c_out);
                ui_render_fill_rect(r, left - u + 1, top + 6 * s + 1 + hb, 2 * s - 2, 3 * s - 2, c_acc);
                ui_render_fill_rect(r, left + 14 * s + u, top + 6 * s + hb, 2 * s, 3 * s, c_out);
                ui_render_fill_rect(r, left + 14 * s + u + 1, top + 6 * s + 1 + hb, 2 * s - 2, 3 * s - 2, c_acc);
                break;
            case PET_ACC_SCARF:
                ui_render_fill_rect(r, left + 3 * s, top + 10 * s, 10 * s, s, c_acc);
                ui_render_fill_rect(r, gx(9), top + 11 * s, 2 * s, 2 * s, c_acc);
                ui_render_fill_rect(r, gx(9), top + 12 * s + s / 2, 2 * s, u > 1 ? u / 2 + 1 : 1, c_out);
                break;
            case PET_ACC_VISOR:
                ui_render_fill_rect(r, left + 2 * s, top + 5 * s + hb, 12 * s, u > 1 ? u : 1, c_acc);
                ui_render_fill_rect(r, left + 1 * s, top + 5 * s + hb, s, 3 * s, c_acc);
                ui_render_fill_rect(r, left + 14 * s, top + 5 * s + hb, s, 3 * s, c_acc);
                break;
            default:
                break;
        }
    }

    /* 舔毛的爪子 */
    if (p->action == PET_ACT_GROOM) {
        const int up = ((a / 260u) & 1u) ? s : 0;
        const int px = left + (dirx > 0 ? 9 : 5) * s;
        const int py = top + 9 * s - up + head_bob;
        ui_render_fill_rect(r, px - 1, py - 1, 2 * s + 2, 2 * s + 2, c_out);
        ui_render_fill_rect(r, px, py, 2 * s, 2 * s, c_light);
    }

    /* 特效：限制在活动区内 */
    const int hx = sx + (int)p->x + jitter;
    int hy = top - 4 * s;
    if (hy < sy + 4) hy = sy + 4;
    const uint32_t fx_dur = p->fx_until > p->fx_start ? p->fx_until - p->fx_start : 1u;
    const float prog = (p->fx && (int32_t)(now - p->fx_start) >= 0) ? (float)(now - p->fx_start) / (float)fx_dur : 0.0f;
    const int rise = (int)(prog * 3.0f * (float)s);
    switch (p->fx) {
        case PET_FX_HEART: draw_heart(r, hx + W / 3, hy - rise, u > 1 ? u : 2, ui_theme_565(t->bad)); break;
        case PET_FX_BANG: ui_render_text_scaled(r, hx + W / 3, hy - 4 * u - rise, "!", ui_theme_565(t->warn), (uint8_t)(u + 1)); break;
        case PET_FX_QUESTION: ui_render_text_scaled(r, hx + W / 3, hy - 4 * u - rise, "?", ui_theme_565(t->accent2), (uint8_t)(u + 1)); break;
        case PET_FX_SWEAT: {
            const uint16_t c = ui_theme_565(0x7DD3FC);
            const int dx = left + W - s, dy = top + 2 * s + rise;
            ui_render_fill_rect(r, dx, dy, u, u, c);
            ui_render_fill_rect(r, dx - u / 2, dy + u, 2 * u, 2 * u, c);
            break;
        }
        case PET_FX_ANGER: {
            const uint16_t c = ui_theme_565(t->bad);
            const int ax = left + W - 2 * s, ay = top + s;
            const int L = 2 * u + 1;
            ui_render_fill_rect(r, ax - L, ay - u, L, u, c);
            ui_render_fill_rect(r, ax - u, ay - L, u, L, c);
            ui_render_fill_rect(r, ax + u, ay - L, u, L, c);
            ui_render_fill_rect(r, ax + u, ay - u, L, u, c);
            ui_render_fill_rect(r, ax - L, ay + u, L, u, c);
            ui_render_fill_rect(r, ax - u, ay + u, u, L, c);
            ui_render_fill_rect(r, ax + u, ay + u, u, L, c);
            ui_render_fill_rect(r, ax + u, ay + u, L, u, c);
            break;
        }
        case PET_FX_NOTE: {
            const uint16_t c = ui_theme_565(t->accent);
            const int nx = hx + W / 3, ny = hy - rise;
            ui_render_fill_rect(r, nx + 2 * u, ny - 5 * u, u, 5 * u, c);
            ui_render_fill_rect(r, nx, ny - u, 3 * u, 2 * u, c);
            ui_render_fill_rect(r, nx + 3 * u, ny - 5 * u, 2 * u, u, c);
            break;
        }
        default: break;
    }
    if (p->action == PET_ACT_DIZZY) {
        const uint16_t c = ui_theme_565(t->accent2);
        const float base = (float)a / 180.0f;
        for (int i = 0; i < 3; i++) {
            const float ang = base + (float)i * 2.094f;
            const int px = hx + (int)(cosf(ang) * (float)W * 0.35f);
            const int py = top - s + (int)(sinf(ang) * (float)s * 1.2f) + 2 * s;
            ui_render_fill_rect(r, px - u, py, 2 * u + 1, 1 + u / 2, c);
            ui_render_fill_rect(r, px, py - u, 1 + u / 2, 2 * u + 1, c);
        }
    }
    if (sleeping) {
        const uint16_t c = ui_theme_565(t->text_dim);
        const int ph = (int)((a % 2400u) * (uint32_t)(3 * s) / 2400u);
        ui_render_text_scaled(r, hx + W / 3, hy + 2 * s - ph, "z", c, 2);
        ui_render_text_scaled(r, hx + W / 3 + 3 * s, hy - ph, "Z", c, 3);
    }
}
