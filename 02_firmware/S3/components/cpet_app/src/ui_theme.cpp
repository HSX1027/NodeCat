/**
 * @file ui_theme.cpp
 * @brief 界面主题：预设、校验、局部修改、历史回退、持久化与绘制原语（见 ui_theme.h）。
 */

#include "ui_theme.h"
#include "utf8_safe.h"
#include "esp_attr.h"
#include <ArduinoJson.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── 内置像素猫（16x16，正面坐姿）────────────────────────────────────────
 * . 透明  o 描边  b 身体  l 浅色（耳内/肚皮）  e 眼睛  w 眼睛高光  n 鼻子  a 配件 */
static const char kDefaultSprite[UI_THEME_SPRITE_H][UI_THEME_SPRITE_W + 1] = {
    "..o..........o..",
    ".obo........obo.",
    ".obbo......obbo.",
    ".oblbooooooblbo.",
    ".obbbbbbbbbbbbo.",
    "obbbbbbbbbbbbbbo",
    "obbeebbbbbbeebbo",
    "obbewbbbbbbewbbo",
    "obbbbbbnnbbbbbbo",
    ".obbbbbbbbbbbbo.",
    "..oobbbbbbbboo..",
    "..obbllllllbbo..",
    ".obbllllllllbbo.",
    ".obbllllllllbbo.",
    ".obbbbobbobbbbo.",
    "..oooo.oo.oooo..",
};

static const char* const kShapeNames[UI_SHAPE__COUNT] = {"cut", "round", "square"};
static const char* const kPatternNames[UI_PAT__COUNT] = {
    "none", "grid", "scan", "dots", "hearts", "stars", "circuit", "stripes"};
static const char* const kAccNames[PET_ACC__COUNT] = {
    "none", "visor", "antenna", "bow", "headphones", "scarf"};
static const char* const kPresetNames[] = {"tech", "cute", "minimal", "retro", nullptr};

static EXT_RAM_BSS_ATTR ui_theme_t s_active;
static bool s_active_set = false;

