#ifndef CPET_UI_THEME_H
#define CPET_UI_THEME_H

/**
 * @file ui_theme.h
 * @brief 界面主题层：所有页面的颜色、形状、图案、字号、布局和像素猫外观都从这里读。
 *
 * 为什么要有这一层：
 *   v0.20.0 之前 ui_pages.cpp 的颜色是 11 个写死的 #define，猫没有办法改界面。
 *   现在页面只读 `ui_theme_active()`，猫通过对话信封里的 `ui` 字段提交局部修改，
 *   本模块负责校验、提交、记录历史和回退。
 *
 * 修改规则（全部在提交前检查，不合格整体拒绝并给出原因，不会悄悄夹到某个值）：
 *   · 只认 UI_THEME_SCHEMA_TEXT 里列出的键，未知键拒绝（避免猫以为改了、其实没生效）；
 *   · 数值有范围；颜色只接受 #RRGGBB / #RGB；
 *   · 可读性底线：正文与背景、面板、两种气泡的对比度 >= 4.5:1，
 *     次要文字与背景 >= 3:1，强调色与背景 >= 3:1，有图案时正文与图案色 >= 3:1，
 *     像素猫的身体或描边与背景 >= 3:1（否则猫"消失"在背景里）；
 *   · 布局必须放得下（桌面活动区 + 气泡 + 技能条 + 提示行不超出屏幕）。
 *
 * 历史：最多保留 UI_THEME_HISTORY 个版本。回退 = 弹出最新版本；
 *       恢复出厂 = 把默认科技风作为新版本压入（所以恢复出厂本身也能回退）。
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui_render.h"
#include "ui_theme_schema.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UI_THEME_HISTORY   8
#define UI_THEME_NAME_MAX  24
#define UI_THEME_ERR_MAX   160
#define UI_THEME_SPRITE_W  16
#define UI_THEME_SPRITE_H  16

/** 状态栏高 32 px，正文从 38 px 开始（与 ui_pages.h 的 UI_STATUS_BAR_H 对齐）。 */
#define UI_THEME_TOP       38
#define UI_THEME_HINT_Y    466
#define UI_THEME_BUBBLE_H  104
#define UI_THEME_SKILL_H   40
#define UI_THEME_GAP       8

typedef enum { UI_SHAPE_CUT = 0, UI_SHAPE_ROUND = 1, UI_SHAPE_SQUARE = 2, UI_SHAPE__COUNT } ui_shape_t;

typedef enum {
    UI_PAT_NONE = 0, UI_PAT_GRID, UI_PAT_SCAN, UI_PAT_DOTS, UI_PAT_HEARTS,
    UI_PAT_STARS, UI_PAT_CIRCUIT, UI_PAT_STRIPES, UI_PAT__COUNT
} ui_pattern_t;

typedef enum {
    PET_ACC_NONE = 0, PET_ACC_VISOR, PET_ACC_ANTENNA, PET_ACC_BOW,
    PET_ACC_HEADPHONES, PET_ACC_SCARF, PET_ACC__COUNT
} pet_accessory_t;

/** 颜色一律存 0xRRGGBB（算对比度需要 8 位精度），画的时候再转 RGB565。 */
typedef struct {
    char     name[UI_THEME_NAME_MAX];
    char     preset[12];        /* 最近一次基于的预设名 */
    uint32_t bg, panel, edge, accent, accent2, text, text_dim;
    uint32_t bubble_user, bubble_cat, ok, warn, bad, pattern_color;
    uint8_t  shape;             /* ui_shape_t */
    uint8_t  corner;            /* 切角/圆角半径 0..16 px */
    uint8_t  border;            /* 描边 0..3 px */
    uint8_t  pattern;           /* ui_pattern_t */
    uint8_t  pattern_gap;       /* 图案间距 8..48 px */
    uint8_t  font_px;           /* 桌面气泡与对话页正文字号 16 或 24 */
    uint8_t  hud;               /* 是否画 HUD 角标 */
    /* 布局 */
    uint16_t stage_h;           /* 桌面像素猫活动区高度 140..320 px */
    uint8_t  bubble_top;        /* 1 = 气泡在活动区上方，0 = 下方 */
    uint8_t  skill_bar;         /* 桌面是否显示技能条 */
    uint8_t  hint;              /* 是否显示底部按键提示 */
    uint8_t  chat_split;        /* 1 = 对话左右分列（像聊天软件），0 = 通栏 */
    /* 像素猫 */
    uint32_t pet_body, pet_outline, pet_light, pet_eye, pet_nose, pet_acc;
    uint8_t  pet_scale;         /* 像素放大倍数 3..6（16x16 精灵） */
    uint8_t  pet_accessory;     /* pet_accessory_t */
    uint8_t  has_sprite;        /* 1 = 使用猫自己画的造型 */
    char     sprite[UI_THEME_SPRITE_W * UI_THEME_SPRITE_H]; /* 调色板字符，见 SCHEMA */
} ui_theme_t;

typedef struct {
    ui_theme_t versions[UI_THEME_HISTORY];   /* [0] 最旧，[count-1] 当前 */
    uint8_t    count;
    uint32_t   serial;                       /* 每次成功提交 +1 */
    char       last_error[UI_THEME_ERR_MAX]; /* 最近一次被拒绝的原因（成功提交后清空） */
} ui_theme_store_t;

