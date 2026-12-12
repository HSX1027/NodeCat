/**
 * @file build_pipeline.cpp
 * @brief AI 沙箱自编程 2.0 闭环管线实现（BM25 增强 + 静态/干跑双重自检 + 3 轮自动修复 + .cpskill 签名包）
 */

#include "build_pipeline.h"
#include "build_payload.h"
#include "ai_prompts.h"
#include "utf8_safe.h"
#include "hw_self_awareness.h"
#include "sandbox_vm.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define CPET_EXT_BSS EXT_RAM_BSS_ATTR
#else
#include "esp_attr.h"
#define CPET_EXT_BSS
#endif
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

/* 干跑自检专用无副作用 HAL：拦截除零、未初始化槽读取与紧循环，不触碰真实外设 */
namespace {
class DryRunHal : public HardwareHal {
public:
    void led_set(uint32_t) override {}
    void led_flash(uint32_t, uint16_t, uint16_t) override {}
    void led_pulse(uint32_t, uint16_t) override {}
    void beep(uint16_t, uint16_t) override {}
    void ui_page(UiPage) override {}
    void ui_face(Face) override {}
    void ui_text(const char*) override {}
    void a2dp_mute(bool) override {}
    void a2dp_volume(uint8_t) override {}
    void mp3_control(Mp3Cmd) override {}
    void backlight(uint8_t) override {}
    void timer_set(const char*, uint32_t) override {}
    void system_action(SystemAction) override {}
    int32_t sensor_read(SensorId) override { return 25; }
    int32_t input_read(InputSrc) override { return 0; }
    void notify(uint32_t) override {}
    bool media_fetch(const char*, uint8_t, const char*) override { return true; }
    int meme_show(int, int, uint16_t, int, int* out_status) override {
        if (out_status) *out_status = MEME_SHOW_STATUS_OK;
        return 1;
    }
};
} // namespace

void build_pipeline_init(build_pipeline_ctx_t* ctx) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->state = BPIPE_STATE_IDLE;
    ctx->ai_perm_mode = 1u;
}

size_t build_pipeline_start(build_pipeline_ctx_t* ctx,
                            const kb_store_t* kb,
                            const char* user_spec,
                            char* out_initial_prompt,
                            size_t cap) {
    if (!ctx || !user_spec || !out_initial_prompt || cap == 0) return 0;
    build_pipeline_init(ctx);
    ctx->state = BPIPE_STATE_GENERATING;
    cpet_utf8_safe_copy(ctx->user_spec, sizeof(ctx->user_spec), user_spec);

    char kb_ctx[768];
    kb_store_format_prompt_context(kb, user_spec, kb_ctx, sizeof(kb_ctx));

    int n = snprintf(out_initial_prompt, cap,
                     "用户(“人”)需求：%s\n%s\n请严格输出符合 schema 的 JSON 程序。",
                     user_spec, kb_ctx);
    if (n < 0) {
        out_initial_prompt[0] = '\0';
        return 0;
    }
    return cpet_utf8_sanitize_inplace(out_initial_prompt, true);
}

/* 对通过编译的 DSL 程序执行 64 步沙箱干跑，提前拦截运行期除零、未初始化读取或无 wait 紧循环 */
static bool dry_run_selftest(const char* dsl_json, uint8_t ai_perm_mode,
                             char* out_app_id, size_t app_id_cap,
                             char* err, size_t err_cap) {
    static EXT_RAM_BSS_ATTR SandboxVM s_vm;
    static EXT_RAM_BSS_ATTR SandboxVM::Program s_prog;
    if (!s_vm.compile_mode(dsl_json, strlen(dsl_json), s_prog, ai_perm_mode, err, err_cap)) {
        return false;
    }
    if (out_app_id && app_id_cap > 0) {
        cpet_utf8_safe_copy(out_app_id, app_id_cap, s_prog.app_id[0] ? s_prog.app_id : "skill");
    }

    DryRunHal hal;
    SandboxVM::RunCtl ctl;
    ctl.prog = &s_prog;
    ctl.hal  = &hal;
    ctl.ai_perm_mode = ai_perm_mode;
    static CPET_EXT_BSS SandboxVM::Resume s_dry_res;
    memset(&s_dry_res, 0, sizeof(s_dry_res));
    s_dry_res.fault_slot = -1;
    s_dry_res.budget     = SandboxVM::INSN_BUDGET;
    s_dry_res.rng        = 0x12345678u;

    SandboxVM::StepStatus st = SandboxVM::STEP_OK;
    int slices_without_wait = 0;
    for (int s = 0; s < 4; s++) {
        uint32_t prev_el = s_dry_res.elapsed_ms;
        st = s_vm.run_slice(s_dry_res, ctl, 32);
        if (st == SandboxVM::STEP_DONE) {
            return true;
        }
        if (st == SandboxVM::STEP_FAULT) {
            if (SandboxVM::fault_is_normal_end(s_dry_res.fault)) {
                return true;
            }
            snprintf(err, err_cap, "干跑自检触发运行期故障: %s (slot=%d)",
                     SandboxVM::fault_name(s_dry_res.fault), (int)s_dry_res.fault_slot);
            utf8_trim_incomplete_tail(err);
            return false;
        }
        if (s_dry_res.elapsed_ms == prev_el) {
            slices_without_wait++;
        } else {
            slices_without_wait = 0;
        }
    }
    if (slices_without_wait >= 4) {
        snprintf(err, err_cap, "干跑自检拦截紧循环：连续 128 条指令无 wait 让出控制权");
        utf8_trim_incomplete_tail(err);
        return false;
    }
    return true;
}

