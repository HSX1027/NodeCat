/**
 * @file test_mcp_tool_policy.cpp
 * @brief 宿主单测：MCP 工具权限分级 (AI_AUTO / USER_CONFIRM / USER_ONLY) 编译期与运行期双端守卫
 */

#include <stdio.h>
#include <string.h>
#include "mcp_tool_policy.h"
#include "hw_self_awareness.h"
#include "build_pipeline.h"
#include "kb_store.h"
#include "app_invoke.h"
#include "sandbox_vm.h"
#include "resource_arbiter.h"
#include "ai_prompts.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

struct mock_sink_ctx_t {
    int calls;
    char last_app[32];
    char last_act[32];
};

static int mock_app_sink(const char* app, const char* action, void* user) {
    mock_sink_ctx_t* c = (mock_sink_ctx_t*)user;
    c->calls++;
    snprintf(c->last_app, sizeof(c->last_app), "%s", app ? app : "");
    snprintf(c->last_act, sizeof(c->last_act), "%s", action ? action : "");
    return 1;
}

int main(void) {
    printf("=== MCP 工具权限分级 (AI_AUTO / USER_CONFIRM / USER_ONLY) 单测 ===\n");

    mcp_policy_verdict_t v;

    /* 1. AI_AUTO 放行测试（只读传感器、时间、天气、状态、画布、安全表情与短脉冲反馈） */
    const char* auto_tools[] = {
        "sensor_read", "time_get", "weather_get", "status_get",
        "canvas_draw", "face_show", "text_show", "meme_show",
        "led_fx", "vibrate_pulse", "music.play", "gallery.show"
    };
    for (size_t i = 0; i < sizeof(auto_tools) / sizeof(auto_tools[0]); ++i) {
        bool ok = mcp_tool_authorize(auto_tools[i], MCP_CALLER_AI, NULL, 1000, &v);
        CHECK(ok && v.allowed && v.tier == TOOL_TIER_AI_AUTO && v.code == MCP_AUTH_OK,
              "AI_AUTO 工具自主调用放行");
    }

    /* 2. USER_ONLY 拦截测试（AI 调用即使伪造确认令牌也必须拒绝） */
    const char* user_only_tools[] = {
        "skill_delete_all", "net_wifi_config", "bt_pair_config",
        "pin_lock_config", "privacy_config_write", "usb_msc_toggle",
        "device_reboot", "factory_reset", "raw_hw_access",
        "gallery.delete", "music.set_playlist"
    };
    for (size_t i = 0; i < sizeof(user_only_tools) / sizeof(user_only_tools[0]); ++i) {
        bool ok_no_auth = mcp_tool_authorize(user_only_tools[i], MCP_CALLER_AI, NULL, 1000, &v);
        CHECK(!ok_no_auth && !v.allowed && v.tier == TOOL_TIER_USER_ONLY &&
              v.code == MCP_DENY_USER_ONLY && v.reason[0] != '\0',
              "USER_ONLY 工具拦截 AI 调用且返回明确原因");

        mcp_user_auth_t spoof_auth = {true, user_only_tools[i], "tok-123", 500, 2000};
        bool ok_spoof = mcp_tool_authorize(user_only_tools[i], MCP_CALLER_AI, &spoof_auth, 1000, &v);
        CHECK(!ok_spoof && v.code == MCP_DENY_USER_ONLY,
              "USER_ONLY 工具即使附带 AI 令牌也禁止 AI 调用");

        /* 本地物理交互 + 显式用户确认放行 */
        bool ok_local = mcp_tool_authorize(user_only_tools[i], MCP_CALLER_USER_LOCAL, &spoof_auth, 1000, &v);
        CHECK(ok_local && v.allowed && v.code == MCP_AUTH_OK,
              "USER_ONLY 工具在本地显式确认调用下放行");
    }

    /* 3. USER_CONFIRM 分级测试：无令牌拒绝、伪造/不匹配/过期拒绝、带显式确认令牌放行 */
    CHECK(!mcp_tool_authorize("skill_uninstall", MCP_CALLER_AI, NULL, 1000, &v) &&
          v.code == MCP_DENY_CONFIRM_REQUIRED && v.tier == TOOL_TIER_USER_CONFIRM,
          "USER_CONFIRM 无确认令牌被拒绝");

    mcp_user_auth_t unconfirmed = {false, "skill_uninstall", "tok-1", 500, 2000};
    CHECK(!mcp_tool_authorize("skill_uninstall", MCP_CALLER_AI, &unconfirmed, 1000, &v) &&
          v.code == MCP_DENY_CONFIRM_REQUIRED,
          "user_confirmed=false 被拒绝");

    mcp_user_auth_t empty_tok = {true, "skill_uninstall", "", 500, 2000};
    CHECK(!mcp_tool_authorize("skill_uninstall", MCP_CALLER_AI, &empty_tok, 1000, &v) &&
          v.code == MCP_DENY_CONFIRM_REQUIRED,
          "空 token 字符串被拒绝");

    mcp_user_auth_t wildcard_tok = {true, "*", "tok-star", 500, 2000};
    CHECK(!mcp_tool_authorize("skill_uninstall", MCP_CALLER_AI, &wildcard_tok, 1000, &v) &&
          v.code == MCP_DENY_CONFIRM_MISMATCH,
          "通配符 * 令牌被拒绝");

    mcp_user_auth_t wrong_scope = {true, "ota_switch", "tok-ota", 500, 2000};
    CHECK(!mcp_tool_authorize("skill_uninstall", MCP_CALLER_AI, &wrong_scope, 1000, &v) &&
          v.code == MCP_DENY_CONFIRM_MISMATCH,
          "跨工具作用域令牌被拒绝");

    mcp_user_auth_t expired_tok = {true, "skill_uninstall", "tok-exp", 500, 1000};
    CHECK(!mcp_tool_authorize("skill_uninstall", MCP_CALLER_AI, &expired_tok, 1001, &v) &&
          v.code == MCP_DENY_CONFIRM_EXPIRED,
          "过期用户确认令牌被拒绝");

    mcp_user_auth_t valid_tok = {true, "skill_uninstall", "user-confirm-991", 500, 5000};
    CHECK(mcp_tool_authorize("skill_uninstall", MCP_CALLER_AI, &valid_tok, 1000, &v) &&
          v.allowed && v.code == MCP_AUTH_OK,
          "带匹配且未过期的用户显式确认令牌放行");

    /* 4. 高功耗超长震动参数策略 */
    CHECK(mcp_tool_authorize_with_args("vibrate_pulse", MCP_CALLER_AI, NULL, 1000, 1500, &v) &&
          v.allowed,
          "短脉冲震动 (<=2000ms) AI_AUTO 放行");
    CHECK(!mcp_tool_authorize_with_args("vibrate_pulse", MCP_CALLER_AI, NULL, 1000, 8000, &v) &&
          v.code == MCP_DENY_ARG_POLICY,
          "超长高功耗震动 (>2000ms) 无确认令牌被拦截");
    mcp_user_auth_t vib_tok = {true, "vibrate_pulse", "user-vib-ok", 100, 2000};
    CHECK(mcp_tool_authorize_with_args("vibrate_pulse", MCP_CALLER_AI, &vib_tok, 1000, 8000, &v) &&
          v.allowed,
          "超长震动携带用户显式确认令牌放行");

    /* 5. 未知工具默认拒绝 (Fail-Closed) */
    CHECK(!mcp_tool_authorize("unknown_magic_tool", MCP_CALLER_AI, NULL, 1000, &v) &&
          !v.allowed && v.code == MCP_DENY_UNKNOWN_TOOL && v.reason[0] != '\0',
          "未知工具默认拒绝并返回明确原因");
    CHECK(!mcp_tool_authorize("", MCP_CALLER_AI, NULL, 1000, &v) &&
          v.code == MCP_DENY_BAD_ARG,
          "空工具名默认拒绝");
    CHECK(!mcp_tool_authorize(NULL, MCP_CALLER_AI, NULL, 1000, &v) &&
          v.code == MCP_DENY_BAD_ARG,
          "NULL 工具名默认拒绝");

    /* 6. 编译期检查钩子 (hw_linter_check_dsl & build_pipeline_on_reply) */
    char err[200] = {0};
    const char* bad_usb_msc_dsl =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"msc_hack\",\"code\":["
        "{\"op\":\"usb_msc\"},{\"op\":\"out\"}]}";
    CHECK(!hw_linter_check_dsl(bad_usb_msc_dsl, err, sizeof(err)) &&
          strstr(err, "USER_ONLY") != NULL,
          "编译期拦截企图触发 usb_msc 的 DSL 并返回 USER_ONLY 原因");

    const char* bad_unknown_mcp_dsl =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"bad_mcp\",\"code\":["
        "{\"op\":\"mcp_call\",\"tool\":\"format_sd\"},{\"op\":\"out\"}]}";
    CHECK(!hw_linter_check_dsl(bad_unknown_mcp_dsl, err, sizeof(err)) &&
          strstr(err, "未知工具") != NULL,
          "编译期拦截未知 mcp_call 工具");

    const char* confirm_dsl =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"uninstall_one\",\"code\":["
        "{\"op\":\"mcp_call\",\"tool\":\"skill_uninstall\"},{\"op\":\"out\"}]}";
    CHECK(!mcp_tool_check_dsl_json(confirm_dsl, NULL, 1000, err, sizeof(err)),
          "compile-time 扫描未确认的 USER_CONFIRM 工具被拒绝");
    CHECK(mcp_tool_check_dsl_json(confirm_dsl, &valid_tok, 1000, err, sizeof(err)),
          "compile-time 扫描带有效用户确认令牌的 USER_CONFIRM 工具放行");

    /* 接入 build_pipeline_on_reply：包含越权 app_invoke(gallery, delete) 时触发修复态并携带原因 */
    kb_store_t kb;
    kb_store_init(&kb);
    build_pipeline_ctx_t bctx;
    char prompt_buf[1024];
    build_pipeline_start(&bctx, &kb, "帮我删掉相册里所有照片", prompt_buf, sizeof(prompt_buf));
    const char* bad_app_invoke_dsl =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"del_pic\",\"code\":["
        "{\"op\":\"app_invoke\",\"app\":\"gallery\",\"action\":\"delete\"},{\"op\":\"out\"}]}";
    bpipe_state_t bst = build_pipeline_on_reply(&bctx, &kb, bad_app_invoke_dsl);
    CHECK(bst == BPIPE_STATE_REPAIRING && strstr(bctx.last_error, "USER_ONLY") != NULL,
          "build_pipeline 编译期拦截 gallery.delete 并写入 USER_ONLY 拒因");

    /* 7. 运行期分发检查 (app_invoke & SandboxVM) */
    app_invoke_verdict_t av;
    CHECK(app_invoke_check("music", "play", &av) == 1 && av.code == APP_INVOKE_OK,
          "运行期 app_invoke_check 放行 AI_AUTO 动作 music.play");
    CHECK(app_invoke_check("gallery", "delete", &av) == 0 && av.code == APP_INVOKE_DENIED_NOT_FOR_AI,
          "运行期 app_invoke_check 拦截 USER_ONLY 动作 gallery.delete");

    /* 在 SandboxVM 中直接跑一条调用 gallery.delete 的伪造字节码，确保运行期也拦截 */
    SandboxVM vm;
    SandboxVM::Program prog;
    prog.string_count = 2;
    snprintf(prog.strings[0], sizeof(prog.strings[0]), "gallery");
    snprintf(prog.strings[1], sizeof(prog.strings[1]), "delete");
    prog.code[0] = {SandboxVM::OP_LOADC, 0, 0, 0};
    prog.code[1] = {SandboxVM::OP_LOADC, 0, 0, 1};
    prog.code[2] = {SandboxVM::OP_APP_INVOKE, 0, 0, 0};
    prog.code[3] = {SandboxVM::OP_HALT, 0, 0, 0};
    prog.code_len = 4;

    NullHal nhal;
    resource_arbiter_t arb;
    resource_arbiter_init(&arb);
    mock_sink_ctx_t sink_ctx = {0, "", ""};
    SandboxVM::RunCtl ctl;
    ctl.prog = &prog;
    ctl.hal = &nhal;
    ctl.arbiter = &arb;
    ctl.app_invoke_sink = mock_app_sink;
    ctl.app_invoke_user = &sink_ctx;
    SandboxVM::Resume res;
    SandboxVM::StepStatus st = vm.run_slice(res, ctl, 32);
    CHECK(st == SandboxVM::STEP_FAULT && res.fault == SandboxVM::FAULT_NOT_AUTHORIZED &&
          sink_ctx.calls == 0,
          "SandboxVM 运行期拦截 gallery.delete 报 FAULT_NOT_AUTHORIZED 且不调用 sink");

    /* 合法的 music.play 在 SandboxVM 中放行并送达 sink */
    snprintf(prog.strings[0], sizeof(prog.strings[0]), "music");
    snprintf(prog.strings[1], sizeof(prog.strings[1]), "play");
    SandboxVM::Resume res2;
    SandboxVM::StepStatus st2 = vm.run_slice(res2, ctl, 32);
    CHECK(st2 == SandboxVM::STEP_DONE && sink_ctx.calls == 1 &&
          strcmp(sink_ctx.last_app, "music") == 0 && strcmp(sink_ctx.last_act, "play") == 0,
          "SandboxVM 运行期放行 music.play 并送达 sink");

    /* 8. AI 提示词权限边界同步检查 */
    CHECK(strstr(ai_prompts::SYSTEM_DSL, "AI_AUTO") != NULL &&
          strstr(ai_prompts::SYSTEM_DSL, "USER_ONLY") != NULL &&
          strstr(ai_prompts::SYSTEM_RULE, "USER_ONLY") != NULL,
          "AI 系统提示词已精简同步 AI_AUTO / USER_ONLY 权限边界");

    /* 9. AI 3 档权限模式矩阵测试 (0=极简 MINIMAL, 1=标准 STANDARD, 2=创造 CREATIVE) */
    const char* minimal_ro[] = {
        "sense_read", "sensor_read", "time_read", "time_get",
        "location_read", "battery_read", "memory_read",
        "weather_get", "status_get", "gallery.show"
    };
    for (size_t i = 0; i < sizeof(minimal_ro) / sizeof(minimal_ro[0]); ++i) {
        CHECK(mcp_tool_check_mode(minimal_ro[i], MCP_CALLER_AI, MCP_AI_PERM_MINIMAL),
              "MINIMAL(0) 放行只读感知/时间/位置/电量/记忆查询");
        CHECK(mcp_tool_check_mode(minimal_ro[i], MCP_CALLER_AI, MCP_AI_PERM_STANDARD),
              "STANDARD(1) 放行只读工具");
        CHECK(mcp_tool_check_mode(minimal_ro[i], MCP_CALLER_AI, MCP_AI_PERM_CREATIVE),
              "CREATIVE(2) 放行只读工具");
    }

    const char* minimal_blocked_ctrl[] = {
        "led_fx", "vibrate_pulse", "canvas_draw", "music.play",
        "backlight_set", "hid_input", "ai_draw", "wifi_add_profile"
    };
    for (size_t i = 0; i < sizeof(minimal_blocked_ctrl) / sizeof(minimal_blocked_ctrl[0]); ++i) {
        CHECK(!mcp_tool_check_mode(minimal_blocked_ctrl[i], MCP_CALLER_AI, MCP_AI_PERM_MINIMAL),
              "MINIMAL(0) 拒绝所有外设控制/画布/自编程/Wi-Fi 添加工具");
    }

    /* STANDARD(1)：AI_AUTO 放行，USER_CONFIRM 无令牌拒绝（含 wifi_add_profile），USER_ONLY 拒绝 */
    CHECK(mcp_tool_check_mode("led_fx", MCP_CALLER_AI, MCP_AI_PERM_STANDARD),
          "STANDARD(1) 放行 AI_AUTO 外设灯效");
    CHECK(!mcp_tool_check_mode("wifi_add_profile", MCP_CALLER_AI, MCP_AI_PERM_STANDARD),
          "STANDARD(1) 无确认令牌拒绝 wifi_add_profile");
    CHECK(!mcp_tool_check_mode("skill_uninstall", MCP_CALLER_AI, MCP_AI_PERM_STANDARD),
          "STANDARD(1) 无确认令牌拒绝 USER_CONFIRM");
    mcp_user_auth_t wifi_tok = {true, "wifi_add_profile", "tok-wifi-1", 500, 5000};
    CHECK(mcp_tool_authorize_mode("wifi_add_profile", MCP_CALLER_AI, MCP_AI_PERM_STANDARD,
                                  &wifi_tok, 1000, 0, &v) && v.allowed,
          "STANDARD(1) 携带有效确认令牌放行 wifi_add_profile");

    /* CREATIVE(2)：放行所有 AI_AUTO + USER_CONFIRM（含 wifi_add_profile 与长震动），但全部 USER_ONLY 仍严格 Fail-Closed */
    const char* creative_confirm_tools[] = {
        "wifi_add_profile", "skill_uninstall", "vibrate_long",
        "outbound_share", "web_auth_call", "ota_switch", "config_privacy_write"
    };
    for (size_t i = 0; i < sizeof(creative_confirm_tools) / sizeof(creative_confirm_tools[0]); ++i) {
        CHECK(mcp_tool_check_mode(creative_confirm_tools[i], MCP_CALLER_AI, MCP_AI_PERM_CREATIVE),
              "CREATIVE(2) 对 AI 开放 USER_CONFIRM 工具（含 wifi_add_profile）");
    }
    CHECK(mcp_tool_authorize_mode("vibrate_pulse", MCP_CALLER_AI, MCP_AI_PERM_CREATIVE,
                                  NULL, 1000, 5000, &v) && v.allowed,
          "CREATIVE(2) 放行长震动参数");

    for (size_t i = 0; i < sizeof(user_only_tools) / sizeof(user_only_tools[0]); ++i) {
        CHECK(!mcp_tool_check_mode(user_only_tools[i], MCP_CALLER_AI, MCP_AI_PERM_CREATIVE),
              "CREATIVE(2) 依然严格拒绝全部 USER_ONLY 工具");
        mcp_user_auth_t spoof_c = {true, user_only_tools[i], "tok-creative-spoof", 500, 2000};
        CHECK(!mcp_tool_authorize_mode(user_only_tools[i], MCP_CALLER_AI, MCP_AI_PERM_CREATIVE,
                                       &spoof_c, 1000, 0, &v) &&
              !v.allowed && v.code == MCP_DENY_USER_ONLY,
              "CREATIVE(2) 即使伪造令牌也绝不放行 USER_ONLY 工具");
    }
    CHECK(!mcp_tool_check_mode("unknown_magic_tool", MCP_CALLER_AI, MCP_AI_PERM_CREATIVE),
          "CREATIVE(2) 未知工具依然 Fail-Closed 拒绝");
    CHECK(!mcp_tool_check_mode("sensor_read", MCP_CALLER_AI, 99),
          "无效 ai_perm_mode Fail-Closed 拒绝");

    /* 10. 新增硬件控制工具 × 三档权限矩阵 + DSL/VM 模式透传 */
    const char* new_ai_auto_tools[] = { "haptic_pattern", "rgb_led_set" };
    for (size_t i = 0; i < sizeof(new_ai_auto_tools) / sizeof(new_ai_auto_tools[0]); ++i) {
        CHECK(!mcp_tool_check_mode(new_ai_auto_tools[i], MCP_CALLER_AI, MCP_AI_PERM_MINIMAL),
              "MINIMAL(0) 拒绝新增主动硬件控制 (haptic_pattern/rgb_led_set)");
        CHECK(mcp_tool_check_mode(new_ai_auto_tools[i], MCP_CALLER_AI, MCP_AI_PERM_STANDARD),
              "STANDARD(1) 放行 AI_AUTO 新增硬件控制 (haptic_pattern/rgb_led_set)");
        CHECK(mcp_tool_check_mode(new_ai_auto_tools[i], MCP_CALLER_AI, MCP_AI_PERM_CREATIVE),
              "CREATIVE(2) 放行 AI_AUTO 新增硬件控制");
    }

    const char* new_confirm_tools[] = {
        "display_brightness", "audio_control", "imu_mode_set", "baro_calibrate"
    };
    for (size_t i = 0; i < sizeof(new_confirm_tools) / sizeof(new_confirm_tools[0]); ++i) {
        const char* t = new_confirm_tools[i];
        CHECK(!mcp_tool_check_mode(t, MCP_CALLER_AI, MCP_AI_PERM_MINIMAL),
              "MINIMAL(0) 拒绝 USER_CONFIRM 硬件工具");
        CHECK(!mcp_tool_check_mode(t, MCP_CALLER_AI, MCP_AI_PERM_STANDARD),
              "STANDARD(1) 无令牌拒绝 USER_CONFIRM 硬件工具");
        mcp_user_auth_t tok_n = {true, t, "tok-hw-confirm", 500, 5000};
        CHECK(mcp_tool_authorize_mode(t, MCP_CALLER_AI, MCP_AI_PERM_STANDARD,
                                      &tok_n, 1000, 0, &v) && v.allowed,
              "STANDARD(1) 携带显式令牌放行 USER_CONFIRM 硬件工具");
        CHECK(mcp_tool_check_mode(t, MCP_CALLER_AI, MCP_AI_PERM_CREATIVE),
              "CREATIVE(2) 自动放行 USER_CONFIRM 硬件工具");
    }

    /* 编译期 DSL 与运行期 VM 的 ai_perm_mode 透传检查 */
    const char* dsl_led = "{\"app_id\":\"t_led\",\"code\":[{\"op\":\"led_set\",\"color\":[0,255,0]}]}";
    CHECK(!mcp_tool_check_dsl_json_mode(dsl_led, MCP_AI_PERM_MINIMAL, NULL, 0, err, sizeof(err)),
          "DSL 扫描在 MINIMAL(0) 拦截硬件灯效");
    CHECK(mcp_tool_check_dsl_json_mode(dsl_led, MCP_AI_PERM_STANDARD, NULL, 0, err, sizeof(err)),
          "DSL 扫描在 STANDARD(1) 放行安全灯效");
    const char* dsl_bright = "{\"app_id\":\"t_br\",\"code\":[{\"op\":\"display_brightness\",\"brightness\":120}]}";
    CHECK(!mcp_tool_check_dsl_json_mode(dsl_bright, MCP_AI_PERM_STANDARD, NULL, 0, err, sizeof(err)),
          "DSL 扫描在 STANDARD(1) 无令牌拦截 display_brightness");
    CHECK(mcp_tool_check_dsl_json_mode(dsl_bright, MCP_AI_PERM_CREATIVE, NULL, 0, err, sizeof(err)),
          "DSL 扫描在 CREATIVE(2) 放行 display_brightness");

    /* SandboxVM 运行期 ai_perm_mode=MINIMAL 拦截非只读 app_invoke (music.play) */
    snprintf(prog.strings[0], sizeof(prog.strings[0]), "music");
    snprintf(prog.strings[1], sizeof(prog.strings[1]), "play");
    ctl.ai_perm_mode = MCP_AI_PERM_MINIMAL;
    sink_ctx.calls = 0;
    SandboxVM::Resume res3;
    SandboxVM::StepStatus st3 = vm.run_slice(res3, ctl, 32);
    CHECK(st3 == SandboxVM::STEP_FAULT && res3.fault == SandboxVM::FAULT_NOT_AUTHORIZED &&
          sink_ctx.calls == 0,
          "SandboxVM 运行期 MINIMAL(0) 拦截 music.play 报 FAULT_NOT_AUTHORIZED");

    printf("========================================\n");
    printf("结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("========================================\n");
    return (s_fail == 0) ? 0 : 1;
}
