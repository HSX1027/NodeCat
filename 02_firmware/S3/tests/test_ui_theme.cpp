/**
 * @file test_ui_theme.cpp
 * @brief 宿主单测（T108）：界面主题、桌面像素猫、界面交互层（v0.21.0）。
 *
 * 重点钉住的是"猫改界面"这条链路上不可见的失败：
 *   · 提示词里写的每个键都必须真的被接受（否则猫以为改了、其实没生效）；
 *   · 不合格的修改必须整体拒绝且不留半改状态；
 *   · 回退与恢复出厂必须可逆；
 *   · 持久化来回一次不能丢字段。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include "ui_theme.h"
#include "ui_theme_schema.h"
#include "pet_sprite.h"
#include "ui_shell.h"
#include "app_key_gesture.h"
#include "app_touch_gesture.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { if (cond) { s_pass++; } else { s_fail++; \
    printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } } while (0)

static ui_theme_store_t s_store;
static char s_err[UI_THEME_ERR_MAX];
static char s_buf[16384];

static bool patch(const char* json) {
    return ui_theme_apply_patch(&s_store, json, strlen(json), s_err, sizeof(s_err));
}

static void test_presets_and_contrast(void) {
    ui_theme_t t;
    ui_theme_default(&t);
    CHECK(ui_theme_validate(&t, s_err, sizeof(s_err)), "默认科技风通过校验");
    CHECK(strcmp(t.preset, "tech") == 0, "默认预设是 tech");
    for (const char* const* n = ui_theme_preset_names(); *n; n++) {
        ui_theme_t p;
        CHECK(ui_theme_preset(*n, &p), "预设名可用");
        const bool ok = ui_theme_validate(&p, s_err, sizeof(s_err));
        if (!ok) printf("    preset %s: %s\n", *n, s_err);
        CHECK(ok, "每个预设都通过可读性与布局校验");
    }
    ui_theme_t dummy;
    CHECK(!ui_theme_preset("rainbow", &dummy), "未知预设名被拒绝");
    CHECK(ui_theme_contrast(0x000000, 0xFFFFFF) > 20.9f, "黑白对比度 21:1");
    CHECK(ui_theme_contrast(0x777777, 0x777777) < 1.01f, "同色对比度 1:1");
}

/* 提示词里列出的每个键都要能被真实提交一次 */
static void test_every_schema_key_accepted(void) {
    ui_theme_store_init(&s_store);
    static const char* kPatches[] = {
        "{\"name\":\"测试\"}", "{\"preset\":\"cute\"}", "{\"preset\":\"tech\"}",
        "{\"bg\":\"#000000\"}", "{\"panel\":\"#0B1622\"}", "{\"edge\":\"#1F4E66\"}",
        "{\"accent\":\"#22D3EE\"}", "{\"accent2\":\"#F5B83D\"}", "{\"text\":\"#FFFFFF\"}",
        "{\"text_dim\":\"#8AA0B4\"}", "{\"bubble_user\":\"#0E3B35\"}", "{\"bubble_cat\":\"#10233A\"}",
        "{\"ok\":\"#34D399\"}", "{\"warn\":\"#FBBF24\"}", "{\"bad\":\"#F87171\"}",
        "{\"pattern_color\":\"#0E2230\"}", "{\"shape\":\"round\"}", "{\"corner\":12}",
        "{\"border\":2}", "{\"pattern\":\"stars\"}", "{\"pattern_gap\":32}", "{\"font\":24}",
        "{\"font\":16}", "{\"hud\":false}", "{\"stage_h\":200}", "{\"bubble\":\"top\"}",
        "{\"skill_bar\":false}", "{\"hint\":false}", "{\"chat\":\"full\"}",
        "{\"pet_body\":\"#3A4B5C\"}", "{\"pet_outline\":\"#22D3EE\"}", "{\"pet_light\":\"#5A7085\"}",
        "{\"pet_eye\":\"#A5F3FC\"}", "{\"pet_nose\":\"#F472B6\"}", "{\"pet_acc\":\"#F5B83D\"}",
        "{\"pet_scale\":4}", "{\"pet_accessory\":\"scarf\"}", "{\"sprite\":\"default\"}",
    };
    int accepted = 0;
    for (size_t i = 0; i < sizeof(kPatches) / sizeof(kPatches[0]); i++) {
        if (patch(kPatches[i])) accepted++;
        else printf("    rejected %s: %s\n", kPatches[i], s_err);
    }
    CHECK(accepted == (int)(sizeof(kPatches) / sizeof(kPatches[0])), "提示词列出的每个键都能被接受");

    /* 反向：SCHEMA 文字里确实写了这些键（防止代码加了键、提示词没写） */
    static const char* kKeys[] = {"bg/panel/edge/accent/accent2/text/text_dim", "bubble_user/bubble_cat",
        "pattern_color", "shape=", "corner=", "border=", "pattern=", "pattern_gap=", "font=", "hud=",
        "stage_h=", "bubble=", "skill_bar=", "hint=", "chat=", "pet_body", "pet_scale=",
        "pet_accessory=", "sprite=", "preset=", "revert", "reset"};
    bool all = true;
    for (const char* k : kKeys) if (!strstr(UI_THEME_SCHEMA_TEXT, k)) { all = false; printf("    schema missing %s\n", k); }
    CHECK(all, "UI_THEME_SCHEMA_TEXT 覆盖全部可改项");
}

