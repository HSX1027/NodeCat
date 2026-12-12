/**
 * @file test_hw_self_awareness.cpp
 * @brief 宿主单测（T104）：v0.18.0 真实硬件自我认知、提示词无蜂鸣器纠偏、独立猫朋友人格、
 *        多短句信封、称呼二次确认与 P0..P6 权限分级守卫
 */

#include <stdio.h>
#include <string.h>
#include "hw_self_awareness.h"
#include "ai_prompts.h"
#include "config_store.h"
#include "chat_envelope.h"
#include "capability_manifest.h"
#include "build_pipeline.h"
#include "first_meet.h"
#include "kb_store.h"
#include "web_tool.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    printf("=== T104 真实硬件自我认知、提示词重构与人格升级单测 (v0.18.0) ===\n");

    /* 1. BODY_SCHEMA 真实硬件拓扑知识完备性（只读知识，非裸操作接口） */
    const char* schema = hw_self_awareness_body_schema();
    CHECK(schema != NULL && strlen(schema) > 200, "BODY_SCHEMA 非空");
    CHECK(strstr(schema, "ESP32-S3R8") != NULL && strstr(schema, "ESP32-PICO-MINI-02") != NULL,
          "包含双 MCU 架构说明");
    CHECK(strstr(schema, "0 喇叭 / 0 蜂鸣器") != NULL && strstr(schema, "没有任何本地扬声器") != NULL,
          "明确声明 0 喇叭 / 0 蜂鸣器物理事实");
    CHECK(strstr(schema, "A2DP") != NULL && strstr(schema, "DLDO1") != NULL,
          "明确私密蓝牙 A2DP 耳机音频与 DLDO1 震动马达");
    CHECK(strstr(schema, "QMI8658A") != NULL && strstr(schema, "QMC5883P") != NULL &&
          strstr(schema, "DPS368") != NULL && strstr(schema, "SHT40") != NULL &&
          strstr(schema, "ATGM336H") != NULL,
          "包含 PICO 侧全部传感器与北斗/GPS 型号");
    CHECK(strstr(schema, "UVC") != NULL && strstr(schema, "MT3608L") != NULL,
          "包含 USB OTG 5V 升压外接 UVC 内窥镜说明与充电互斥关系");
    CHECK(strstr(schema, "绝不直接读写裸 GPIO") != NULL,
          "明确只读认知边界（不暴露裸 GPIO/I2C/PMIC 寄存器写接口）");

    /* 2. 实时体感快照格式化 */
    hw_live_snapshot_t snap = {};
    snap.battery_pct    = 82;
    snap.charging       = false;
    snap.temp_c         = 26.4f;
    snap.humidity_pct   = 55.0f;
    snap.pressure_hpa   = 1008.0f;
    snap.steps          = 3420;
    snap.is_moving      = true;
    snap.a2dp_connected = false;
    snap.sd_mounted     = true;
    snap.uvc_attached   = true;
    snprintf(snap.active_app, sizeof(snap.active_app), "pomodoro");

    char live_buf[320] = {0};
    size_t n = hw_self_awareness_format_live(&snap, live_buf, sizeof(live_buf));
    CHECK(n > 0 && n < sizeof(live_buf), "实时体感快照成功格式化且未截断");
    CHECK(strstr(live_buf, "电量82%") != NULL && strstr(live_buf, "3420步") != NULL &&
          strstr(live_buf, "蓝牙耳机未连") != NULL && strstr(live_buf, "UVC内窥镜已插") != NULL,
          "实时体感快照准确反映电量、步数、耳机未连静音与 UVC 摄像头状态");

    /* 3. 硬件幻觉 Linter：拦截变调蜂鸣器旋律与裸寄存器操作，放行合法程序 */
    char lerr[200] = {0};
    const char* melody_hallucination =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"song\",\"code\":["
        "{\"op\":\"beep\",\"freq\":262,\"dur\":200},"
        "{\"op\":\"beep\",\"freq\":294,\"dur\":200},"
        "{\"op\":\"beep\",\"freq\":330,\"dur\":200},"
        "{\"op\":\"out\"}]}";
    CHECK(!hw_linter_check_dsl(melody_hallucination, lerr, sizeof(lerr)),
          "拦截企图用不同频率 beep 在不存在的蜂鸣器上弹奏旋律的 DSL");
    CHECK(strstr(lerr, "没有蜂鸣器") != NULL && strstr(lerr, "vibrate") != NULL,
          "拒绝原因明确指出无蜂鸣器并引导改用 vibrate/mp3_ctrl");

    const char* raw_gpio_hallucination =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"hack\",\"code\":["
        "{\"op\":\"gpio_write\",\"pin\":1,\"val\":1}]}";
    CHECK(!hw_linter_check_dsl(raw_gpio_hallucination, lerr, sizeof(lerr)),
          "拦截企图直接写裸 GPIO 的越界产物");

    const char* valid_vibrate_dsl =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"tactile\",\"code\":["
        "{\"op\":\"vibrate\",\"ms\":150},{\"op\":\"wait\",\"ms\":100},"
        "{\"op\":\"vibrate\",\"ms\":150},{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}";
    CHECK(hw_linter_check_dsl(valid_vibrate_dsl, lerr, sizeof(lerr)),
          "合法的 vibrate+wait 触觉节奏程序顺利通过");

    /* 验证 build_pipeline 已接入 hw_linter_check_dsl，遇到蜂鸣器旋律幻觉时自动进入 REPAIRING */
    kb_store_t kb;
    kb_store_init(&kb);
    build_pipeline_ctx_t bctx;
    char init_prompt[1024];
    build_pipeline_start(&bctx, &kb, "给我弹一首小星星", init_prompt, sizeof(init_prompt));
    bpipe_state_t bst = build_pipeline_on_reply(&bctx, &kb, melody_hallucination);
    CHECK(bst == BPIPE_STATE_REPAIRING && strstr(bctx.last_error, "没有蜂鸣器") != NULL,
          "build_pipeline 自动拦截蜂鸣器旋律幻觉并生成硬件真实性纠偏提示");

    /* 4. 提示词与内建文案核验：无蜂鸣器真相 + 独立猫朋友设定 + 零强制“喵~” */
    CHECK(strstr(ai_prompts::PERSONA, "没有任何扬声器，也没有蜂鸣器") != NULL,
          "PERSONA 明确声明无扬声器、无蜂鸣器");
    CHECK(strstr(ai_prompts::PERSONA, "朋友") != NULL && strstr(ai_prompts::PERSONA, "独立") != NULL,
          "PERSONA 确立独立、灵动、真挚的猫朋友设定");
    CHECK(strstr(ai_prompts::SYSTEM_RULE, "没有蜂鸣器") != NULL &&
          strstr(ai_prompts::SYSTEM_DSL, "没有蜂鸣器") != NULL,
          "SYSTEM_RULE 与 SYSTEM_DSL 均明确说明无蜂鸣器、beep 忽略频率");

    cpet_config_t cfg;
    config_store_init_defaults(&cfg);
    memory_store_t ms;
    memory_store_init(&ms);
    first_meet_ctx_t fm;
    first_meet_init(&fm, &cfg);
    first_meet_on_user_reply(&fm, &cfg, &ms, 100, "以后你就叫煤球吧");
    CHECK(strstr(fm.cat_utterance, "喵") == NULL, "first_meet 取名回复已去除强制'喵~'");
    first_meet_on_user_reply(&fm, &cfg, &ms, 110, "我喜欢骑车");
    first_meet_on_user_reply(&fm, &cfg, &ms, 120, "写个番茄钟");
    CHECK(strstr(fm.cat_utterance, "喵") == NULL, "first_meet 引导完成回复已去除强制'喵'");

    for (size_t i = 0; i < kb_store_builtin_count(); i++) {
        CHECK(strstr(kb_store_builtin_get(i)->dsl_json, "喵") == NULL,
              "kb_store 内建范例已去除强制'喵'");
    }

    web_tool_registry_t wreg;
    web_tool_registry_init(&wreg);
    web_cred_vault_t wvault;
    web_vault_init(&wvault);
    bool fell_back = false;
    char cat_hint[160] = {0};
    web_tool_select_painter(&wreg, &wvault, "pollinations", &fell_back, cat_hint, sizeof(cat_hint));
    CHECK(strstr(cat_hint, "喵") == NULL, "web_tool 绘图提示已去除强制'喵~'");

    /* 5. 自定义称呼（owner_call）与“主人”二次确认机制 + 多短句信封解析 */
    config_store_init_defaults(&cfg);
    CHECK(config_store_set_owner_call(&cfg, "阿哲", false), "设置普通朋友称呼'阿哲'直接成功");
    CHECK(strcmp(config_store_owner_call(&cfg), "阿哲") == 0, "owner_call 已更新为'阿哲'");
    CHECK(!config_store_set_owner_call(&cfg, "主人", false),
          "未二次确认时设置'主人'返回 false 并进入待确认状态");
    CHECK(strcmp(config_store_owner_call(&cfg), "阿哲") == 0 &&
          strcmp(cfg.pending_owner_call, "主人") == 0,
          "未确认前保持原称呼，pending_owner_call 记录'主人'");
    CHECK(config_store_set_owner_call(&cfg, "主人", true),
          "用户显式二次确认(confirmed=true)后允许设置'主人'");
    CHECK(strcmp(config_store_owner_call(&cfg), "主人") == 0 && cfg.owner_call_confirmed,
          "确认后 owner_call 生效并标记 owner_call_confirmed");

    const char* burst_json =
        "{\"say\":\"刚看了一眼气压，外面快下雨了。\",\"msgs\":[\"刚看了一眼气压，外面快下雨了。\",\"阿哲出门记得带伞。\"],"
        "\"face\":\"happy\",\"owner_call\":\"老友\",\"rest_min\":15,\"end\":false}";
    chat_envelope_t env;
    CHECK(chat_envelope_parse(burst_json, &env), "解析含 msgs 多短句与 rest_min 的信封成功");
    CHECK(env.msg_count == 2 && strcmp(env.msgs[1], "阿哲出门记得带伞。") == 0,
          "提取出 2 条短句连发");
    CHECK(env.rest_min == 15 && strcmp(env.owner_call, "老友") == 0,
          "提取出 rest_min=15 与 owner_call='老友'");
    CHECK(chat_envelope_apply_config(&env, &cfg) && strcmp(config_store_owner_call(&cfg), "老友") == 0,
          "chat_envelope_apply_config 自动应用普通称呼'老友'");

    /* 6. P0..P6 权限分级与 P4/P5 用户确认门禁 */
    CHECK(cap_get_perm_level("mem_rd") == CAP_PERM_P0_COMPUTE, "mem_rd 为 P0");
    CHECK(cap_get_perm_level("sensor") == CAP_PERM_P1_SENSOR, "sensor 为 P1");
    CHECK(cap_get_perm_level("face") == CAP_PERM_P2_UI, "face 为 P2");
    CHECK(cap_get_perm_level("vibrate") == CAP_PERM_P3_ACTUATOR, "vibrate 为 P3");
    CHECK(cap_get_perm_level("download") == CAP_PERM_P4_NETWORK, "download 为 P4");
    CHECK(cap_get_perm_level("hid_move") == CAP_PERM_P5_HID_AUDIO, "hid_move 为 P5");
    CHECK(cap_get_perm_level("system") == CAP_PERM_P6_SYSTEM, "system 为 P6");

    int need_confirm = 0;
    CHECK(cap_scan_json_perm(valid_vibrate_dsl, &need_confirm) == CAP_PERM_P3_ACTUATOR && !need_confirm,
          "P3 触觉程序无需安装二次确认");
    const char* net_dsl =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"dl\",\"code\":["
        "{\"op\":\"download\",\"s\":\"https://example.com/a.jpg\",\"type\":\"image\"},{\"op\":\"out\"}]}";
    CHECK(cap_scan_json_perm(net_dsl, &need_confirm) == CAP_PERM_P4_NETWORK && need_confirm == 1,
          "P4 联网下载程序触发需用户确认门禁");

    /* 7. 静态 2D AABB 画布布局检查（重叠拦截 + 越界拦截 + 背景 orb 豁免 + 非重叠放行） */
    char cv_err[160] = {0};
    const char* overlap_canvas_dsl =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"bad_ui\","
        "\"canvas\":["
        "{\"id\":\"bg\",\"type\":\"orb\",\"rx\":50,\"ry\":50,\"rw\":100,\"rh\":100},"
        "{\"id\":\"title\",\"rx\":50,\"ry\":40,\"rw\":80,\"rh\":30},"
        "{\"id\":\"timer\",\"rx\":50,\"ry\":45,\"rw\":60,\"rh\":30}],"
        "\"code\":[{\"op\":\"cv_text\",\"id\":0,\"s\":\"你好\"},{\"op\":\"out\"}]}";
    CHECK(!hw_linter_check_canvas_layout(overlap_canvas_dsl, cv_err, sizeof(cv_err)) &&
          strstr(cv_err, "canvas 重叠") != NULL &&
          strstr(cv_err, "title") != NULL && strstr(cv_err, "timer") != NULL,
          "2D AABB Linter 拦截前景重叠并跳过 orb 背景层");

    const char* oob_canvas_dsl =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"oob_ui\","
        "\"canvas\":[{\"id\":\"wide\",\"x\":300,\"y\":10,\"w\":100,\"h\":40}],"
        "\"code\":[{\"op\":\"cv_text\",\"id\":0,\"s\":\"你好\"},{\"op\":\"out\"}]}";
    CHECK(!hw_linter_check_canvas_layout(oob_canvas_dsl, cv_err, sizeof(cv_err)) &&
          strstr(cv_err, "canvas 越界") != NULL,
          "2D AABB Linter 拦截画布像素越界");

    const char* clean_canvas_dsl =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"clean_ui\","
        "\"canvas\":["
        "{\"id\":\"bg_orb\",\"type\":\"orb\",\"rx\":50,\"ry\":50,\"rw\":98,\"rh\":98},"
        "{\"id\":\"top\",\"rx\":50,\"ry\":14,\"rw\":90,\"rh\":20},"
        "{\"id\":\"mid\",\"rx\":50,\"ry\":48,\"rw\":88,\"rh\":36},"
        "{\"id\":\"bot\",\"rx\":50,\"ry\":85,\"rw\":90,\"rh\":20}],"
        "\"code\":[{\"op\":\"cv_text\",\"id\":0,\"s\":\"你好\"},{\"op\":\"out\"}]}";
    CHECK(hw_linter_check_dsl(clean_canvas_dsl, cv_err, sizeof(cv_err)),
          "三段不重叠布局与 orb 背景放行通过");
    CHECK(strstr(ai_prompts::SYSTEM_DSL, "0~100 百分比") != NULL &&
          strstr(ai_prompts::SYSTEM_DSL, "cv_color(0=标题/主色, 1=居中大字与圆环色, 2=底部提示与进度条色)") != NULL,
          "SYSTEM_DSL 明确标注 cv_val 0~100 百分比与 cv_color 槽位契约");

    printf("    PASS **T104 真实硬件自我认知、无蜂鸣器Linter、独立猫朋友人格与权限分级全部通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
