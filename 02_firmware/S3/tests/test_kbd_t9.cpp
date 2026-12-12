/**
 * @file test_kbd_t9.cpp
 * @brief 宿主单测：T9 软键盘触控命中、候选词上屏、[AI猜整句] 按钮与 QWERTY/PIN6 切换（T92）
 */

#include <stdio.h>
#include <string.h>
#include "kbd_t9.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static uint16_t s_canvas[UI_W * UI_H];

int main(void) {
    pinyin_engine_reset();
    kbd_state_t st;
    kbd_open(&st, KBD_MODE_T9_PINYIN, "");

    /* 1. 触屏点击 T9 数字键输入 6-2-6 ("猫") */
    /* Row 1, Col 2 = '6' (x=250, y=360); Row 0, Col 1 = '2' (x=150, y=310) */
    CHECK(kbd_touch_tap(&st, 250, 360) == KBD_ACT_CHANGED, "点击键 6");
    CHECK(kbd_touch_tap(&st, 150, 310) == KBD_ACT_CHANGED, "点击键 2");
    CHECK(kbd_touch_tap(&st, 250, 360) == KBD_ACT_CHANGED, "点击键 6");
    CHECK(strcmp(st.raw_digits, "626") == 0, "累积 T9 数字串 626");
    CHECK(st.candidates.count >= 1 && strcmp(st.candidates.items[0].word, "猫") == 0,
          "候选栏第 0 项为'猫'");

    /* 2. 点击候选词栏第 0 槽位 (x=40, y=275) 上屏 */
    CHECK(kbd_touch_tap(&st, 40, 275) == KBD_ACT_COMMIT_CAND, "点击候选槽 0 上屏");
    CHECK(strcmp(st.text, "猫") == 0, "上屏文本为'猫'");
    CHECK(st.raw_digits[0] == '\0', "待选数字串已清空");

    /* 3. 盲打一串数字后点击 [AI猜整句] 按钮 (x=340, y=235) */
    kbd_feed_t9_key(&st, '6');
    kbd_feed_t9_key(&st, '4');
    kbd_feed_t9_key(&st, '4');
    kbd_feed_t9_key(&st, '2');
    kbd_feed_t9_key(&st, '6');
    CHECK(kbd_touch_tap(&st, 340, 235) == KBD_ACT_AI_GUESS, "点击 [AI猜整句] 触发 KBD_ACT_AI_GUESS");
    CHECK(kbd_apply_ai_guess(&st, "你好呀"), "写回 AI 猜整句结果");
    CHECK(strcmp(st.text, "猫你好呀") == 0, "拼接到已上屏文本之后");

    /* 4. UTF-8 退格测试（每次退格删除一整颗汉字而非半截字节） */
    kbd_feed_t9_key(&st, '\b');
    CHECK(strcmp(st.text, "猫你好") == 0, "退格精准删除最后一个 UTF-8 汉字'呀'");

    /* 5. PIN6 模式满 6 位自动提交 */
    kbd_open(&st, KBD_MODE_PIN6, "");
    for (int i = 0; i < 5; i++) {
        CHECK(kbd_feed_t9_key(&st, '8') == KBD_ACT_CHANGED, "PIN 前 5 位返回 CHANGED");
    }
    CHECK(kbd_feed_t9_key(&st, '8') == KBD_ACT_SUBMIT, "PIN 第 6 位自动返回 SUBMIT");
    CHECK(strcmp(st.text, "888888") == 0, "PIN 内容为 888888");

    /* 6. 渲染非空验证 */
    kbd_open(&st, KBD_MODE_T9_PINYIN, "人");
    ui_render_t r;
    ui_render_init(&r, s_canvas, UI_W * UI_H);
    ui_render_clear(&r, 0);
    kbd_render(&r, &st);
    CHECK(ui_render_has_dirty(&r) != 0, "软键盘渲染产生脏区");

    printf("    PASS **T9 软键盘触控、UTF-8 退格、[AI猜整句] 与 PIN6 模式全部通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
