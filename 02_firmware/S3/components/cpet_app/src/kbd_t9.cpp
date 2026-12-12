/**
 * @file kbd_t9.cpp
 * @brief 触屏软键盘控制器实现（T9 模糊拼音 + [AI猜整句] / QWERTY / PIN6）
 */

#include "kbd_t9.h"
#include "font_cjk.h"
#include "ui_theme.h"
#include <stdio.h>
#include <string.h>

/* v0.21.0：键盘颜色跟随界面主题（ui_theme_active），不再写死。
 * 底色取 bg 与 panel 之间，键帽取 panel，功能键取 bubble_user；三者的正文对比度都由主题校验保证。 */
#define KBD_BG        ui_theme_565(ui_theme_mix(ui_theme_active()->bg, ui_theme_active()->panel, 128))
#define KBD_KEY_BG    ui_theme_565(ui_theme_active()->panel)
#define KBD_ACT_BG    ui_theme_565(ui_theme_active()->bubble_user)
#define KBD_CAND_BG   ui_theme_565(ui_theme_active()->bubble_cat)
#define KBD_WHITE     ui_theme_565(ui_theme_active()->text)
#define KBD_CYAN      ui_theme_565(ui_theme_active()->accent)
#define KBD_GOLD      ui_theme_565(ui_theme_active()->accent2)

static void pop_last_utf8_char(char* s) {
    if (!s || s[0] == '\0') return;
    size_t len = strlen(s);
    while (len > 0) {
        len--;
        unsigned char c = (unsigned char)s[len];
        s[len] = '\0';
        if ((c & 0xC0u) != 0x80u) break; /* 找到 UTF-8 首字节 */
    }
}

static void append_str(char* dst, size_t cap, const char* src) {
    if (!dst || !src || cap == 0) return;
    size_t dlen = strlen(dst);
    size_t slen = strlen(src);
    if (dlen + slen + 1 > cap) return;
    memcpy(dst + dlen, src, slen + 1);
}

void kbd_open(kbd_state_t* st, kbd_mode_t mode, const char* initial_text) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->active = true;
    st->mode   = mode;
    if (initial_text && initial_text[0]) {
        snprintf(st->text, sizeof(st->text), "%s", initial_text);
    }
}

void kbd_close(kbd_state_t* st) {
    if (!st) return;
    st->active = false;
}

kbd_action_t kbd_feed_t9_key(kbd_state_t* st, char key) {
    if (!st || !st->active) return KBD_ACT_NONE;

    if (key == '\b') {
        size_t rlen = strlen(st->raw_digits);
        if (rlen > 0) {
            st->raw_digits[rlen - 1] = '\0';
            if (st->raw_digits[0]) {
                pinyin_engine_query(st->raw_digits, &st->candidates);
            } else {
                memset(&st->candidates, 0, sizeof(st->candidates));
            }
            return KBD_ACT_CHANGED;
        }
        pop_last_utf8_char(st->text);
        return KBD_ACT_CHANGED;
    }

    if (key == '\n') {
        /* 若还有未上屏的数字且有首选词，先自动把首选词上屏再提交 */
        if (st->raw_digits[0] != '\0' && st->candidates.count > 0) {
            kbd_select_candidate(st, 0);
        }
        return KBD_ACT_SUBMIT;
    }

    if (st->mode == KBD_MODE_PIN6) {
        if (key >= '0' && key <= '9' && strlen(st->text) < 6) {
            char b[2] = { key, '\0' };
            append_str(st->text, sizeof(st->text), b);
            if (strlen(st->text) == 6) return KBD_ACT_SUBMIT;
            return KBD_ACT_CHANGED;
        }
        return KBD_ACT_NONE;
    }

    if (key >= '2' && key <= '9' && st->mode == KBD_MODE_T9_PINYIN) {
        size_t rlen = strlen(st->raw_digits);
        if (rlen + 1 < sizeof(st->raw_digits)) {
            st->raw_digits[rlen]     = key;
            st->raw_digits[rlen + 1] = '\0';
            pinyin_engine_query(st->raw_digits, &st->candidates);
            return KBD_ACT_CHANGED;
        }
    }
    return KBD_ACT_NONE;
}

