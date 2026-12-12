#ifndef CPET_KBD_T9_H
#define CPET_KBD_T9_H

/**
 * @file kbd_t9.h
 * @brief 触屏软键盘控制器（T9 模糊拼音 + [AI猜整句] / QWERTY 密码与 API Key 键盘 / 6 位 PIN 数字键盘）
 *
 * 布局约定（410×502 屏幕下半区 `y = 220..501`）：
 *   - `y = 220..255` (36 px)：输入预览与 T9 拼音数字串 + `[AI猜整句]` 按钮 (`x = 300..404, y = 222..253`)
 *   - `y = 256..295` (40 px)：候选词条栏（最多显示 4 个高频候选词，点击直接上屏）
 *   - `y = 296..501` (206 px)：
 *       * `KBD_MODE_T9_PINYIN`：4 行 × 4 列大按钮（单键尺寸 `96×48 px`，满足人体工学 ≥48px 防误触标准）
 *       * `KBD_MODE_QWERTY`   ：4 行全键盘（支持大小写切换、数字/符号切换，专供 Wi-Fi 密码与 `sk-...` API Key 输入）
 *       * `KBD_MODE_PIN6`     ：3×4 纯数字大键盘（专供 6 位 PIN 身份加密备份与恢复）
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "pinyin_engine.h"
#include "ui_render.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KBD_TEXT_MAX       160
#define KBD_RAW_DIGITS_MAX 32

typedef enum {
    KBD_MODE_T9_PINYIN = 0,
    KBD_MODE_QWERTY    = 1,
    KBD_MODE_PIN6      = 2
} kbd_mode_t;

typedef enum {
    KBD_ACT_NONE = 0,
    KBD_ACT_CHANGED,       /* 输入缓冲或候选词发生变化 */
    KBD_ACT_COMMIT_CAND,   /* 选中了某个候选词上屏 */
    KBD_ACT_AI_GUESS,      /* 用户点击了 [AI猜整句] 按钮，请求云端解码 raw_digits */
    KBD_ACT_SUBMIT,        /* 用户点击了 [发送/确认] */
    KBD_ACT_CANCEL         /* 用户关闭/取消键盘 */
} kbd_action_t;

typedef struct {
    bool            active;
    kbd_mode_t      mode;
    bool            qwerty_upper;
    bool            qwerty_sym;
    char            text[KBD_TEXT_MAX];         /* 已上屏文本（UTF-8） */
    char            raw_digits[KBD_RAW_DIGITS_MAX]; /* T9 待选数字串 */
    pinyin_result_t candidates;                 /* 当前候选词列表 */
} kbd_state_t;

/** 初始化并打开指定模式的软键盘 */
void kbd_open(kbd_state_t* st, kbd_mode_t mode, const char* initial_text);

/** 关闭软键盘 */
void kbd_close(kbd_state_t* st);

/** 直接喂入一个 T9 数字 ('2'..'9') 或特殊动作字符 ('\b'=退格, '\n'=提交) */
kbd_action_t kbd_feed_t9_key(kbd_state_t* st, char key);

/** 选择第 `idx` (0..count-1) 个候选词上屏 */
kbd_action_t kbd_select_candidate(kbd_state_t* st, size_t idx);

/** 将“AI 猜整句”返回的完整中文结果写回输入框并清空待选数字串 */
bool kbd_apply_ai_guess(kbd_state_t* st, const char* guessed_sentence);

/** 处理触屏点击坐标 `(tx, ty)`，自动命中候选栏、`[AI猜整句]` 或键位网格 */
kbd_action_t kbd_touch_tap(kbd_state_t* st, int tx, int ty);

/** 渲染软键盘到 410×502 画布下半屏 */
void kbd_render(ui_render_t* r, const kbd_state_t* st);

#ifdef __cplusplus
}
#endif

#endif /* CPET_KBD_T9_H */