static void test_rejections_leave_no_change(void) {
    ui_theme_store_init(&s_store);
    const uint32_t serial0 = s_store.serial;
    const uint32_t accent0 = ui_theme_current(&s_store)->accent;

    CHECK(!patch("{\"accent\":\"#FF00FF\",\"foo\":1}"), "未知键拒绝");
    CHECK(strstr(s_err, "foo") != nullptr, "拒绝原因指出未知键名");
    CHECK(ui_theme_current(&s_store)->accent == accent0, "被拒的修改不留半改状态（accent 未变）");
    CHECK(s_store.serial == serial0 && s_store.count == 1, "被拒的修改不产生新版本");
    CHECK(s_store.last_error[0] != '\0', "拒绝原因记入 last_error 供下一轮告诉猫");

    CHECK(!patch("{\"text\":\"#111111\"}"), "正文与深色背景对比度不足被拒");
    CHECK(strstr(s_err, "对比度") != nullptr, "原因说明是对比度");
    CHECK(!patch("{\"pet_body\":\"#05080D\",\"pet_outline\":\"#05080D\"}"), "猫与背景同色被拒");
    CHECK(!patch("{\"corner\":40}"), "corner 越界被拒");
    CHECK(!patch("{\"font\":20}"), "font 只能 16/24");
    CHECK(!patch("{\"accent\":\"red\"}"), "颜色必须是 #RRGGBB");
    CHECK(!patch("{\"stage_h\":320,\"font\":24}"), "布局放不下被拒");
    CHECK(strstr(s_err, "放不下") != nullptr, "原因说明是布局放不下");
    CHECK(!patch("{\"pet_scale\":6,\"stage_h\":140}"), "活动区装不下放大后的猫和跳跃空间被拒");
    CHECK(strstr(s_err, "跳") != nullptr, "原因说明是跳跃空间不够");
    CHECK(!patch("not json"), "非 JSON 被拒");
    CHECK(!patch("{}"), "空对象被拒");
    CHECK(s_store.count == 1, "所有拒绝之后仍只有出厂一个版本");

    CHECK(patch("{\"accent\":\"#38BDF8\"}"), "合格修改提交");
    CHECK(s_store.last_error[0] == '\0', "成功提交清空 last_error");
}