/** 桌面布局（由主题算出，渲染与校验共用这一份，避免"画在这里、算在那里"）。 */
typedef struct {
    int stage_y, stage_h;
    int bubble_y, bubble_h;
    int skill_y, skill_h;      /* skill_h = 0 表示不显示 */
    int hint_y;                /* -1 表示不显示 */
} ui_desk_layout_t;

/* ── 预设与存储 ─────────────────────────────────────────────────────────── */
/** 默认科技风（出厂）。 */
void ui_theme_default(ui_theme_t* t);
/** 预设名：tech / cute / minimal / retro。未知名返回 false 且不改 out。 */
bool ui_theme_preset(const char* name, ui_theme_t* out);
/** 预设名列表（以 NULL 结尾）。 */
const char* const* ui_theme_preset_names(void);
void ui_theme_store_init(ui_theme_store_t* s);
const ui_theme_t* ui_theme_current(const ui_theme_store_t* s);

/** 算桌面布局。放不下返回 false（out 仍填一份夹紧后的结果供兜底渲染）。 */
bool ui_theme_desk_layout(const ui_theme_t* t, ui_desk_layout_t* out);

/** 校验一份完整主题（对比度、范围、布局）。合格返回 true；不合格把原因写进 err。 */
bool ui_theme_validate(const ui_theme_t* t, char* err, size_t cap);

/**
 * @brief 应用一段局部修改 JSON（对象）。全部检查通过才提交为新版本，并同步为当前生效主题。
 * 支持键见 UI_THEME_SCHEMA_TEXT。"preset" 先套预设，再叠加其它键。
 */
bool ui_theme_apply_patch(ui_theme_store_t* s, const char* json, size_t len,
                          char* err, size_t cap);

/** 命令：revert / revert:N / reset / preset:NAME。成功后同步为当前生效主题。 */
bool ui_theme_command(ui_theme_store_t* s, const char* cmd, char* err, size_t cap);

/** 对话信封 `ui` 字段的统一入口：以 '{' 开头当修改对象，否则当命令。 */
bool ui_theme_apply_ui_field(ui_theme_store_t* s, const char* field, char* err, size_t cap);

/** 单个主题的 JSON（所有键，颜色为 "#RRGGBB"）。返回写入字节数，放不下返回 0。 */
size_t ui_theme_to_json(const ui_theme_t* t, char* out, size_t cap);
/** 整个历史的 JSON：{"serial":N,"versions":[...]}（用于 /ailib/ui/theme.json 持久化）。 */
size_t ui_theme_store_to_json(const ui_theme_store_t* s, char* out, size_t cap);
/** 从持久化 JSON 恢复。每个版本都重新校验，坏的跳过；全部无效时返回 false 并保持默认。 */
bool ui_theme_store_from_json(ui_theme_store_t* s, const char* json, size_t len);

/** 给猫看的一行摘要（注入每轮对话上下文）。含上次被拒原因。 */
size_t ui_theme_summary(const ui_theme_store_t* s, char* out, size_t cap);

/* ── 当前生效主题（页面、键盘、像素猫都读它） ─────────────────────────────── */
void ui_theme_set_active(const ui_theme_t* t);
/** 从未设置时返回内置默认科技风，永不为空。 */
const ui_theme_t* ui_theme_active(void);

/* ── 颜色工具 ────────────────────────────────────────────────────────────── */
uint16_t ui_theme_565(uint32_t rgb);
/** a 与 b 按 t/255 混合（t=0 得 a）。 */
uint32_t ui_theme_mix(uint32_t a, uint32_t b, uint8_t t);
/** WCAG 2.x 对比度（1..21）。 */
float ui_theme_contrast(uint32_t a, uint32_t b);

/* ── 绘制原语（所有形状都经过这里，换 shape 就全局换风格） ─────────────────── */
#define UI_THEME_EDGE_DEFAULT 0xFFFFFFFFu
/** 面板：按 shape/corner/border 画填充与描边。edge 传 UI_THEME_EDGE_DEFAULT 表示用主题 edge 色。 */
void ui_theme_panel(ui_render_t* r, const ui_theme_t* t, int x, int y, int w, int h,
                    uint32_t fill, uint32_t edge);
/** 在矩形内铺背景图案。调用方应先铺图案再画面板。phase 用于缓慢移动的扫描带。 */
void ui_theme_pattern(ui_render_t* r, const ui_theme_t* t, int x, int y, int w, int h,
                      uint32_t phase);
/** HUD 四角 L 形角标（hud=0 时不画）。 */
void ui_theme_hud_corners(ui_render_t* r, const ui_theme_t* t, int x, int y, int w, int h,
                          uint32_t color);
/** 面板第 j 行（0 起，高 h、宽 w）左右各内缩多少像素。 */
int ui_theme_row_inset(const ui_theme_t* t, int j, int w, int h);

/** 内置像素猫造型的第 row 行（16 个调色板字符，无结尾符要求）；越界返回 NULL。 */
const char* ui_theme_default_sprite_row(int row);

/* 可改项说明 UI_THEME_SCHEMA_TEXT 见 ui_theme_schema.h（零依赖，供提示词头文件引用）。 */

#ifdef __cplusplus
}
#endif

#endif /* CPET_UI_THEME_H */