bpipe_state_t build_pipeline_on_reply(build_pipeline_ctx_t* ctx,
                                      kb_store_t* kb,
                                      const char* raw_model_reply) {
    if (!ctx) return BPIPE_STATE_FAILED;

    static EXT_RAM_BSS_ATTR build_payload::Result res;
    bool ok = build_payload::validate_mode(raw_model_reply ? raw_model_reply : "",
                                           "dsl", ctx->ai_perm_mode, res);
    if (ok && res.kind == build_payload::Kind::UNSUPPORTED) {
        ctx->state = BPIPE_STATE_UNSUPPORTED;
        return ctx->state;
    }

    char dry_err[160] = {0};
    if (ok && (res.kind == build_payload::Kind::DSL || res.kind == build_payload::Kind::RULE)) {
        if (!hw_linter_check_dsl_mode(res.json, ctx->ai_perm_mode, dry_err, sizeof(dry_err))) {
            ok = false;
            res.ok = false;
            cpet_utf8_safe_copy(res.error, sizeof(res.error), dry_err);
        }
    }
    if (ok && res.kind == build_payload::Kind::DSL) {
        if (!dry_run_selftest(res.json, ctx->ai_perm_mode, ctx->app_id, sizeof(ctx->app_id),
                              dry_err, sizeof(dry_err))) {
            ok = false;
            res.ok = false;
            cpet_utf8_safe_copy(res.error, sizeof(res.error), dry_err);
        }
    } else if (ok && res.kind == build_payload::Kind::RULE) {
        cpet_utf8_safe_copy(ctx->app_id, sizeof(ctx->app_id), "rule_skill");
    }

    if (ok) {
        snprintf(ctx->verified_json, sizeof(ctx->verified_json), "%.*s",
                 (int)(sizeof(ctx->verified_json) - 1), res.json);
        utf8_trim_incomplete_tail(ctx->verified_json);
        if (ctx->repair_round > 0 && ctx->first_error[0] != '\0' && kb) {
            kb_store_record_postmortem(kb, ctx->first_error, "已按诊断修正指令参数/栈顺序并通过自检");
        }
        ctx->state = BPIPE_STATE_READY;
        return ctx->state;
    }

    /* 编译或干跑失败：记录错误并判断是否还能发起自动修复 */
    cpet_utf8_safe_copy(ctx->last_error, sizeof(ctx->last_error),
                        res.error[0] ? res.error : "未知编译/校验错误");
    if (ctx->first_error[0] == '\0') {
        cpet_utf8_safe_copy(ctx->first_error, sizeof(ctx->first_error), ctx->last_error);
    }

    if (ctx->repair_round >= BUILD_MAX_REPAIR_ROUNDS) {
        ctx->state = BPIPE_STATE_FAILED;
        return ctx->state;
    }

    ctx->repair_round++;
    ctx->state = BPIPE_STATE_REPAIRING;
    build_payload::build_repair_hint(res, ctx->repair_prompt, sizeof(ctx->repair_prompt));
    {
        size_t used = strlen(ctx->repair_prompt);
        if (used + 1u < sizeof(ctx->repair_prompt)) {
            cpet_utf8_safe_copy(ctx->repair_prompt + used,
                                sizeof(ctx->repair_prompt) - used,
                                ai_prompts::DSL_REPAIR_CHECKLIST);
            utf8_trim_incomplete_tail(ctx->repair_prompt);
        }
    }
    return ctx->state;
}