static void test_sprite(void) {
    ui_theme_store_init(&s_store);
    const char* good =
        "{\"sprite\":[\"................\",\"..oo........oo..\",\".obbo......obbo.\",\".obbbooooooobbbo\","
        "\".obbbbbbbbbbbbo.\",\"obbbbbbbbbbbbbbo\",\"obbeebbbbbbeebbo\",\"obbeebbbbbbeebbo\","
        "\"obbbbbbnnbbbbbbo\",\".obbbbbbbbbbbbo.\",\"..obbbbbbbbbbo..\",\"..obbllllllbbo..\","
        "\".obbllllllllbbo.\",\".obbllllllllbbo.\",\".obbbbbbbbbbbbo.\",\"..oooooooooooo..\"]}";
    CHECK(patch(good), "合法的 16x16 自定义造型被接受");
    CHECK(ui_theme_current(&s_store)->has_sprite == 1, "has_sprite 置位");
    CHECK(!patch("{\"sprite\":[\"....\"]}"), "行数不对被拒");
    CHECK(!patch(
        "{\"sprite\":[\"................\",\"................\",\"................\",\"................\","
        "\"................\",\"................\",\"................\",\"................\","
        "\"................\",\"................\",\"................\",\"................\","
        "\"................\",\"................\",\"................\",\"..oooooooooooo..\"]}"),
        "实心像素太少被拒");
    CHECK(!patch(
        "{\"sprite\":[\"bbbbbbbbbbbbbbbb\",\"bbbbbbbbbbbbbbbb\",\"bbbbbbbbbbbbbbbb\",\"bbbbbbbbbbbbbbbb\","
        "\"bbbbbbbbbbbbbbbb\",\"bbbbbbbbbbbbbbbb\",\"bbbbbbbbbbbbbbbb\",\"bbbbbbbbbbbbbbbb\","
        "\"bbbbbbbbbbbbbbbb\",\"bbbbbbbbbbbbbbbb\",\"bbbbbbbbbbbbbbbb\",\"bbbbbbbbbbbbbbbb\","
        "\"bbbbbbbbbbbbbbbb\",\"bbbbbbbbbbbbbbbb\",\"bbbbbbbbbbbbbbbb\",\"bbbbbbbbbbbbbbbb\"]}"),
        "没有眼睛的造型被拒（表情没法画）");
    CHECK(patch("{\"preset\":\"cute\"}") && ui_theme_current(&s_store)->has_sprite == 1,
          "换预设保留猫自己画的造型");
    CHECK(patch("{\"sprite\":\"default\"}") && ui_theme_current(&s_store)->has_sprite == 0,
          "sprite=default 恢复内置猫形");
}

static void test_history(void) {
    ui_theme_store_init(&s_store);
    CHECK(!ui_theme_command(&s_store, "revert", s_err, sizeof(s_err)), "只有出厂版本时不能回退");
    patch("{\"preset\":\"cute\"}");
    patch("{\"accent\":\"#B0285A\"}");
    patch("{\"pattern\":\"stars\"}");
    CHECK(s_store.count == 4, "三次修改后共 4 个版本");
    CHECK(ui_theme_command(&s_store, "revert", s_err, sizeof(s_err)), "回退一步");
    CHECK(ui_theme_current(&s_store)->pattern == UI_PAT_HEARTS, "回退后图案回到 cute 的 hearts");
    CHECK(ui_theme_active()->pattern == UI_PAT_HEARTS, "回退同步到当前生效主题");
    CHECK(ui_theme_command(&s_store, "revert:2", s_err, sizeof(s_err)), "回退两步");
    CHECK(strcmp(ui_theme_current(&s_store)->preset, "tech") == 0, "回到出厂科技风");
    CHECK(!ui_theme_command(&s_store, "revert:5", s_err, sizeof(s_err)), "超出可回退步数被拒");
    patch("{\"preset\":\"retro\"}");
    CHECK(ui_theme_command(&s_store, "reset", s_err, sizeof(s_err)), "恢复出厂");
    CHECK(strcmp(ui_theme_current(&s_store)->preset, "tech") == 0, "恢复出厂后是 tech");
    CHECK(ui_theme_command(&s_store, "revert", s_err, sizeof(s_err)) &&
          strcmp(ui_theme_current(&s_store)->preset, "retro") == 0, "恢复出厂本身也能回退");
    CHECK(!ui_theme_command(&s_store, "explode", s_err, sizeof(s_err)), "未知命令被拒");
    CHECK(ui_theme_apply_ui_field(&s_store, "  preset:minimal", s_err, sizeof(s_err)), "ui 字段字符串当命令");
    CHECK(ui_theme_apply_ui_field(&s_store, " {\"hud\":true}", s_err, sizeof(s_err)), "ui 字段对象当修改");

    for (int i = 0; i < 12; i++) {
        char p[48];
        snprintf(p, sizeof(p), "{\"corner\":%d}", i);
        patch(p);
    }
    CHECK(s_store.count == UI_THEME_HISTORY, "历史上限 8 个版本，最旧的被挤掉");
}

