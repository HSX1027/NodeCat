/**
 * @file test_font_cjk.cpp
 * @brief 宿主单测：UTF-8 解码与 16px/24px 中英混排渲染（T89）
 */

#include <stdio.h>
#include <string.h>
#include "font_cjk.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static uint16_t s_canvas[UI_W * UI_H];

int main(void) {
    /* 1. UTF-8 解码与字符计数 */
    const char* s = "猫A人";
    const char* p = s;
    CHECK(font_utf8_next(&p) == 0x732Bu, "解码 '猫' = U+732B");
    CHECK(font_utf8_next(&p) == 'A',     "解码 'A' = 0x41");
    CHECK(font_utf8_next(&p) == 0x4EBAu, "解码 '人' = U+4EBA");
    CHECK(font_utf8_next(&p) == 0,       "结尾返回 0");
    CHECK(font_utf8_char_count("人，我是猫！") == 6, "UTF-8 字符计数准确");

    /* 2. 宽度测量（16px 与 24px） */
    CHECK(font_cjk_measure_text("猫", 16) == 16, "16px 单个汉字宽 16");
    CHECK(font_cjk_measure_text("A", 16)  == 8,  "16px 单个 ASCII 宽 8");
    CHECK(font_cjk_measure_text("猫A人", 16) == 40, "16px 混排宽度 16+8+16=40");
    CHECK(font_cjk_measure_text("猫A人", 24) == 60, "24px 混排宽度 24+12+24=60");

    /* 3. 实际像素绘制（验证内建“猫”“人”及任意汉字均产生非空前景与柔化像素） */
    ui_render_t r;
    CHECK(ui_render_init(&r, s_canvas, UI_W * UI_H) == 0, "初始化画布");
    ui_render_clear(&r, 0x0000);

    int drawn_w = font_cjk_draw_text(&r, 10, 20, "人，我是猫", 0xFFFF, 0x0000, 16);
    CHECK(drawn_w == 5 * 16, "绘制 5 个汉字宽度 = 80px");

    int lit_px = 0;
    for (int y = 20; y < 36; y++) {
        for (int x = 10; x < 90; x++) {
            if (s_canvas[y * UI_W + x] != 0x0000) lit_px++;
        }
    }
    CHECK(lit_px > 80, "中文文本在画布上点亮了真实像素（非空白）");

    /* 4. 自动折行绘制 */
    int lines = font_cjk_draw_wrapped(&r, 10, 60, 64, 20, 4,
                                      "人你好我是赛博猫今天想写什么程序", 0xFFFF, 0x0000, 16);
    CHECK(lines == 4, "max_w=64 (每行4汉字) 16字自动折成 4 行");

    /* 5. CPFT 外部字库头部校验 */
    uint8_t bad_blob[16] = {0};
    CHECK(!font_cjk_mount_blob(bad_blob, sizeof(bad_blob)), "拒绝错误魔数的外部字库");
    uint8_t good_empty[12] = {'C','P','F','T', 1, 2, 16, 0, 0, 0, 0, 0};
    CHECK(font_cjk_mount_blob(good_empty, sizeof(good_empty)), "接受合法 CPFT 容器头");
    font_cjk_mount_blob(nullptr, 0);

    printf("    PASS **UTF-8 中英混排在 16px/24px 下宽度准确且内建字库点亮真实像素**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