kbd_action_t kbd_select_candidate(kbd_state_t* st, size_t idx) {
    if (!st || !st->active || idx >= st->candidates.count) return KBD_ACT_NONE;
    char chosen[PINYIN_WORD_MAX];
    snprintf(chosen, sizeof(chosen), "%s", st->candidates.items[idx].word);
    uint8_t consumed = st->candidates.items[idx].matched_digits;

    append_str(st->text, sizeof(st->text), chosen);
    pinyin_engine_boost_word(chosen);

    size_t rlen = strlen(st->raw_digits);
    if (consumed > 0 && consumed < rlen) {
        memmove(st->raw_digits, st->raw_digits + consumed, rlen - consumed + 1);
        pinyin_engine_query(st->raw_digits, &st->candidates);
    } else {
        st->raw_digits[0] = '\0';
        pinyin_engine_predict_next(chosen, &st->candidates);
    }
    return KBD_ACT_COMMIT_CAND;
}

bool kbd_apply_ai_guess(kbd_state_t* st, const char* guessed_sentence) {
    if (!st || !guessed_sentence || guessed_sentence[0] == '\0') return false;
    append_str(st->text, sizeof(st->text), guessed_sentence);
    st->raw_digits[0] = '\0';
    memset(&st->candidates, 0, sizeof(st->candidates));
    return true;
}

kbd_action_t kbd_touch_tap(kbd_state_t* st, int tx, int ty) {
    if (!st || !st->active) return KBD_ACT_NONE;
    if (tx < 0 || tx >= UI_W || ty < 220 || ty >= UI_H) return KBD_ACT_NONE;

    /* 1. 顶部预览与 [AI猜整句] 按钮区 (y = 220..255) */
    if (ty >= 220 && ty < 256) {
        if (tx >= 296 && tx <= 404 && st->mode == KBD_MODE_T9_PINYIN && st->raw_digits[0] != '\0') {
            return KBD_ACT_AI_GUESS;
        }
        return KBD_ACT_NONE;
    }

    /* 2. 候选词栏 (y = 256..295)：4 等分槽位，每槽宽 100px */
    if (ty >= 256 && ty < 296 && st->mode == KBD_MODE_T9_PINYIN) {
        size_t slot = (size_t)(tx / 102);
        if (slot < 4 && slot < st->candidates.count) {
            return kbd_select_candidate(st, slot);
        }
        return KBD_ACT_NONE;
    }

    /* 3. 主键位区 (y = 296..501)：4 行 × 4 列（单键宽 100px，高 50px） */
    int row = (ty - 296) / 50;
    int col = (tx - 5) / 100;
    if (row < 0) row = 0;
    if (row > 3) row = 3;
    if (col < 0) col = 0;
    if (col > 3) col = 3;

    if (st->mode == KBD_MODE_T9_PINYIN || st->mode == KBD_MODE_PIN6) {
        /* 布局：
         *   Row 0: [1 标点]  [2 ABC]  [3 DEF]  [退格 \b]
         *   Row 1: [4 GHI]   [5 JKL]  [6 MNO]  [切换 EN]
         *   Row 2: [7 PQRS]  [8 TUV]  [9 WXYZ] [清空]
         *   Row 3: [收起]    [0 空格] [，。？] [发送 \n] */
        if (col == 3) {
            if (row == 0) return kbd_feed_t9_key(st, '\b');
            if (row == 1) {
                st->mode = (st->mode == KBD_MODE_T9_PINYIN) ? KBD_MODE_QWERTY : KBD_MODE_T9_PINYIN;
                return KBD_ACT_CHANGED;
            }
            if (row == 2) {
                st->raw_digits[0] = '\0';
                memset(&st->candidates, 0, sizeof(st->candidates));
                return KBD_ACT_CHANGED;
            }
            if (row == 3) return kbd_feed_t9_key(st, '\n');
        }
        if (row == 0 && col == 0) {
            if (st->mode == KBD_MODE_PIN6) return kbd_feed_t9_key(st, '1');
            append_str(st->text, sizeof(st->text), "，");
            return KBD_ACT_CHANGED;
        }
        if (row == 0 && col == 1) return kbd_feed_t9_key(st, '2');
        if (row == 0 && col == 2) return kbd_feed_t9_key(st, '3');
        if (row == 1 && col == 0) return kbd_feed_t9_key(st, '4');
        if (row == 1 && col == 1) return kbd_feed_t9_key(st, '5');
        if (row == 1 && col == 2) return kbd_feed_t9_key(st, '6');
        if (row == 2 && col == 0) return kbd_feed_t9_key(st, '7');
        if (row == 2 && col == 1) return kbd_feed_t9_key(st, '8');
        if (row == 2 && col == 2) return kbd_feed_t9_key(st, '9');
        if (row == 3 && col == 0) {
            kbd_close(st);
            return KBD_ACT_CANCEL;
        }
        if (row == 3 && col == 1) {
            if (st->mode == KBD_MODE_PIN6) return kbd_feed_t9_key(st, '0');
            if (st->raw_digits[0] != '\0' && st->candidates.count > 0) {
                return kbd_select_candidate(st, 0);
            }
            append_str(st->text, sizeof(st->text), " ");
            return KBD_ACT_CHANGED;
        }
        if (row == 3 && col == 2) {
            append_str(st->text, sizeof(st->text), "。");
            return KBD_ACT_CHANGED;
        }
    } else if (st->mode == KBD_MODE_QWERTY) {
        /* QWERTY 4 行 × 10 列紧凑布局（每键宽 40px，高 50px，专供密码与 API Key 输入） */
        int qcol = (tx - 5) / 40;
        if (qcol < 0) qcol = 0;
        if (qcol > 9) qcol = 9;
        static const char* kRowsLower[3] = { "qwertyuiop", "asdfghjkl-", "zxcvbnm_." };
        static const char* kRowsUpper[3] = { "QWERTYUIOP", "ASDFGHJKL-", "ZXCVBNM_." };
        static const char* kRowsSym[3]   = { "1234567890", "!@#$%^&*()", "-_=+[]{}/:" };
        if (row < 3) {
            if (row == 2 && qcol == 9) {
                return kbd_feed_t9_key(st, '\b');
            }
            const char* tbl = st->qwerty_sym ? kRowsSym[row] :
                              (st->qwerty_upper ? kRowsUpper[row] : kRowsLower[row]);
            if (qcol < (int)strlen(tbl)) {
                char ch[2] = { tbl[qcol], '\0' };
                append_str(st->text, sizeof(st->text), ch);
                return KBD_ACT_CHANGED;
            }
        } else {
            /* Row 3: [Shift] [?123] [中/T9] [   Space   ] [确认] */
            if (qcol <= 1) { st->qwerty_upper = !st->qwerty_upper; return KBD_ACT_CHANGED; }
            if (qcol <= 3) { st->qwerty_sym   = !st->qwerty_sym;   return KBD_ACT_CHANGED; }
            if (qcol <= 5) { st->mode = KBD_MODE_T9_PINYIN;        return KBD_ACT_CHANGED; }
            if (qcol <= 7) { append_str(st->text, sizeof(st->text), " "); return KBD_ACT_CHANGED; }
            return KBD_ACT_SUBMIT;
        }
    }
    return KBD_ACT_NONE;
}