static void test_persistence(void) {
    ui_theme_store_init(&s_store);
    patch("{\"preset\":\"cute\",\"name\":\"粉\\\"引号\"}");
    patch("{\"accent\":\"#B0285A\",\"pet_accessory\":\"headphones\",\"chat\":\"full\"}");
    const size_t n = ui_theme_store_to_json(&s_store, s_buf, sizeof(s_buf));
    CHECK(n > 0, "历史序列化成功");
    static ui_theme_store_t back;
    ui_theme_store_init(&back);
    CHECK(ui_theme_store_from_json(&back, s_buf, n), "历史反序列化成功");
    CHECK(back.count == s_store.count, "版本数一致");
    const ui_theme_t* a = ui_theme_current(&s_store);
    const ui_theme_t* b = ui_theme_current(&back);
    CHECK(a->accent == b->accent && a->pet_accessory == b->pet_accessory &&
          a->chat_split == b->chat_split && a->shape == b->shape && a->pattern == b->pattern,
          "当前版本关键字段来回一致");
    CHECK(strcmp(a->name, b->name) == 0, "带引号的主题名转义后来回一致");
    {
        const char* bad = "{\"versions\":[{\"text\":\"#000000\",\"bg\":\"#000000\"}]}";
        const uint8_t before = back.count;
        CHECK(!ui_theme_store_from_json(&back, bad, strlen(bad)) && back.count == before,
              "只有不合格版本的文件被拒绝，原有历史不变");
    }
    CHECK(!ui_theme_store_from_json(&back, "garbage", 7), "坏文件返回 false");

    char sum[700];
    ui_theme_summary(&s_store, sum, sizeof(sum));
    CHECK(strstr(sum, "[界面]") && strstr(sum, "#B0285A"), "摘要含当前强调色");
    /* 当前是软萌（浅色背景 #FFF1F5），和背景同色的正文一定不合格 */
    CHECK(!patch("{\"text\":\"#FFF1F5\"}"), "与背景同色的正文被拒");
    ui_theme_summary(&s_store, sum, sizeof(sum));
    CHECK(strstr(sum, "被拒绝") != nullptr, "摘要告诉猫上次修改被拒及原因");
}

/* ── 像素猫 ─────────────────────────────────────────────────────────────── */
static void poke(pet_sprite_t* p, uint32_t t) {
    int x0, y0, x1, y1;
    pet_sprite_bounds(p, &x0, &y0, &x1, &y1);
    pet_sprite_touch(p, t, (x0 + x1) / 2, (y0 + y1) / 2, PET_TOUCH_TAP);
}

