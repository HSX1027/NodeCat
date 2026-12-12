/**
 * @file test_device_wiring.cpp
 * @brief T103 —— v0.17.0 设备侧全链路接线审计与跨模块联合闭环测试
 *
 * 验证两件事：
 *   1. 源码级接线审计（Anti-Orphan Audit）：v0.12.0 ~ v0.16.0 的全部 13 个核心模块
 *      （boot_phase / ui_pages / kbd_t9 / voice_input / chat_envelope / memory_store /
 *       daydream / first_meet / app_scheduler / kb_store / build_pipeline / web_tool /
 *       ai_painter）以及 CloudAIEngine::system_prompt("chat"/"chat_json"/"first_meet"/"daydream")
 *      必须在设备侧生产代码（cpet_app_glue.cpp / hal_bridge.cpp / serial_repl.cpp / network_ai.cpp）
 *      中被真实包含并调用，杜绝“有宿主测试但设备侧 0 调用”的孤儿模块。
 *   2. 跨模块联合状态机闭环：
 *      BOOT_ANIM -> FIRST_MEET（赐名+首条记忆+首个技能） -> READY 桌面 ->
 *      ChatEnvelope 对话 + MemoryStore 检索 -> BuildPipeline 自编程 2.0 安装进 AppScheduler ->
 *      KEY3 长按紧急强杀前台技能 -> Daydream 静默反刍并弹出主动搭话话题。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "boot_phase.h"
#include "ui_pages.h"
#include "kbd_t9.h"
#include "voice_input.h"
#include "chat_envelope.h"
#include "memory_store.h"
#include "daydream.h"
#include "first_meet.h"
#include "app_scheduler.h"
#include "kb_store.h"
#include "build_pipeline.h"
#include "web_tool.h"
#include "ai_painter.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (cond) {                                                            \
            ++g_pass;                                                          \
        } else {                                                               \
            ++g_fail;                                                          \
            printf("  [FAIL] %s (line %d)\n", (msg), __LINE__);                \
        }                                                                      \
    } while (0)

static bool file_contains(const char* path, const char* needle) {
    FILE* fp = fopen(path, "rb");
    if (!fp) return false;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 512 * 1024) {
        fclose(fp);
        return false;
    }
    char* buf = (char*)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return false;
    }
    size_t rd = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[rd] = '\0';
    bool hit = (strstr(buf, needle) != nullptr);
    free(buf);
    return hit;
}

static void test_production_wiring_audit(void) {
    const char* glue_path = "02_firmware/S3/main/cpet_app_glue.cpp";
    const char* hal_path  = "02_firmware/S3/main/hal_bridge.cpp";
    const char* repl_path = "02_firmware/S3/components/cpet_app/src/serial_repl.cpp";
    const char* net_path  = "02_firmware/S3/components/cpet_app/src/network_ai.cpp";

    /* 0. CloudAIEngine::system_prompt 路由完整性 */
    CHECK(file_contains(net_path, "\"chat_json\"") && file_contains(net_path, "SYSTEM_CHAT_JSON"),
          "network_ai routes chat_json -> SYSTEM_CHAT_JSON");
    CHECK(file_contains(net_path, "\"first_meet\"") && file_contains(net_path, "SYSTEM_FIRST_MEET"),
          "network_ai routes first_meet -> SYSTEM_FIRST_MEET");
    CHECK(file_contains(net_path, "\"daydream\"") && file_contains(net_path, "SYSTEM_DAYDREAM"),
          "network_ai routes daydream -> SYSTEM_DAYDREAM");

    /* 1. 头文件在 cpet_app_glue.cpp 中全部接入 */
    CHECK(file_contains(glue_path, "\"boot_phase.h\""),    "cpet_app_glue includes boot_phase.h");
    CHECK(file_contains(glue_path, "\"ui_pages.h\""),      "cpet_app_glue includes ui_pages.h");
    CHECK(file_contains(glue_path, "\"kbd_t9.h\""),        "cpet_app_glue includes kbd_t9.h");
    CHECK(file_contains(glue_path, "\"voice_input.h\""),   "cpet_app_glue includes voice_input.h");
    CHECK(file_contains(glue_path, "\"chat_envelope.h\""), "cpet_app_glue includes chat_envelope.h");
    CHECK(file_contains(glue_path, "\"memory_store.h\""),  "cpet_app_glue includes memory_store.h");
    CHECK(file_contains(glue_path, "\"daydream.h\""),      "cpet_app_glue includes daydream.h");
    CHECK(file_contains(glue_path, "\"first_meet.h\""),    "cpet_app_glue includes first_meet.h");
    CHECK(file_contains(glue_path, "\"app_scheduler.h\""), "cpet_app_glue includes app_scheduler.h");
    CHECK(file_contains(glue_path, "\"kb_store.h\""),      "cpet_app_glue includes kb_store.h");
    CHECK(file_contains(glue_path, "\"build_pipeline.h\""),"cpet_app_glue includes build_pipeline.h");
    CHECK(file_contains(glue_path, "\"web_tool.h\""),      "cpet_app_glue includes web_tool.h");
    CHECK(file_contains(glue_path, "\"ai_painter.h\""),    "cpet_app_glue includes ai_painter.h");

    /* 2. 核心生产函数在 cpet_app_glue.cpp 中被真实调用 */
    CHECK(file_contains(glue_path, "boot_phase_evaluate("),          "calls boot_phase_evaluate");
    CHECK(file_contains(glue_path, "boot_phase_allows_ai_autostart("),"calls boot_phase_allows_ai_autostart");
    CHECK(file_contains(glue_path, "memory_store_init("),            "calls memory_store_init");
    CHECK(file_contains(glue_path, "memory_store_format_prompt_block("),"calls memory_store_format_prompt_block");
    CHECK(file_contains(glue_path, "daydream_should_run("),          "calls daydream_should_run");
    CHECK(file_contains(glue_path, "daydream_apply_reply("),         "calls daydream_apply_reply");
    CHECK(file_contains(glue_path, "daydream_pop_proactive_topic("), "calls daydream_pop_proactive_topic");
    CHECK(file_contains(glue_path, "first_meet_init("),              "calls first_meet_init");
    CHECK(file_contains(glue_path, "first_meet_on_user_reply("),     "calls first_meet_on_user_reply");
    CHECK(file_contains(glue_path, "chat_envelope_parse("),          "calls chat_envelope_parse");
    CHECK(file_contains(glue_path, "build_pipeline_start("),         "calls build_pipeline_start");
    CHECK(file_contains(glue_path, "build_pipeline_on_reply("),      "calls build_pipeline_on_reply");
    CHECK(file_contains(glue_path, "web_vault_init("),               "calls web_vault_init");
    CHECK(file_contains(glue_path, "web_tool_registry_init("),       "calls web_tool_registry_init");
    CHECK(file_contains(glue_path, "ai_painter_build_request("),     "calls ai_painter_build_request");
    CHECK(file_contains(glue_path, "ai_painter_decode_image("),      "calls ai_painter_decode_image");
    CHECK(file_contains(glue_path, "ai_painter_render_card("),       "calls ai_painter_render_card");
    CHECK(file_contains(glue_path, "app_scheduler_filter_key("),     "calls app_scheduler_filter_key");
    CHECK(file_contains(glue_path, "app_scheduler_poll_bg("),        "calls app_scheduler_poll_bg");
    CHECK(file_contains(glue_path, "voice_input_poll_key2("),        "calls voice_input_poll_key2");
    CHECK(file_contains(glue_path, "voice_input_can_play_tts("),     "calls voice_input_can_play_tts");
    /* v0.21.0：页面渲染、软键盘触控与绘制统一走 ui_shell（真机与 PC 仿真器共用），
     * 所以审计改为两段：胶水必须调 ui_shell_*，ui_shell 必须调到底层页面与键盘。 */
    const char* shell_path = "02_firmware/S3/components/cpet_app/src/ui_shell.cpp";
    CHECK(file_contains(glue_path, "\"ui_shell.h\""),               "cpet_app_glue includes ui_shell.h");
    CHECK(file_contains(glue_path, "ui_shell_render("),              "calls ui_shell_render");
    CHECK(file_contains(glue_path, "ui_shell_on_touch("),            "calls ui_shell_on_touch");
    CHECK(file_contains(glue_path, "ui_shell_on_key("),              "calls ui_shell_on_key");
    CHECK(file_contains(glue_path, "ui_shell_tick("),                "calls ui_shell_tick");
    CHECK(file_contains(glue_path, "ui_shell_apply_reply("),         "applies envelope ui field via ui_shell_apply_reply");
    CHECK(file_contains(glue_path, "ui_shell_context("),             "injects ui/pet context into chat");
    CHECK(file_contains(glue_path, "font_cjk_mount_blob("),          "mounts font partition");
    CHECK(file_contains(shell_path, "ui_pages_render("),             "ui_shell calls ui_pages_render");
    CHECK(file_contains(shell_path, "kbd_touch_tap("),               "ui_shell calls kbd_touch_tap");
    CHECK(file_contains(shell_path, "kbd_render("),                  "ui_shell calls kbd_render");
    CHECK(file_contains(shell_path, "pet_sprite_render("),           "ui_shell draws the desktop pixel cat");

    /* 3. 按键/触摸桥接与 REPL 对话/绘图/自编程命令接线 */
    CHECK(file_contains(hal_path,  "cpet_on_key_gesture("),          "hal_bridge wires cpet_on_key_gesture");
    CHECK(file_contains(hal_path,  "cpet_on_touch_gesture("),        "hal_bridge wires cpet_on_touch_gesture");
    CHECK(file_contains(repl_path, "cpet_chat_turn("),               "serial_repl wires cpet_chat_turn");
    CHECK(file_contains(repl_path, "cpet_run_ai_painter("),          "serial_repl wires cpet_run_ai_painter");
    CHECK(file_contains(repl_path, "cpet_run_build_pipeline("),      "serial_repl wires cpet_run_build_pipeline");
}