void kbd_render(ui_render_t* r, const kbd_state_t* st) {
    if (!r || !st || !st->active) return;

    ui_render_fill_rect(r, 0, 220, UI_W, UI_H - 220, KBD_BG);

    /* 1. 顶部输入预览与 [AI猜整句] 按钮 */
    ui_render_fill_rect(r, 6, 222, 286, 32, KBD_CAND_BG);
    char preview[224];
    if (st->raw_digits[0]) {
        snprintf(preview, sizeof(preview), "%s [%s]", st->text, st->raw_digits);
    } else {
        snprintf(preview, sizeof(preview), "%s_", st->text);
    }
    font_cjk_draw_text(r, 12, 230, preview, KBD_WHITE, KBD_CAND_BG, 16);

    ui_render_fill_rect(r, 296, 222, 108, 32, KBD_ACT_BG);
    font_cjk_draw_text(r, 304, 230, "[AI猜整句]", KBD_GOLD, KBD_ACT_BG, 16);

    /* 2. 候选词栏 */
    ui_render_fill_rect(r, 6, 256, UI_W - 12, 36, KBD_CAND_BG);
    for (size_t i = 0; i < 4 && i < st->candidates.count; i++) {
        int cx = 12 + (int)i * 100;
        font_cjk_draw_text(r, cx, 266, st->candidates.items[i].word,
                           (i == 0) ? KBD_CYAN : KBD_WHITE, KBD_CAND_BG, 16);
    }

    /* 3. T9 键位网格 */
    static const char* kT9Labels[4][4] = {
        { "1 ，",   "2 ABC", "3 DEF",  "退格" },
        { "4 GHI",  "5 JKL", "6 MNO",  "中/英" },
        { "7 PQRS", "8 TUV", "9 WXYZ", "重输" },
        { "收起",   "0 选词","。？",   "发送" }
    };
    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 4; col++) {
            int kx = 6 + col * 100;
            int ky = 298 + row * 50;
            uint16_t bg = (col == 3) ? KBD_ACT_BG : KBD_KEY_BG;
            ui_render_fill_rect(r, kx, ky, 96, 46, bg);
            font_cjk_draw_text(r, kx + 14, ky + 15, kT9Labels[row][col], KBD_WHITE, bg, 16);
        }
    }
}