static void test_pet(void) {
    pet_sprite_t p;
    pet_sprite_init(&p, 42);
    pet_sprite_set_stage(&p, 394, 220, 5);
    pet_motion_t still = {{0, 0, 1000}, {0, 0, 0}, true};
    uint32_t t = 1000;
    pet_sprite_tick(&p, t, &still);
    p.action = PET_ACT_IDLE;
    p.action_until = t + 60000;

    poke(&p, t);
    CHECK(p.total_pokes == 1 && p.annoy > 0.0f, "戳一下：计数加一，烦躁上升");
    CHECK(pet_sprite_expr(&p, t + 10) != PET_EXP_NORMAL, "戳一下有表情反应");
    for (int i = 0; i < 5; i++) { t += 200; pet_sprite_tick(&p, t, &still); poke(&p, t); }
    CHECK(p.annoy >= 70.0f, "3 秒内连戳 6 下会烦");
    CHECK(p.action == PET_ACT_WALK, "烦了会走开");
    CHECK(strstr(p.last_event, "烦") != nullptr, "近况记录了烦");

    const pet_touch_result_t r = pet_sprite_touch(&p, t + 100, 10, 100, PET_TOUCH_TAP);
    CHECK(r == PET_TOUCH_IGNORED, "气头上点空地叫它，它不理");

    int x0, y0, x1, y1;
    pet_sprite_bounds(&p, &x0, &y0, &x1, &y1);
    CHECK(pet_sprite_touch(&p, t + 200, (x0 + x1) / 2, (y0 + y1) / 2, PET_TOUCH_LONG) == PET_TOUCH_STROKED,
          "长按猫 = 摸摸");
    CHECK(p.annoy < 70.0f, "摸摸降低烦躁");

    /* 甩动 -> 头晕 */
    pet_sprite_init(&p, 7);
    pet_sprite_set_stage(&p, 394, 220, 5);
    t = 1000;
    pet_sprite_tick(&p, t, &still);
    for (int i = 0; i < 80 && p.action != PET_ACT_DIZZY; i++) {
        pet_motion_t m = {{(i & 1) ? 900 : -900, 300, 1600}, {(i & 1) ? 700000 : -700000, 500000, 0}, true};
        t += 33;
        pet_sprite_tick(&p, t, &m);
    }
    CHECK(p.action == PET_ACT_DIZZY && p.dizzy_times == 1, "持续甩动会头晕");
    CHECK(pet_sprite_expr(&p, t) == PET_EXP_DIZZY, "头晕表情");
    for (int i = 0; i < 300; i++) { t += 50; pet_sprite_tick(&p, t, &still); }
    CHECK(p.action != PET_ACT_DIZZY, "静止一阵会缓过来");

    /* 倾斜 -> 滑动 */
    pet_sprite_init(&p, 9);
    pet_sprite_set_stage(&p, 394, 220, 5);
    t = 1000;
    pet_sprite_tick(&p, t, &still);
    const float x_before = p.x;
    pet_motion_t tilt = {{500, 0, 866}, {0, 0, 0}, true};
    for (int i = 0; i < 20; i++) { t += 50; pet_sprite_tick(&p, t, &tilt); }
    CHECK(p.x > x_before + 20.0f, "向右倾斜，猫往右滑");

    /* 无 IMU 数据不当成失重 */
    pet_sprite_init(&p, 11);
    pet_motion_t none = {{0, 0, 0}, {0, 0, 0}, false};
    t = 1000;
    for (int i = 0; i < 20; i++) { t += 50; pet_sprite_tick(&p, t, &none); }
    CHECK(p.freefall_ms == 0, "无效 IMU 数据不触发失重");

    char d[400];
    pet_sprite_describe(&p, t, d, sizeof(d));
    CHECK(strstr(d, "[桌面小猫]") != nullptr, "近况描述有前缀");

    /* 渲染不越界、确实画出像素 */
    static uint16_t fb[UI_W * UI_H];
    ui_render_t rr;
    ui_render_init(&rr, fb, UI_W * UI_H);
    ui_render_clear(&rr, 0);
    pet_sprite_render(&rr, ui_theme_active(), &p, 8, 38, t);
    int lit = 0;
    for (int i = 0; i < UI_W * UI_H; i++) if (fb[i]) lit++;
    CHECK(lit > 400, "像素猫画出了像素");
    p.x = -500.0f;
    pet_sprite_render(&rr, ui_theme_active(), &p, 8, 38, t);
    CHECK(true, "越界位置绘制不崩");
}