/* ── 小工具 ──────────────────────────────────────────────────────────── */
static void set_err(char* err, size_t cap, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
static void set_err(char* err, size_t cap, const char* fmt, ...) {
    if (!err || cap == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

static int find_name(const char* const* names, int count, const char* s) {
    if (!s) return -1;
    for (int i = 0; i < count; i++) {
        if (strcmp(names[i], s) == 0) return i;
    }
    return -1;
}

uint16_t ui_theme_565(uint32_t rgb) {
    return UI_RGB565((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

uint32_t ui_theme_mix(uint32_t a, uint32_t b, uint8_t t) {
    uint32_t out = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        int ca = (int)((a >> sh) & 0xFF);
        int cb = (int)((b >> sh) & 0xFF);
        int c = ca + (cb - ca) * (int)t / 255;
        out |= (uint32_t)(c & 0xFF) << sh;
    }
    return out;
}

static float lin_ch(uint32_t c8) {
    float v = (float)c8 / 255.0f;
    return v <= 0.03928f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
}

static float rel_lum(uint32_t rgb) {
    return 0.2126f * lin_ch((rgb >> 16) & 0xFF) + 0.7152f * lin_ch((rgb >> 8) & 0xFF) +
           0.0722f * lin_ch(rgb & 0xFF);
}

float ui_theme_contrast(uint32_t a, uint32_t b) {
    float la = rel_lum(a), lb = rel_lum(b);
    if (la < lb) { float t = la; la = lb; lb = t; }
    return (la + 0.05f) / (lb + 0.05f);
}

/* ── 预设 ────────────────────────────────────────────────────────────── */
static void base_fill(ui_theme_t* t) {
    memset(t, 0, sizeof(*t));
    t->font_px = 16;
    t->hud = 1;
    t->stage_h = 220;
    t->bubble_top = 0;
    t->skill_bar = 1;
    t->hint = 1;
    t->chat_split = 1;
    t->pet_scale = 5;
    t->pattern_gap = 24;
}

static void preset_tech(ui_theme_t* t) {
    base_fill(t);
    snprintf(t->name, sizeof(t->name), "科技");
    snprintf(t->preset, sizeof(t->preset), "tech");
    t->bg = 0x05080D; t->panel = 0x0B1622; t->edge = 0x1F4E66;
    t->accent = 0x22D3EE; t->accent2 = 0xF5B83D;
    t->text = 0xE6F1F7; t->text_dim = 0x7B93A8;
    t->bubble_user = 0x0E3B35; t->bubble_cat = 0x10233A;
    t->ok = 0x34D399; t->warn = 0xFBBF24; t->bad = 0xF87171;
    t->pattern_color = 0x0E2230;
    t->shape = UI_SHAPE_CUT; t->corner = 8; t->border = 1;
    t->pattern = UI_PAT_GRID; t->pattern_gap = 24;
    t->pet_body = 0x2B3A4A; t->pet_outline = 0x22D3EE; t->pet_light = 0x4A6075;
    t->pet_eye = 0x67E8F9; t->pet_nose = 0xF472B6; t->pet_acc = 0xF5B83D;
    t->pet_accessory = PET_ACC_ANTENNA;
}

static void preset_cute(ui_theme_t* t) {
    base_fill(t);
    snprintf(t->name, sizeof(t->name), "软萌");
    snprintf(t->preset, sizeof(t->preset), "cute");
    t->bg = 0xFFF1F5; t->panel = 0xFFFFFF; t->edge = 0xF9A8C0;
    t->accent = 0xD63A6E; t->accent2 = 0x7C4DDB;
    t->text = 0x4A2A3A; t->text_dim = 0x8E5A72;
    t->bubble_user = 0xFFD6E5; t->bubble_cat = 0xFFF8E6;
    t->ok = 0x15803D; t->warn = 0xB45309; t->bad = 0xC81E1E;
    t->pattern_color = 0xFBCFE0;
    t->shape = UI_SHAPE_ROUND; t->corner = 14; t->border = 2;
    t->pattern = UI_PAT_HEARTS; t->pattern_gap = 32;
    t->hud = 0;
    t->stage_h = 230;
    t->pet_body = 0xFFFFFF; t->pet_outline = 0x6B3A50; t->pet_light = 0xFFC2D6;
    t->pet_eye = 0x3B1F2B; t->pet_nose = 0xF472B6; t->pet_acc = 0xD63A6E;
    t->pet_accessory = PET_ACC_BOW;
}

static void preset_minimal(ui_theme_t* t) {
    base_fill(t);
    snprintf(t->name, sizeof(t->name), "极简");
    snprintf(t->preset, sizeof(t->preset), "minimal");
    t->bg = 0x000000; t->panel = 0x111111; t->edge = 0x2A2A2A;
    t->accent = 0xFFFFFF; t->accent2 = 0xBBBBBB;
    t->text = 0xEDEDED; t->text_dim = 0x8A8A8A;
    t->bubble_user = 0x1C1C1C; t->bubble_cat = 0x141414;
    t->ok = 0x8BE28B; t->warn = 0xE2C58B; t->bad = 0xE28B8B;
    t->pattern_color = 0x1A1A1A;
    t->shape = UI_SHAPE_SQUARE; t->corner = 0; t->border = 1;
    t->pattern = UI_PAT_NONE;
    t->hud = 0;
    t->font_px = 24;
    t->stage_h = 200;
    t->skill_bar = 0;
    t->pet_body = 0xEDEDED; t->pet_outline = 0x8A8A8A; t->pet_light = 0xBDBDBD;
    t->pet_eye = 0x000000; t->pet_nose = 0x8A8A8A; t->pet_acc = 0xFFFFFF;
    t->pet_accessory = PET_ACC_NONE;
    t->pet_scale = 4;
}

static void preset_retro(ui_theme_t* t) {
    base_fill(t);
    snprintf(t->name, sizeof(t->name), "复古终端");
    snprintf(t->preset, sizeof(t->preset), "retro");
    t->bg = 0x0B1A0B; t->panel = 0x102610; t->edge = 0x2F6B2F;
    t->accent = 0x7CFC7C; t->accent2 = 0xE8D44D;
    t->text = 0xB6FFB6; t->text_dim = 0x5FAF5F;
    t->bubble_user = 0x143314; t->bubble_cat = 0x0F2A1F;
    t->ok = 0x7CFC7C; t->warn = 0xE8D44D; t->bad = 0xFF7A5C;
    t->pattern_color = 0x123012;
    t->shape = UI_SHAPE_SQUARE; t->corner = 0; t->border = 2;
    t->pattern = UI_PAT_SCAN; t->pattern_gap = 8;
    t->pet_body = 0x1F5F1F; t->pet_outline = 0x7CFC7C; t->pet_light = 0x2F7F2F;
    t->pet_eye = 0xB6FFB6; t->pet_nose = 0xE8D44D; t->pet_acc = 0xE8D44D;
    t->pet_accessory = PET_ACC_HEADPHONES;
    t->pet_scale = 5;
}

void ui_theme_default(ui_theme_t* t) {
    if (t) preset_tech(t);
}

const char* const* ui_theme_preset_names(void) {
    return kPresetNames;
}

bool ui_theme_preset(const char* name, ui_theme_t* out) {
    if (!name || !out) return false;
    if (strcmp(name, "tech") == 0)    { preset_tech(out); return true; }
    if (strcmp(name, "cute") == 0)    { preset_cute(out); return true; }
    if (strcmp(name, "minimal") == 0) { preset_minimal(out); return true; }
    if (strcmp(name, "retro") == 0)   { preset_retro(out); return true; }
    return false;
}

/* ── 存储与历史 ───────────────────────────────────────────────────────── */
void ui_theme_store_init(ui_theme_store_t* s) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
    ui_theme_default(&s->versions[0]);
    s->count = 1;
}

const ui_theme_t* ui_theme_current(const ui_theme_store_t* s) {
    if (!s || s->count == 0) return ui_theme_active();
    return &s->versions[s->count - 1];
}

static void store_push(ui_theme_store_t* s, const ui_theme_t* t) {
    if (s->count >= UI_THEME_HISTORY) {
        memmove(&s->versions[0], &s->versions[1], sizeof(ui_theme_t) * (UI_THEME_HISTORY - 1));
        s->count = UI_THEME_HISTORY - 1;
    }
    s->versions[s->count++] = *t;
    s->serial++;
    s->last_error[0] = '\0';
    ui_theme_set_active(t);
}

static void store_reject(ui_theme_store_t* s, const char* why) {
    snprintf(s->last_error, sizeof(s->last_error), "%s", why ? why : "未知原因");
}

/* ── 布局 ────────────────────────────────────────────────────────────── */
bool ui_theme_desk_layout(const ui_theme_t* t, ui_desk_layout_t* o) {
    if (!t || !o) return false;
    const int bubble_h = (t->font_px >= 24) ? 132 : UI_THEME_BUBBLE_H;
    const int bottom = t->hint ? (UI_THEME_HINT_Y - 6) : (UI_H - 8);
    const int extra = UI_THEME_GAP + bubble_h + (t->skill_bar ? UI_THEME_GAP + UI_THEME_SKILL_H : 0);
    int stage_h = t->stage_h;
    const bool ok = UI_THEME_TOP + stage_h + extra <= bottom;
    if (!ok) {
        stage_h = bottom - UI_THEME_TOP - extra;
        if (stage_h < 100) stage_h = 100;
    }
    o->stage_h = stage_h;
    o->bubble_h = bubble_h;
    if (t->bubble_top) {
        o->bubble_y = UI_THEME_TOP;
        o->stage_y = UI_THEME_TOP + bubble_h + UI_THEME_GAP;
    } else {
        o->stage_y = UI_THEME_TOP;
        o->bubble_y = UI_THEME_TOP + stage_h + UI_THEME_GAP;
    }
    const int after = t->bubble_top ? (o->stage_y + stage_h) : (o->bubble_y + bubble_h);
    o->skill_y = after + (t->skill_bar ? UI_THEME_GAP : 0);
    o->skill_h = t->skill_bar ? UI_THEME_SKILL_H : 0;
    o->hint_y = t->hint ? UI_THEME_HINT_Y : -1;
    return ok;
}

/* ── 校验 ────────────────────────────────────────────────────────────── */
static bool check_pair(const char* an, uint32_t a, const char* bn, uint32_t b, float need,
                       char* err, size_t cap) {
    const float c = ui_theme_contrast(a, b);
    if (c + 1e-4f < need) {
        set_err(err, cap, "%s(#%06X) 与 %s(#%06X) 对比度 %.1f，低于 %.1f，会看不清",
                an, (unsigned)a, bn, (unsigned)b, (double)c, (double)need);
        return false;
    }
    return true;
}

static int sprite_count(const ui_theme_t* t, char ch) {
    int n = 0;
    for (int i = 0; i < UI_THEME_SPRITE_W * UI_THEME_SPRITE_H; i++) {
        const char c = t->has_sprite ? t->sprite[i] : kDefaultSprite[i / 16][i % 16];
        if (c == ch) n++;
    }
    return n;
}

bool ui_theme_validate(const ui_theme_t* t, char* err, size_t cap) {
    if (!t) { set_err(err, cap, "主题为空"); return false; }
    const uint32_t colors[] = {t->bg, t->panel, t->edge, t->accent, t->accent2, t->text,
                               t->text_dim, t->bubble_user, t->bubble_cat, t->ok, t->warn,
                               t->bad, t->pattern_color, t->pet_body, t->pet_outline,
                               t->pet_light, t->pet_eye, t->pet_nose, t->pet_acc};
    for (size_t i = 0; i < sizeof(colors) / sizeof(colors[0]); i++) {
        if (colors[i] > 0xFFFFFFu) { set_err(err, cap, "颜色值越界"); return false; }
    }
    if (t->shape >= UI_SHAPE__COUNT) { set_err(err, cap, "shape 只能是 cut/round/square"); return false; }
    if (t->corner > 16) { set_err(err, cap, "corner 只能 0..16，收到 %u", t->corner); return false; }
    if (t->border > 3) { set_err(err, cap, "border 只能 0..3，收到 %u", t->border); return false; }
    if (t->pattern >= UI_PAT__COUNT) { set_err(err, cap, "pattern 取值无效"); return false; }
    if (t->pattern_gap < 8 || t->pattern_gap > 48) {
        set_err(err, cap, "pattern_gap 只能 8..48，收到 %u", t->pattern_gap); return false;
    }
    if (t->font_px != 16 && t->font_px != 24) {
        set_err(err, cap, "font 只能是 16 或 24，收到 %u", t->font_px); return false;
    }
    if (t->stage_h < 140 || t->stage_h > 320) {
        set_err(err, cap, "stage_h 只能 140..320，收到 %u", t->stage_h); return false;
    }
    if (t->pet_scale < 3 || t->pet_scale > 6) {
        set_err(err, cap, "pet_scale 只能 3..6，收到 %u", t->pet_scale); return false;
    }
    if (t->pet_accessory >= PET_ACC__COUNT) { set_err(err, cap, "pet_accessory 取值无效"); return false; }

    /* 可读性 */
    if (!check_pair("正文 text", t->text, "背景 bg", t->bg, 4.5f, err, cap)) return false;
    if (!check_pair("正文 text", t->text, "面板 panel", t->panel, 4.5f, err, cap)) return false;
    if (!check_pair("正文 text", t->text, "人的气泡 bubble_user", t->bubble_user, 4.5f, err, cap)) return false;
    if (!check_pair("正文 text", t->text, "猫的气泡 bubble_cat", t->bubble_cat, 4.5f, err, cap)) return false;
    if (!check_pair("次要文字 text_dim", t->text_dim, "背景 bg", t->bg, 3.0f, err, cap)) return false;
    if (!check_pair("次要文字 text_dim", t->text_dim, "面板 panel", t->panel, 3.0f, err, cap)) return false;
    if (!check_pair("强调色 accent", t->accent, "背景 bg", t->bg, 3.0f, err, cap)) return false;
    if (!check_pair("强调色 accent", t->accent, "面板 panel", t->panel, 3.0f, err, cap)) return false;
    if (!check_pair("次强调色 accent2", t->accent2, "背景 bg", t->bg, 3.0f, err, cap)) return false;
    if (!check_pair("次强调色 accent2", t->accent2, "猫的气泡 bubble_cat", t->bubble_cat, 3.0f, err, cap)) return false;
    if (!check_pair("ok", t->ok, "面板 panel", t->panel, 3.0f, err, cap)) return false;
    if (!check_pair("warn", t->warn, "面板 panel", t->panel, 3.0f, err, cap)) return false;
    if (!check_pair("bad", t->bad, "面板 panel", t->panel, 3.0f, err, cap)) return false;
    if (t->pattern != UI_PAT_NONE &&
        !check_pair("次要文字 text_dim", t->text_dim, "图案 pattern_color", t->pattern_color, 2.5f, err, cap)) {
        return false;
    }

    /* 像素猫要看得见 */
    {
        const float cb = ui_theme_contrast(t->pet_body, t->bg);
        const float co = ui_theme_contrast(t->pet_outline, t->bg);
        if (cb < 3.0f && co < 3.0f) {
            set_err(err, cap, "像素猫的身体(#%06X)和描边(#%06X)与背景对比度都低于 3（%.1f / %.1f），猫会融进背景",
                    (unsigned)t->pet_body, (unsigned)t->pet_outline, (double)cb, (double)co);
            return false;
        }
        if (!check_pair("猫眼 pet_eye", t->pet_eye, "猫身体 pet_body", t->pet_body, 2.0f, err, cap)) return false;
    }
    if (t->has_sprite) {
        for (int i = 0; i < UI_THEME_SPRITE_W * UI_THEME_SPRITE_H; i++) {
            if (!strchr(".oblewna", t->sprite[i]) || t->sprite[i] == '\0') {
                set_err(err, cap, "sprite 第 %d 行含非法字符 '%c'", i / 16 + 1, t->sprite[i]);
                return false;
            }
        }
        const int solid = UI_THEME_SPRITE_W * UI_THEME_SPRITE_H - sprite_count(t, '.');
        if (solid < 30) { set_err(err, cap, "sprite 只有 %d 个实心像素，至少要 30 个", solid); return false; }
        if (sprite_count(t, 'e') == 0) { set_err(err, cap, "sprite 必须至少有一个 e（眼睛），否则表情没法画"); return false; }
    }

    /* 布局 */
    ui_desk_layout_t lay;
    if (!ui_theme_desk_layout(t, &lay)) {
        const int bubble_h = (t->font_px >= 24) ? 132 : UI_THEME_BUBBLE_H;
        const int bottom = t->hint ? (UI_THEME_HINT_Y - 6) : (UI_H - 8);
        const int extra = UI_THEME_GAP + bubble_h + (t->skill_bar ? UI_THEME_GAP + UI_THEME_SKILL_H : 0);
        set_err(err, cap, "桌面放不下：活动区 %u + 气泡与技能条 %d 超出可用高度 %d px，stage_h 最大只能 %d",
                t->stage_h, extra, bottom - UI_THEME_TOP, bottom - UI_THEME_TOP - extra);
        return false;
    }
    /* 猫高 16*scale，地面留 10 px，头顶还要给跳跃和气泡特效留约 50 px，否则会盖到状态栏 */
    if (lay.stage_h < 16 * t->pet_scale + 60) {
        set_err(err, cap, "活动区 %d px 装不下放大 %u 倍的猫和它跳起来的空间（需要 %d px）",
                lay.stage_h, t->pet_scale, 16 * t->pet_scale + 60);
        return false;
    }
    return true;
}

/* ── JSON → 主题字段 ──────────────────────────────────────────────────── */
static bool parse_color(const char* s, uint32_t* out) {
    if (!s || s[0] != '#') return false;
    const size_t n = strlen(s);
    if (n != 4 && n != 7) return false;
    uint32_t v = 0;
    for (size_t i = 1; i < n; i++) {
        const char c = s[i];
        uint32_t d;
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
        else return false;
        if (n == 4) v = (v << 8) | (d << 4) | d;
        else v = (v << 4) | d;
    }
    *out = v;
    return true;
}

static bool get_bool(JsonVariantConst v, uint8_t* out) {
    if (v.is<bool>()) { *out = v.as<bool>() ? 1 : 0; return true; }
    if (v.is<int>()) {
        const int i = v.as<int>();
        if (i == 0 || i == 1) { *out = (uint8_t)i; return true; }
    }
    return false;
}

static bool get_int(JsonVariantConst v, int lo, int hi, int* out) {
    if (!v.is<int>() || v.is<bool>()) return false;
    const int i = v.as<int>();
    if (i < lo || i > hi) return false;
    *out = i;
    return true;
}

struct ColorKey { const char* key; size_t off; };
static const ColorKey kColorKeys[] = {
    {"bg", offsetof(ui_theme_t, bg)},
    {"panel", offsetof(ui_theme_t, panel)},
    {"edge", offsetof(ui_theme_t, edge)},
    {"accent", offsetof(ui_theme_t, accent)},
    {"accent2", offsetof(ui_theme_t, accent2)},
    {"text", offsetof(ui_theme_t, text)},
    {"text_dim", offsetof(ui_theme_t, text_dim)},
    {"bubble_user", offsetof(ui_theme_t, bubble_user)},
    {"bubble_cat", offsetof(ui_theme_t, bubble_cat)},
    {"ok", offsetof(ui_theme_t, ok)},
    {"warn", offsetof(ui_theme_t, warn)},
    {"bad", offsetof(ui_theme_t, bad)},
    {"pattern_color", offsetof(ui_theme_t, pattern_color)},
    {"pet_body", offsetof(ui_theme_t, pet_body)},
    {"pet_outline", offsetof(ui_theme_t, pet_outline)},
    {"pet_light", offsetof(ui_theme_t, pet_light)},
    {"pet_eye", offsetof(ui_theme_t, pet_eye)},
    {"pet_nose", offsetof(ui_theme_t, pet_nose)},
    {"pet_acc", offsetof(ui_theme_t, pet_acc)},
};

static bool apply_sprite(JsonVariantConst v, ui_theme_t* t, char* err, size_t cap) {
    if (v.is<const char*>()) {
        if (strcmp(v.as<const char*>(), "default") == 0) {
            t->has_sprite = 0;
            memset(t->sprite, 0, sizeof(t->sprite));
            return true;
        }
        set_err(err, cap, "sprite 只能是 16 行字符串数组或 \"default\"");
        return false;
    }
    if (!v.is<JsonArrayConst>()) {
        set_err(err, cap, "sprite 只能是 16 行字符串数组或 \"default\"");
        return false;
    }
    JsonArrayConst arr = v.as<JsonArrayConst>();
    if (arr.size() != UI_THEME_SPRITE_H) {
        set_err(err, cap, "sprite 需要正好 16 行，收到 %u 行", (unsigned)arr.size());
        return false;
    }
    char tmp[UI_THEME_SPRITE_W * UI_THEME_SPRITE_H];
    int row = 0;
    for (JsonVariantConst line : arr) {
        const char* s = line.as<const char*>();
        if (!s || strlen(s) != UI_THEME_SPRITE_W) {
            set_err(err, cap, "sprite 第 %d 行长度必须是 16", row + 1);
            return false;
        }
        memcpy(tmp + row * UI_THEME_SPRITE_W, s, UI_THEME_SPRITE_W);
        row++;
    }
    memcpy(t->sprite, tmp, sizeof(tmp));
    t->has_sprite = 1;
    return true;
}

static bool apply_fields(JsonObjectConst obj, ui_theme_t* t, char* err, size_t cap) {
    /* preset 先套，其它键再覆盖；保留猫自己画的造型 */
    JsonVariantConst pv = obj["preset"];
    if (!pv.isNull()) {
        const char* pn = pv.as<const char*>();
        ui_theme_t base;
        if (!pn || !ui_theme_preset(pn, &base)) {
            set_err(err, cap, "preset 只能是 tech/cute/minimal/retro，收到 %s", pn ? pn : "(非字符串)");
            return false;
        }
        base.has_sprite = t->has_sprite;
        memcpy(base.sprite, t->sprite, sizeof(base.sprite));
        *t = base;
    }

    for (JsonPairConst kv : obj) {
        const char* k = kv.key().c_str();
        JsonVariantConst v = kv.value();
        if (strcmp(k, "preset") == 0) continue;

        bool handled = false;
        for (size_t i = 0; i < sizeof(kColorKeys) / sizeof(kColorKeys[0]); i++) {
            if (strcmp(k, kColorKeys[i].key) == 0) {
                uint32_t c;
                if (!parse_color(v.as<const char*>(), &c)) {
                    set_err(err, cap, "%s 必须是 \"#RRGGBB\" 格式的颜色", k);
                    return false;
                }
                *(uint32_t*)((uint8_t*)t + kColorKeys[i].off) = c;
                handled = true;
                break;
            }
        }
        if (handled) continue;

        int iv = 0;
        uint8_t bv = 0;
        if (strcmp(k, "name") == 0) {
            const char* s = v.as<const char*>();
            if (!s || strlen(s) >= sizeof(t->name)) {
                set_err(err, cap, "name 必须是字符串且不超过 7 个汉字");
                return false;
            }
            snprintf(t->name, sizeof(t->name), "%s", s);
        } else if (strcmp(k, "shape") == 0) {
            const int i = find_name(kShapeNames, UI_SHAPE__COUNT, v.as<const char*>());
            if (i < 0) { set_err(err, cap, "shape 只能是 cut/round/square"); return false; }
            t->shape = (uint8_t)i;
        } else if (strcmp(k, "pattern") == 0) {
            const int i = find_name(kPatternNames, UI_PAT__COUNT, v.as<const char*>());
            if (i < 0) { set_err(err, cap, "pattern 只能是 none/grid/scan/dots/hearts/stars/circuit/stripes"); return false; }
            t->pattern = (uint8_t)i;
        } else if (strcmp(k, "pet_accessory") == 0) {
            const int i = find_name(kAccNames, PET_ACC__COUNT, v.as<const char*>());
            if (i < 0) { set_err(err, cap, "pet_accessory 只能是 none/visor/antenna/bow/headphones/scarf"); return false; }
            t->pet_accessory = (uint8_t)i;
        } else if (strcmp(k, "corner") == 0) {
            if (!get_int(v, 0, 16, &iv)) { set_err(err, cap, "corner 只能是 0..16 的整数"); return false; }
            t->corner = (uint8_t)iv;
        } else if (strcmp(k, "border") == 0) {
            if (!get_int(v, 0, 3, &iv)) { set_err(err, cap, "border 只能是 0..3 的整数"); return false; }
            t->border = (uint8_t)iv;
        } else if (strcmp(k, "pattern_gap") == 0) {
            if (!get_int(v, 8, 48, &iv)) { set_err(err, cap, "pattern_gap 只能是 8..48 的整数"); return false; }
            t->pattern_gap = (uint8_t)iv;
        } else if (strcmp(k, "font") == 0) {
            if (!get_int(v, 16, 24, &iv) || (iv != 16 && iv != 24)) {
                set_err(err, cap, "font 只能是 16 或 24"); return false;
            }
            t->font_px = (uint8_t)iv;
        } else if (strcmp(k, "stage_h") == 0) {
            if (!get_int(v, 140, 320, &iv)) { set_err(err, cap, "stage_h 只能是 140..320 的整数"); return false; }
            t->stage_h = (uint16_t)iv;
        } else if (strcmp(k, "pet_scale") == 0) {
            if (!get_int(v, 3, 6, &iv)) { set_err(err, cap, "pet_scale 只能是 3..6 的整数"); return false; }
            t->pet_scale = (uint8_t)iv;
        } else if (strcmp(k, "hud") == 0) {
            if (!get_bool(v, &bv)) { set_err(err, cap, "hud 只能是 true/false"); return false; }
            t->hud = bv;
        } else if (strcmp(k, "skill_bar") == 0) {
            if (!get_bool(v, &bv)) { set_err(err, cap, "skill_bar 只能是 true/false"); return false; }
            t->skill_bar = bv;
        } else if (strcmp(k, "hint") == 0) {
            if (!get_bool(v, &bv)) { set_err(err, cap, "hint 只能是 true/false"); return false; }
            t->hint = bv;
        } else if (strcmp(k, "bubble") == 0) {
            const char* s = v.as<const char*>();
            if (s && strcmp(s, "top") == 0) t->bubble_top = 1;
            else if (s && strcmp(s, "bottom") == 0) t->bubble_top = 0;
            else { set_err(err, cap, "bubble 只能是 top/bottom"); return false; }
        } else if (strcmp(k, "chat") == 0) {
            const char* s = v.as<const char*>();
            if (s && strcmp(s, "split") == 0) t->chat_split = 1;
            else if (s && strcmp(s, "full") == 0) t->chat_split = 0;
            else { set_err(err, cap, "chat 只能是 split/full"); return false; }
        } else if (strcmp(k, "sprite") == 0) {
            if (!apply_sprite(v, t, err, cap)) return false;
        } else {
            set_err(err, cap, "不认识的界面键 \"%s\"（没有任何修改被应用）", k);
            return false;
        }
    }
    return true;
}

bool ui_theme_apply_patch(ui_theme_store_t* s, const char* json, size_t len, char* err, size_t cap) {
    char local[UI_THEME_ERR_MAX];
    if (!err || cap == 0) { err = local; cap = sizeof(local); }
    err[0] = '\0';
    if (!s || !json || len == 0) { set_err(err, cap, "修改内容为空"); if (s) store_reject(s, err); return false; }

    JsonDocument doc;
    if (deserializeJson(doc, json, len) || !doc.is<JsonObjectConst>()) {
        set_err(err, cap, "ui 修改不是合法的 JSON 对象");
        store_reject(s, err);
        return false;
    }
    JsonObjectConst obj = doc.as<JsonObjectConst>();
    if (obj.size() == 0) {
        set_err(err, cap, "ui 修改对象里没有任何键");
        store_reject(s, err);
        return false;
    }
    /* 静态暂存：真机主任务栈只有 3.5 KB。本模块按约定只在一个任务里调用。 */
    static EXT_RAM_BSS_ATTR ui_theme_t next;
    next = *ui_theme_current(s);
    if (!apply_fields(obj, &next, err, cap) || !ui_theme_validate(&next, err, cap)) {
        store_reject(s, err);
        return false;
    }
    store_push(s, &next);
    return true;
}

bool ui_theme_command(ui_theme_store_t* s, const char* cmd, char* err, size_t cap) {
    char local[UI_THEME_ERR_MAX];
    if (!err || cap == 0) { err = local; cap = sizeof(local); }
    err[0] = '\0';
    if (!s || !cmd || !cmd[0]) { set_err(err, cap, "命令为空"); if (s) store_reject(s, err); return false; }

    if (strcmp(cmd, "revert") == 0 || strcmp(cmd, "undo") == 0 || strncmp(cmd, "revert:", 7) == 0) {
        int n = 1;
        if (strncmp(cmd, "revert:", 7) == 0) {
            char* end = nullptr;
            const long v = strtol(cmd + 7, &end, 10);
            if (!end || *end != '\0' || v < 1) { set_err(err, cap, "revert:N 里的 N 必须是正整数"); store_reject(s, err); return false; }
            n = (int)v;
        }
        if (s->count <= 1) { set_err(err, cap, "已经是最早的版本，没有可以回退的"); store_reject(s, err); return false; }
        if (n > s->count - 1) {
            set_err(err, cap, "最多只能回退 %d 步，收到 %d", s->count - 1, n);
            store_reject(s, err);
            return false;
        }
        s->count = (uint8_t)(s->count - n);
        s->serial++;
        s->last_error[0] = '\0';
        ui_theme_set_active(ui_theme_current(s));
        return true;
    }
    if (strcmp(cmd, "reset") == 0) {
        static EXT_RAM_BSS_ATTR ui_theme_t def;
        ui_theme_default(&def);
        store_push(s, &def);
        return true;
    }
    if (strncmp(cmd, "preset:", 7) == 0) {
        static EXT_RAM_BSS_ATTR ui_theme_t p;
        if (!ui_theme_preset(cmd + 7, &p)) {
            set_err(err, cap, "没有叫 %s 的预设（可用 tech/cute/minimal/retro）", cmd + 7);
            store_reject(s, err);
            return false;
        }
        const ui_theme_t* cur = ui_theme_current(s);
        p.has_sprite = cur->has_sprite;
        memcpy(p.sprite, cur->sprite, sizeof(p.sprite));
        if (!ui_theme_validate(&p, err, cap)) { store_reject(s, err); return false; }
        store_push(s, &p);
        return true;
    }
    set_err(err, cap, "不认识的界面命令 \"%s\"（可用 revert / revert:N / reset / preset:名字）", cmd);
    store_reject(s, err);
    return false;
}

bool ui_theme_apply_ui_field(ui_theme_store_t* s, const char* field, char* err, size_t cap) {
    if (!field) return false;
    while (*field == ' ' || *field == '\t' || *field == '\n' || *field == '\r') field++;
    if (*field == '{') return ui_theme_apply_patch(s, field, strlen(field), err, cap);
    return ui_theme_command(s, field, err, cap);
}

/* ── 主题 → JSON（手写，避免动态分配；只有 name 需要转义）─────────────── */
typedef struct { char* p; size_t cap; size_t n; bool ok; } jw_t;

static void jw_raw(jw_t* w, const char* s) {
    const size_t k = strlen(s);
    if (!w->ok || w->n + k + 1 > w->cap) { w->ok = false; return; }
    memcpy(w->p + w->n, s, k);
    w->n += k;
    w->p[w->n] = '\0';
}

static void jw_fmt(jw_t* w, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
static void jw_fmt(jw_t* w, const char* fmt, ...) {
    char tmp[96];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    jw_raw(w, tmp);
}

static void jw_str(jw_t* w, const char* s) {
    jw_raw(w, "\"");
    for (const char* c = s; *c; c++) {
        char tmp[8];
        if (*c == '"' || *c == '\\') { tmp[0] = '\\'; tmp[1] = *c; tmp[2] = '\0'; }
        else if ((unsigned char)*c < 0x20) snprintf(tmp, sizeof(tmp), "\\u%04x", (unsigned)(unsigned char)*c);
        else { tmp[0] = *c; tmp[1] = '\0'; }
        jw_raw(w, tmp);
    }
    jw_raw(w, "\"");
}

static void theme_write(jw_t* w, const ui_theme_t* t) {
    jw_raw(w, "{\"name\":");
    jw_str(w, t->name);
    jw_raw(w, ",\"preset\":");
    jw_str(w, t->preset[0] ? t->preset : "tech");
    for (size_t i = 0; i < sizeof(kColorKeys) / sizeof(kColorKeys[0]); i++) {
        const uint32_t c = *(const uint32_t*)((const uint8_t*)t + kColorKeys[i].off);
        jw_fmt(w, ",\"%s\":\"#%06X\"", kColorKeys[i].key, (unsigned)c);
    }
    jw_fmt(w, ",\"shape\":\"%s\",\"corner\":%u,\"border\":%u",
           kShapeNames[t->shape % UI_SHAPE__COUNT], t->corner, t->border);
    jw_fmt(w, ",\"pattern\":\"%s\",\"pattern_gap\":%u,\"font\":%u,\"hud\":%s",
           kPatternNames[t->pattern % UI_PAT__COUNT], t->pattern_gap, t->font_px,
           t->hud ? "true" : "false");
    jw_fmt(w, ",\"stage_h\":%u,\"bubble\":\"%s\",\"skill_bar\":%s,\"hint\":%s,\"chat\":\"%s\"",
           t->stage_h, t->bubble_top ? "top" : "bottom", t->skill_bar ? "true" : "false",
           t->hint ? "true" : "false", t->chat_split ? "split" : "full");
    jw_fmt(w, ",\"pet_scale\":%u,\"pet_accessory\":\"%s\"", t->pet_scale,
           kAccNames[t->pet_accessory % PET_ACC__COUNT]);
    if (t->has_sprite) {
        jw_raw(w, ",\"sprite\":[");
        for (int r = 0; r < UI_THEME_SPRITE_H; r++) {
            char line[UI_THEME_SPRITE_W + 4];
            line[0] = '"';
            memcpy(line + 1, t->sprite + r * UI_THEME_SPRITE_W, UI_THEME_SPRITE_W);
            line[UI_THEME_SPRITE_W + 1] = '"';
            line[UI_THEME_SPRITE_W + 2] = (r + 1 < UI_THEME_SPRITE_H) ? ',' : '\0';
            line[UI_THEME_SPRITE_W + 3] = '\0';
            jw_raw(w, line);
        }
        jw_raw(w, "]");
    } else {
        jw_raw(w, ",\"sprite\":\"default\"");
    }
    jw_raw(w, "}");
}

size_t ui_theme_to_json(const ui_theme_t* t, char* out, size_t cap) {
    if (!t || !out || cap == 0) return 0;
    jw_t w = {out, cap, 0, true};
    out[0] = '\0';
    theme_write(&w, t);
    if (!w.ok) { out[0] = '\0'; return 0; }
    return w.n;
}

size_t ui_theme_store_to_json(const ui_theme_store_t* s, char* out, size_t cap) {
    if (!s || !out || cap == 0) return 0;
    jw_t w = {out, cap, 0, true};
    out[0] = '\0';
    jw_fmt(&w, "{\"serial\":%u,\"versions\":[", (unsigned)s->serial);
    for (uint8_t i = 0; i < s->count; i++) {
        if (i) jw_raw(&w, ",");
        theme_write(&w, &s->versions[i]);
    }
    jw_raw(&w, "]}");
    if (!w.ok) { out[0] = '\0'; return 0; }
    return w.n;
}

bool ui_theme_store_from_json(ui_theme_store_t* s, const char* json, size_t len) {
    if (!s || !json || len == 0) return false;
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    JsonArrayConst arr = doc["versions"].as<JsonArrayConst>();
    if (arr.isNull()) return false;

    /* 整个历史约 3 KB，放堆上：真机主任务栈只有 3.5 KB */
    ui_theme_store_t* fresh = (ui_theme_store_t*)calloc(1, sizeof(ui_theme_store_t));
    if (!fresh) return false;
    for (JsonVariantConst v : arr) {
        if (!v.is<JsonObjectConst>()) continue;
        ui_theme_t t;
        ui_theme_default(&t);
        char err[UI_THEME_ERR_MAX];
        if (!apply_fields(v.as<JsonObjectConst>(), &t, err, sizeof(err))) continue;
        if (!ui_theme_validate(&t, err, sizeof(err))) continue;
        if (fresh->count >= UI_THEME_HISTORY) {
            memmove(&fresh->versions[0], &fresh->versions[1], sizeof(ui_theme_t) * (UI_THEME_HISTORY - 1));
            fresh->count = UI_THEME_HISTORY - 1;
        }
        fresh->versions[fresh->count++] = t;
    }
    if (fresh->count == 0) { free(fresh); return false; }
    fresh->serial = doc["serial"] | 0u;
    *s = *fresh;
    free(fresh);
    ui_theme_set_active(ui_theme_current(s));
    return true;
}

size_t ui_theme_summary(const ui_theme_store_t* s, char* out, size_t cap) {
    if (!out || cap == 0) return 0;
    const ui_theme_t* t = ui_theme_current(s);
    int n = snprintf(out, cap,
                     "[界面] 当前主题「%s」(基于 %s)，可回退 %u 步：shape=%s corner=%u border=%u "
                     "pattern=%s font=%u accent=#%06X bg=#%06X panel=#%06X text=#%06X；"
                     "布局 stage_h=%u bubble=%s skill_bar=%s hint=%s chat=%s；"
                     "像素猫 body=#%06X outline=#%06X accessory=%s scale=%u%s。",
                     t->name, t->preset[0] ? t->preset : "tech",
                     (unsigned)(s && s->count > 0 ? s->count - 1 : 0),
                     kShapeNames[t->shape % UI_SHAPE__COUNT], t->corner, t->border,
                     kPatternNames[t->pattern % UI_PAT__COUNT], t->font_px,
                     (unsigned)t->accent, (unsigned)t->bg, (unsigned)t->panel, (unsigned)t->text,
                     t->stage_h, t->bubble_top ? "top" : "bottom", t->skill_bar ? "on" : "off",
                     t->hint ? "on" : "off", t->chat_split ? "split" : "full",
                     (unsigned)t->pet_body, (unsigned)t->pet_outline,
                     kAccNames[t->pet_accessory % PET_ACC__COUNT], t->pet_scale,
                     t->has_sprite ? " 造型=自定义" : "");
    if (n < 0) { out[0] = '\0'; return 0; }
    size_t used = (size_t)n < cap ? (size_t)n : cap - 1;
    if (s && s->last_error[0] && used + 8 < cap) {
        int m = snprintf(out + used, cap - used, "上一次界面修改被拒绝，原因：%s。", s->last_error);
        if (m > 0) used += ((size_t)m < cap - used) ? (size_t)m : cap - used - 1;
    }
    return cpet_utf8_sanitize_inplace(out, true);
}

/* ── 当前生效主题 ─────────────────────────────────────────────────────── */
void ui_theme_set_active(const ui_theme_t* t) {
    if (!t) return;
    s_active = *t;
    s_active_set = true;
}

const ui_theme_t* ui_theme_active(void) {
    if (!s_active_set) {
        ui_theme_default(&s_active);
        s_active_set = true;
    }
    return &s_active;
}

/* ── 绘制原语 ─────────────────────────────────────────────────────────── */
static int inset_for(uint8_t shape, int corner, int j, int w, int h) {
    int c = (shape == UI_SHAPE_SQUARE) ? 0 : corner;
    const int lim = (w < h ? w : h) / 2;
    if (c > lim) c = lim;
    if (c <= 0) return 0;
    int k;
    if (j < c) k = j;
    else if (j >= h - c) k = h - 1 - j;
    else return 0;
    if (shape == UI_SHAPE_CUT) return c - k;
    const float d = (float)c - (float)k - 0.5f;
    const float in = (float)c - sqrtf((float)(c * c) - d * d);
    return (int)(in + 0.5f);
}

int ui_theme_row_inset(const ui_theme_t* t, int j, int w, int h) {
    if (!t) return 0;
    return inset_for(t->shape, t->corner, j, w, h);
}

void ui_theme_panel(ui_render_t* r, const ui_theme_t* t, int x, int y, int w, int h,
                    uint32_t fill, uint32_t edge) {
    if (!r || !t || w <= 0 || h <= 0) return;
    const uint16_t f = ui_theme_565(fill);
    const uint16_t e = ui_theme_565(edge == UI_THEME_EDGE_DEFAULT ? t->edge : edge);
    int b = t->border;
    if (b * 2 >= (w < h ? w : h)) b = 0;
    for (int j = 0; j < h; j++) {
        const int in = inset_for(t->shape, t->corner, j, w, h);
        ui_render_fill_rect(r, x + in, y + j, w - 2 * in, 1, b ? e : f);
    }
    if (b) {
        const int iw = w - 2 * b, ih = h - 2 * b;
        int ic = (int)t->corner - (t->shape == UI_SHAPE_CUT ? (b + 1) / 2 : b);
        if (ic < 0) ic = 0;
        for (int j = 0; j < ih; j++) {
            const int in = inset_for(t->shape, ic, j, iw, ih);
            ui_render_fill_rect(r, x + b + in, y + b + j, iw - 2 * in, 1, f);
        }
    }
}

static const uint8_t kHeart[6] = {0x36, 0x7F, 0x7F, 0x3E, 0x1C, 0x08}; /* 7 位宽 */

static uint32_t cell_hash(int cx, int cy) {
    uint32_t h = (uint32_t)(cx * 73856093) ^ (uint32_t)(cy * 19349663);
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

static int floor_div(int a, int b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); }

void ui_theme_pattern(ui_render_t* r, const ui_theme_t* t, int x, int y, int w, int h,
                      uint32_t phase) {
    if (!r || !t || w <= 0 || h <= 0 || t->pattern == UI_PAT_NONE) return;
    const uint16_t pc = ui_theme_565(t->pattern_color);
    const int g = t->pattern_gap;
    const int x1 = x + w, y1 = y + h;
    /* 网格与屏幕绝对坐标对齐，不同面板之间的图案能连起来 */
    const int gx0 = floor_div(x, g) * g;
    const int gy0 = floor_div(y, g) * g;

    switch (t->pattern) {
        case UI_PAT_GRID:
            for (int gx = gx0; gx < x1; gx += g) if (gx >= x) ui_render_fill_rect(r, gx, y, 1, h, pc);
            for (int gy = gy0; gy < y1; gy += g) if (gy >= y) ui_render_fill_rect(r, x, gy, w, 1, pc);
            break;
        case UI_PAT_SCAN: {
            for (int gy = gy0; gy < y1; gy += (g / 2 > 2 ? g / 2 : 2)) {
                if (gy >= y) ui_render_fill_rect(r, x, gy, w, 1, pc);
            }
            const int band = y + (int)((phase / 24u) % (uint32_t)h);
            const uint16_t bc = ui_theme_565(ui_theme_mix(t->pattern_color, t->accent, 70));
            ui_render_fill_rect(r, x, band, w, 2, bc);
            break;
        }
        case UI_PAT_DOTS:
            for (int gy = gy0 + g / 2; gy < y1; gy += g)
                for (int gx = gx0 + g / 2; gx < x1; gx += g)
                    if (gx >= x && gy >= y) ui_render_fill_rect(r, gx, gy, 2, 2, pc);
            break;
        case UI_PAT_HEARTS:
            for (int gy = gy0; gy < y1; gy += g) {
                const int row = floor_div(gy, g);
                const int off = (row & 1) ? g / 2 : 0;
                for (int gx = gx0 - g + off; gx < x1; gx += g) {
                    for (int j = 0; j < 6; j++)
                        for (int i = 0; i < 7; i++)
                            if ((kHeart[j] >> (6 - i)) & 1) {
                                const int px = gx + i, py = gy + j;
                                if (px >= x && px < x1 && py >= y && py < y1) ui_render_pixel(r, px, py, pc);
                            }
                }
            }
            break;
        case UI_PAT_STARS:
            for (int gy = gy0; gy < y1; gy += g)
                for (int gx = gx0; gx < x1; gx += g) {
                    const uint32_t hsh = cell_hash(floor_div(gx, g), floor_div(gy, g));
                    const int sx = gx + (int)(hsh % (uint32_t)(g - 4)) + 2;
                    const int sy = gy + (int)((hsh >> 8) % (uint32_t)(g - 4)) + 2;
                    const bool big = ((hsh >> 16) + phase / 600u) % 5u == 0;
                    const int arm = big ? 2 : 1;
                    if (sx < x || sx >= x1 || sy < y || sy >= y1) continue;
                    ui_render_fill_rect(r, sx - arm, sy, 2 * arm + 1, 1, pc);
                    ui_render_fill_rect(r, sx, sy - arm, 1, 2 * arm + 1, pc);
                }
            break;
        case UI_PAT_CIRCUIT:
            for (int gy = gy0; gy < y1; gy += g)
                for (int gx = gx0; gx < x1; gx += g) {
                    const uint32_t hsh = cell_hash(floor_div(gx, g), floor_div(gy, g));
                    const int ox = gx + g / 2, oy = gy + g / 2;
                    if (hsh & 1) {
                        const int x2 = ox + g;
                        const int lx = ox < x ? x : ox, rx = x2 > x1 ? x1 : x2;
                        if (oy >= y && oy < y1 && rx > lx) ui_render_fill_rect(r, lx, oy, rx - lx, 1, pc);
                    }
                    if (hsh & 2) {
                        const int y2 = oy + g;
                        const int ty = oy < y ? y : oy, by = y2 > y1 ? y1 : y2;
                        if (ox >= x && ox < x1 && by > ty) ui_render_fill_rect(r, ox, ty, 1, by - ty, pc);
                    }
                    if ((hsh & 12) == 12 && ox - 1 >= x && ox + 2 <= x1 && oy - 1 >= y && oy + 2 <= y1) {
                        ui_render_fill_rect(r, ox - 1, oy - 1, 3, 3, pc);
                    }
                }
            break;
        case UI_PAT_STRIPES:
            for (int yy = y; yy < y1; yy++) {
                int start = x + ((((-(x + yy)) % g) + g) % g);
                for (int xx = start; xx < x1; xx += g) {
                    ui_render_fill_rect(r, xx, yy, (xx + 2 <= x1) ? 2 : 1, 1, pc);
                }
            }
            break;
        default:
            break;
    }
}

void ui_theme_hud_corners(ui_render_t* r, const ui_theme_t* t, int x, int y, int w, int h,
                          uint32_t color) {
    if (!r || !t || !t->hud || w < 16 || h < 16) return;
    const uint16_t c = ui_theme_565(color);
    int L = 10;
    if (L > w / 4) L = w / 4;
    if (L > h / 4) L = h / 4;
    const int th = 2;
    const int ax = x - 3, ay = y - 3, aw = w + 6, ah = h + 6;
    ui_render_fill_rect(r, ax, ay, L, th, c);
    ui_render_fill_rect(r, ax, ay, th, L, c);
    ui_render_fill_rect(r, ax + aw - L, ay, L, th, c);
    ui_render_fill_rect(r, ax + aw - th, ay, th, L, c);
    ui_render_fill_rect(r, ax, ay + ah - th, L, th, c);
    ui_render_fill_rect(r, ax, ay + ah - L, th, L, c);
    ui_render_fill_rect(r, ax + aw - L, ay + ah - th, L, th, c);
    ui_render_fill_rect(r, ax + aw - th, ay + ah - L, th, L, c);
}

/* 像素猫模块要读默认造型 */
extern "C" const char* ui_theme_default_sprite_row(int row) {
    if (row < 0 || row >= UI_THEME_SPRITE_H) return nullptr;
    return kDefaultSprite[row];
}