static void bytes_to_hex(const uint8_t* in, size_t n, char* out) {
    static const char* const kHex = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2 + 0] = kHex[(in[i] >> 4) & 0x0Fu];
        out[i * 2 + 1] = kHex[in[i] & 0x0Fu];
    }
    out[n * 2] = '\0';
}

static bool hex_to_bytes(const char* hex, uint8_t* out, size_t n_bytes) {
    if (!hex || strlen(hex) != n_bytes * 2) return false;
    for (size_t i = 0; i < n_bytes; i++) {
        uint8_t hi = 0, lo = 0;
        char c1 = hex[i * 2], c2 = hex[i * 2 + 1];
        if (c1 >= '0' && c1 <= '9') hi = (uint8_t)(c1 - '0');
        else if (c1 >= 'a' && c1 <= 'f') hi = (uint8_t)(c1 - 'a' + 10);
        else if (c1 >= 'A' && c1 <= 'F') hi = (uint8_t)(c1 - 'A' + 10);
        else return false;

        if (c2 >= '0' && c2 <= '9') lo = (uint8_t)(c2 - '0');
        else if (c2 >= 'a' && c2 <= 'f') lo = (uint8_t)(c2 - 'a' + 10);
        else if (c2 >= 'A' && c2 <= 'F') lo = (uint8_t)(c2 - 'A' + 10);
        else return false;

        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

bool cpskill_export_signed(const pet_identity_record_t* id,
                           const char* app_id,
                           const char* dsl_json,
                           char* out_pkg,
                           size_t cap) {
    if (!id || !id->valid || !app_id || !dsl_json || !out_pkg || cap < 128) {
        return false;
    }
    uint8_t sig[CPET_ID_SIG_LEN];
    if (!pet_identity_sign(id, (const uint8_t*)dsl_json, strlen(dsl_json), sig)) {
        return false;
    }
    char sig_hex[CPET_ID_SIG_LEN * 2 + 1];
    bytes_to_hex(sig, CPET_ID_SIG_LEN, sig_hex);

    JsonDocument doc;
    doc["pkg"]      = "cpskill-v1";
    doc["author"]   = id->pet_id;
    doc["app_id"]   = app_id;
    doc["dsl_json"] = dsl_json;
    doc["sig"]      = sig_hex;

    size_t n = serializeJson(doc, out_pkg, cap);
    return (n > 0 && n < cap);
}

bool cpskill_import_verified(const pet_identity_record_t* id,
                             const char* pkg_json,
                             size_t pkg_len,
                             char* out_app_id,
                             size_t app_id_cap,
                             char* out_dsl_json,
                             size_t dsl_cap) {
    if (!id || !id->valid || !pkg_json || pkg_len == 0) return false;
    JsonDocument doc;
    if (deserializeJson(doc, pkg_json, pkg_len) || !doc.is<JsonObject>()) {
        return false;
    }
    if (strcmp(doc["pkg"] | "", "cpskill-v1") != 0) return false;

    const char* app_id   = doc["app_id"]   | "";
    const char* dsl_json = doc["dsl_json"] | "";
    const char* sig_hex  = doc["sig"]      | "";
    if (app_id[0] == '\0' || dsl_json[0] == '\0' || strlen(sig_hex) != CPET_ID_SIG_LEN * 2) {
        return false;
    }

    uint8_t sig[CPET_ID_SIG_LEN];
    if (!hex_to_bytes(sig_hex, sig, CPET_ID_SIG_LEN)) return false;
    if (!pet_identity_verify(id->pubkey, (const uint8_t*)dsl_json, strlen(dsl_json), sig)) {
        return false;
    }

    char err[160] = {0};
    if (!dry_run_selftest(dsl_json, 1u, NULL, 0, err, sizeof(err))) {
        return false;
    }

    if (out_app_id && app_id_cap > 0) cpet_utf8_safe_copy(out_app_id, app_id_cap, app_id);
    if (out_dsl_json && dsl_cap > 0)  {
        snprintf(out_dsl_json, dsl_cap, "%s", dsl_json);
        utf8_trim_incomplete_tail(out_dsl_json);
    }
    return true;
}