/* ── 交互层 ─────────────────────────────────────────────────────────────── */
static void test_shell(void) {
    static ui_pages_model_t model;
    static kbd_state_t kbd;
    static ui_shell_t sh;
    ui_pages_model_init(&model);
    ui_shell_init(&sh, &model, &kbd, 5);

    CHECK(sh.page == UI_PAGE_DESKTOP, "开机在桌面");
    ui_shell_on_key(&sh, 0, (int)APP_KEY_GESTURE_SINGLE);
    CHECK(sh.page == UI_PAGE_MUSIC, "KEY1 单击切到音乐页");
    ui_shell_on_key(&sh, 0, (int)APP_KEY_GESTURE_SINGLE);
    CHECK(sh.page == UI_PAGE_CHAT, "KEY1 再单击切到对话页");
    CHECK(ui_shell_on_key(&sh, 0, (int)APP_KEY_GESTURE_LONG) == UI_SHELL_NONE, "KEY1 长按不切页");
    ui_shell_on_touch(&sh, (int)APP_TOUCH_GESTURE_TAP, 200, 460, 1000);
    CHECK(kbd.active, "对话页点“点这里打字”打开软键盘");
    ui_shell_on_key(&sh, 3, (int)APP_KEY_GESTURE_SINGLE);
    CHECK(!kbd.active && sh.page == UI_PAGE_CHAT, "KEY4 先收键盘，不切页");
    ui_shell_on_key(&sh, 3, (int)APP_KEY_GESTURE_SINGLE);
    CHECK(sh.page == UI_PAGE_DESKTOP, "再按 KEY4 回桌面");

    CHECK(ui_shell_apply_reply(&sh, true, 0, "{\"preset\":\"cute\"}", 2000), "对话回复改界面");
    CHECK(strcmp(ui_theme_active()->preset, "cute") == 0, "当前生效主题已换");
    CHECK(sh.pet.mood_expr == PET_EXP_HAPPY, "回复情绪 happy 传给像素猫");
    CHECK(ui_shell_themes_need_save(&sh), "主题变化后需要保存");
    char tj[12288];
    CHECK(ui_shell_save_themes(&sh, tj, sizeof(tj)) > 0 && !ui_shell_themes_need_save(&sh), "保存后清除待保存标记");

    CHECK(!ui_shell_apply_reply(&sh, false, 0, "{\"text\":\"#FFF1F5\"}", 2100), "不可读的修改被拒");
    CHECK(!sh.ui_feedback_ok && strstr(sh.ui_feedback, "对比度"), "拒绝原因留给面板与下一轮");
    CHECK(!ui_shell_apply_reply(&sh, false, 0, "", 2200), "空 ui 字段不改界面");

    char ctx[900];
    ui_shell_context(&sh, 2300, ctx, sizeof(ctx));
    CHECK(strstr(ctx, "[界面]") && strstr(ctx, "[桌面小猫]") && strstr(ctx, "被拒绝"),
          "对话上下文含界面状态、被拒原因与小猫近况");

    static uint16_t fb[UI_W * UI_H];
    ui_render_t rr;
    ui_render_init(&rr, fb, UI_W * UI_H);
    for (int pg = 0; pg < (int)UI_PAGE_COUNT; pg++) {
        sh.page = (ui_page_id_t)pg;
        ui_shell_render(&sh, &rr, 3000);
    }
    CHECK(true, "5 页在软萌主题下渲染不崩");
    ui_shell_apply_reply(&sh, false, 0, "reset", 4000);
    CHECK(strcmp(ui_theme_active()->preset, "tech") == 0, "reset 回到科技风");
}

int main(void) {
    printf("=== T108 界面主题 / 桌面像素猫 / 界面交互层 (v0.21.0) ===\n");
    test_presets_and_contrast();
    test_every_schema_key_accepted();
    test_rejections_leave_no_change();
    test_sprite();
    test_history();
    test_persistence();
    test_pet();
    test_shell();
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