static void test_end_to_end_lifecycle_integration(void) {
    cpet_config_t cfg;
    config_store_init_defaults(&cfg);
    config_store_set_pet_id(&cfg, "CP-7F3A-9C2E-1B4D", true);

    memory_store_t mem;
    memory_store_init(&mem);

    first_meet_ctx_t fm;
    first_meet_init(&fm, &cfg);

    kb_store_t kb;
    kb_store_init(&kb);

    build_pipeline_ctx_t bpipe;
    build_pipeline_init(&bpipe);

    app_scheduler_t sched;
    app_scheduler_init(&sched);

    ui_pages_model_t ui;
    ui_pages_model_init(&ui);

    daydream_state_t dd;
    daydream_init(&dd);

    /* 阶段 1：开机状态机从 ANIM 推进到 FIRST_MEET */
    boot_phase_input_t bin;
    memset(&bin, 0, sizeof(bin));
    bin.elapsed_ms      = 3000;
    bin.has_identity    = true;
    bin.wifi_state      = 2;
    bin.has_api_key     = true;
    bin.apikey_verified = true;
    bin.first_meet_done = cfg.first_meet_done;
    boot_phase_view_t bview = boot_phase_evaluate(&bin);
    CHECK(bview.phase == BOOT_PHASE_FIRST_MEET, "boot_phase enters FIRST_MEET before first_meet_done");
    CHECK(!boot_phase_allows_ai_autostart(&bview), "AI autostart blocked during FIRST_MEET");

    /* 阶段 2：完成首次相识三步（取名 -> 记入核心事实 -> 触发首个自编程技能） */
    CHECK(first_meet_on_user_reply(&fm, &cfg, &mem, 100, "你就叫琥珀吧") == FM_STEP_ASK_MEMORY,
          "first_meet step 1 sets pet name");
    CHECK(strcmp(config_store_effective_pet_name(&cfg), "琥珀") == 0, "pet name updated to 琥珀");

    CHECK(first_meet_on_user_reply(&fm, &cfg, &mem, 110, "我平时喜欢夜跑和写嵌入式代码") == FM_STEP_GUIDE_SKILL,
          "first_meet step 2 records core fact");
    CHECK(mem.core_count == 1, "memory_store has 1 core fact from first_meet");

    CHECK(first_meet_on_user_reply(&fm, &cfg, &mem, 120, "帮我做一个番茄钟") == FM_STEP_DONE,
          "first_meet step 3 finishes and outputs build_spec");
    CHECK(cfg.first_meet_done, "cfg.first_meet_done is true");

    bin.first_meet_done = cfg.first_meet_done;
    bview = boot_phase_evaluate(&bin);
    CHECK(bview.phase == BOOT_PHASE_READY, "boot_phase transitions to READY");
    CHECK(boot_phase_allows_ai_autostart(&bview), "AI autostart allowed in READY");

    /* 阶段 3：使用自编程管线构建首个技能并挂入调度器，再测试 KEY3 长按紧急强杀 */
    char init_prompt[1536] = {0};
    CHECK(build_pipeline_start(&bpipe, &kb, fm.build_spec, init_prompt, sizeof(init_prompt)) > 0,
          "build_pipeline_start produces BM25 prompt");
    const kb_example_t* ex0 = kb_store_builtin_get(0);
    CHECK(ex0 != nullptr, "kb_store builtin example 0 exists");
    CHECK(build_pipeline_on_reply(&bpipe, &kb, ex0->dsl_json) == BPIPE_STATE_READY,
          "build_pipeline verifies golden DSL");
    CHECK(app_scheduler_start_fg(&sched, "pomodoro"), "scheduler starts foreground skill");
    CHECK(sched.fg_running, "foreground skill is running");
    CHECK(app_scheduler_filter_key(&sched, SCHED_KEY3, SCHED_KEY_MODE_LONG) == SCHED_KEY_KILL_FG_APP,
          "KEY3 long press triggers emergency kill");
    CHECK(!sched.fg_running, "foreground skill stopped after KEY3 long press");

    /* 阶段 4：日常结构化 JSON 对话 + 绘图触发 + 白日梦反刍闭环 */
    chat_envelope_t env;
    const char* mock_chat_json =
        "{\"say\":\"今晚风很舒服，夜跑记得带耳机。\",\"face\":\"happy\","
        "\"mem\":\"人喜欢在吹风的晚上夜跑\",\"draw\":\"cyberpunk cat running under neon moon\","
        "\"web_tool\":\"pollinations\",\"end\":false}";
    CHECK(chat_envelope_parse(mock_chat_json, &env), "chat_envelope_parse succeeds");
    CHECK(env.has_face && env.face == Face::HAPPY, "chat_envelope face parsed");
    CHECK(memory_store_add_core_fact(&mem, env.mem), "new core fact added from chat");
    ui_pages_push_chat(&ui, true, "我准备出去跑步了");
    ui_pages_push_chat(&ui, false, env.say);
    CHECK(ui.chat_count == 2, "ui_pages recorded 2 chat turns");

    daydream_env_t denv = { 3600000u, DAYDREAM_MIN_IDLE_MS + 1000u, 720, 1, 85, false, false };
    CHECK(daydream_should_run(&dd, &cfg, &denv), "daydream_should_run triggers when idle >= 30min");
    const char* mock_dd_json =
        "{\"diary\":\"琥珀在安静的机身里听着晶振嘀嗒，想起人去夜跑了。\","
        "\"core_fact\":\"人习惯睡前运动\",\"topic\":\"夜跑回来累不累？\"}";
    CHECK(daydream_apply_reply(&dd, &mem, denv.now_ms, 3600u, mock_dd_json),
          "daydream_apply_reply stores diary and pending topic");
    char pop_topic[128] = {0};
    CHECK(daydream_pop_proactive_topic(&dd, pop_topic, sizeof(pop_topic)),
          "daydream_pop_proactive_topic pops topic when user returns");
    CHECK(strcmp(pop_topic, "夜跑回来累不累？") == 0, "popped topic matches daydream output");
}

int main(void) {
    printf("=== T103: device wiring audit & end-to-end integration ===\n");
    test_production_wiring_audit();
    test_end_to_end_lifecycle_integration();
    printf("Result: %d passed / %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
