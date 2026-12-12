/**
 * @file ui_theme_ds.h
 * @brief Cyber-Cute OLED Design System (LVGL 8.4 · CyberPet OS 2.0)
 */
#ifndef UI_THEME_DS_H
#define UI_THEME_DS_H

#ifdef __cplusplus
extern "C" {
#endif

#include "lvgl.h"
#include "ui_lvgl_model.h"
#include "pinyin_engine.h"
#include "fonts/cpet_fonts.h"
#include "fonts/cpet_icons.h"

/* ── Cyber-Cute OLED 调色板 ── */
#define CPET_COL_PURE_BLACK   0x000000
#define CPET_COL_BG           0x080B12
#define CPET_COL_CARD         0x131A26
#define CPET_COL_GLASS        0x111827
#define CPET_COL_BORDER       0x24344D
#define CPET_COL_ELEVATED     0x1B2638
#define CPET_COL_ELEVATED_PRS 0x26354D

#define CPET_COL_CYAN         0x38BDF8
#define CPET_COL_CYAN_DARK    0x0E3A53
#define CPET_COL_PURPLE       0xA78BFA
#define CPET_COL_MINT         0x34D399
#define CPET_COL_AMBER        0xFBBF24
#define CPET_COL_CORAL        0xFB7185

#define CPET_COL_TEXT_PRIMARY 0xF8FAFC
#define CPET_COL_TEXT_SECOND  0x94A3B8
#define CPET_COL_TEXT_MUTED   0x64748B

/* ── R=112px 物理大圆角安全区与统一尺度 ── */
#define CPET_PAD_X            22
#define CPET_CARD_W           (CPET_SCREEN_W - CPET_PAD_X * 2) /* 366px */
#define CPET_TOPBAR_X         64  /* R=112px 顶部安全区 y=16..46 必须缩进至 x=64..346 */
#define CPET_TOPBAR_W         282 /* 346 - 64 = 282px */
#define CPET_TOPBAR_Y         16
#define CPET_TOPBAR_H         30
#define CPET_TOPBAR_PAD_X     64
#define CPET_BOTTOM_DOTS_H    44
#define CPET_PAGE_TOP_Y       52
#define CPET_PAGE_BODY_H      (CPET_SCREEN_H - CPET_PAGE_TOP_Y - 12) /* 438px */

#define CPET_RADIUS_CARD      20
#define CPET_RADIUS_BTN       16
#define CPET_RADIUS_PILL      999

/* ── 全局字体别名 ── */
#define CPET_FONT_16          (&cpet_font_cn_16)
#define CPET_FONT_20          (&cpet_font_cn_20)
#define CPET_FONT_26          (&cpet_font_cn_26)
#define CPET_FONT_NUM_28      (&lv_font_montserrat_28)
#define CPET_FONT_NUM_48      (&lv_font_montserrat_48)

/* ── 通用样式集合 ── */
typedef struct {
    lv_style_t screen;
    lv_style_t card;
    lv_style_t card_elevated;
    lv_style_t pill;
    lv_style_t btn_primary;
    lv_style_t btn_secondary;
    lv_style_t btn_danger;
    lv_style_t title_26;
    lv_style_t body_20;
    lv_style_t caption_16;
    bool       initialized;
} cpet_ds_styles_t;

extern cpet_ds_styles_t g_cpet_ds;

/** 初始化 Design System 全局样式（幂等） */
void cpet_ds_init(void);

/** 清除对象默认滚动条与冗余内边距，设为纯透明容器 */
void cpet_ds_make_container(lv_obj_t *obj);

/** 创建标准一级圆角卡片 (#131A26, R=20, 1px #24344D 描边) */
lv_obj_t *cpet_ds_create_card(lv_obj_t *parent, lv_coord_t w, lv_coord_t h);

/** 创建半透明磨砂玻璃卡片（用于桌面壁纸前景/浮层菜单） */
lv_obj_t *cpet_ds_create_glass_card(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, lv_opa_t bg_opa);

/** 创建胶囊状态标签 */
lv_obj_t *cpet_ds_create_pill(lv_obj_t *parent, const char *text,
                              uint32_t fg_hex, uint32_t bg_hex, lv_opa_t bg_opa);

/** 更新胶囊文字与前景色 */
void cpet_ds_update_pill(lv_obj_t *pill, const char *text, uint32_t fg_hex);

/** 创建大按钮，并返回内部 label 指针（可选） */
lv_obj_t *cpet_ds_create_button(lv_obj_t *parent, const char *text,
                                lv_coord_t w, lv_coord_t h,
                                uint32_t bg_hex, uint32_t fg_hex,
                                const lv_font_t *font, lv_obj_t **out_label);

/** 创建应用页统一顶部安全导航栏（x=64..346, y=16..46，含 ← 返回键 + 标题 + 右侧可选胶囊/按钮） */
typedef struct {
    lv_obj_t *root;
    lv_obj_t *btn_back;
    lv_obj_t *lbl_title;
    lv_obj_t *right_pill;
} cpet_app_header_t;

void cpet_ds_create_app_header(lv_obj_t *parent, const char *title,
                               const char *right_text, uint32_t right_col,
                               bool right_solid,
                               lv_event_cb_t on_back, lv_event_cb_t on_right, void *ud,
                               cpet_app_header_t *out);

/** 创建顶部双主屏分页小圆点（2 点紧凑条） */
typedef struct {
    lv_obj_t *root;
    lv_obj_t *dots[CPET_PAGE_COUNT];
    uint8_t   count;
} cpet_page_dots_t;

void cpet_ds_create_inline_dots(lv_obj_t *parent, uint8_t count, uint8_t active_idx, cpet_page_dots_t *out);
void cpet_ds_create_page_dots(lv_obj_t *parent, uint8_t count, cpet_page_dots_t *out);
void cpet_ds_update_page_dots(cpet_page_dots_t *dots, uint8_t active_idx);

/** 顶部状态栏结构（保留兼容 + 适配 OS 2.0 安全区） */
typedef struct {
    lv_obj_t *root;
    lv_obj_t *lbl_time;
    lv_obj_t *lbl_wifi;
    lv_obj_t *lbl_bt;
    lv_obj_t *lbl_bat;
    lv_obj_t *bat_fill;
} cpet_status_bar_t;

void cpet_ds_create_status_bar(lv_obj_t *parent, cpet_status_bar_t *out);
void cpet_ds_update_status_bar(cpet_status_bar_t *bar, const cpet_ui_model_t *m);

/** 底部语音(主) + 键盘(辅)安全区输入栏（x=67..343, y=426..474） */
typedef struct {
    lv_obj_t *root;
    lv_obj_t *btn_voice;
    lv_obj_t *btn_kbd;
    lv_obj_t *lbl_voice;
    lv_obj_t *icon_voice;
} cpet_voice_bar_t;

void cpet_ds_create_voice_bar(lv_obj_t *parent,
                              lv_event_cb_t on_voice,
                              lv_event_cb_t on_kbd,
                              void *ud,
                              cpet_voice_bar_t *out);

void cpet_ds_voice_bar_set_listening(cpet_voice_bar_t *bar, bool listening);

/** 共享紧凑深色拼音+英文+数字符号软键盘浮层 (y=236..502) */
typedef void (*cpet_kbd_submit_cb_t)(const char *text, void *ud);
typedef void (*cpet_kbd_toggle_cb_t)(bool visible, void *ud);

typedef struct cpet_kbd_overlay cpet_kbd_overlay_t;

typedef struct {
    cpet_kbd_overlay_t *kbd;
    int8_t idx;
} cpet_kbd_key_ctx_t;

typedef struct {
    cpet_kbd_overlay_t *kbd;
    uint8_t idx;
} cpet_kbd_cand_ctx_t;

struct cpet_kbd_overlay {
    lv_obj_t *panel;
    lv_obj_t *lbl_pinyin;
    lv_obj_t *cand_btns[4];
    lv_obj_t *cand_lbls[4];
    char      cand_words[4][PINYIN_WORD_MAX];
    uint8_t   cand_matched_chars[4];
    uint8_t   cand_count;
    lv_obj_t *alpha_btns[26];
    lv_obj_t *alpha_lbls[26];
    lv_obj_t *btn_aa;
    lv_obj_t *btn_123;
    bool      visible;
    bool      num_mode;
    bool      shift_upper;
    char      compose_buf[128];
    char      pinyin_buf[24];
    char      pinyin_seg[40];
    const char *placeholder;
    const char *quick_words[4];
    cpet_kbd_key_ctx_t  key_ctx[28];
    cpet_kbd_cand_ctx_t cand_ctx[4];
    cpet_kbd_submit_cb_t on_submit;
    cpet_kbd_toggle_cb_t on_toggle;
    void     *cb_ud;
};

void cpet_ds_create_kbd_overlay(lv_obj_t *parent,
                                const char *placeholder,
                                const char *const quick_words[4],
                                cpet_kbd_submit_cb_t on_submit,
                                cpet_kbd_toggle_cb_t on_toggle,
                                void *ud,
                                cpet_kbd_overlay_t *out);
void cpet_ds_kbd_set_visible(cpet_kbd_overlay_t *kbd, bool visible);
void cpet_ds_kbd_prepare(cpet_kbd_overlay_t *kbd, const char *placeholder, bool num_mode);
void cpet_ds_kbd_sync_external(cpet_kbd_overlay_t *kbd,
                               const char *pinyin,
                               const char candidates[4][16]);

/** 创建/更新赛博电子宠物矢量表情组件（供宠物空间与欢迎页复用） */
typedef struct {
    lv_obj_t *root;
    lv_obj_t *headphone_band;
    lv_obj_t *ear_cup_l;
    lv_obj_t *ear_cup_r;
    lv_obj_t *eye_l_glow;
    lv_obj_t *eye_r_glow;
    lv_obj_t *eye_l_pupil;
    lv_obj_t *eye_r_pupil;
    lv_obj_t *eye_l_spec1;
    lv_obj_t *eye_r_spec1;
    lv_obj_t *eye_l_spec2;
    lv_obj_t *eye_r_spec2;
    lv_obj_t *blush_l;
    lv_obj_t *blush_r;
    lv_obj_t *nose;
    lv_obj_t *mouth_l;
    lv_obj_t *mouth_r;
} cpet_pet_face_t;

void cpet_ds_create_pet_face(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, cpet_pet_face_t *out);
void cpet_ds_update_pet_face(cpet_pet_face_t *face, cpet_pet_mood_t mood, bool show_headphones);

/**
 * @brief 过滤 LVGL 字体不收录的变体选择符 (U+FE00..U+FE0F)、零宽字符 (U+200B..U+200D)
 *        与 4 字节 SMP/Emoji (>=U+10000)，避免在面板上渲染出 tofu 方块；支持原地清洗 (dst==src)。
 */
void cpet_lvgl_sanitize_utf8(char *dst, const char *src, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* UI_THEME_DS_H */
