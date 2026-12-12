/**
 * @file first_meet.cpp
 * @brief 首次开机相识向导（FIRST_MEET 状态机）实现
 */

#include "first_meet.h"
#include <stdio.h>
#include <string.h>

static void trim_str(const char* src, char* dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    while (*src && (unsigned char)*src <= 0x20) src++;
    snprintf(dst, cap, "%s", src);
    size_t n = strlen(dst);
    while (n > 0 && (unsigned char)dst[n - 1] <= 0x20) {
        dst[--n] = '\0';
    }
}

/* 剥离常见中文句尾语气词与标点 */
static void strip_trailing_particles(char* s) {
    static const char* const kSuffixes[] = {
        "吧。", "吧！", "吧", "呀。", "呀！", "呀", "啦。", "啦！", "啦",
        "哦", "。", "！", "!", ".", "”", "\"", "’", "'"
    };
    bool changed = true;
    while (changed) {
        changed = false;
        size_t len = strlen(s);
        for (size_t i = 0; i < sizeof(kSuffixes) / sizeof(kSuffixes[0]); i++) {
            size_t slen = strlen(kSuffixes[i]);
            if (len > slen && strcmp(s + len - slen, kSuffixes[i]) == 0) {
                s[len - slen] = '\0';
                changed = true;
                break;
            }
        }
    }
}

bool first_meet_extract_cat_name(const char* user_text, char* out_name, size_t cap) {
    if (!out_name || cap == 0) return false;
    out_name[0] = '\0';
    if (!user_text) return false;

    char buf[128];
    trim_str(user_text, buf, sizeof(buf));
    if (buf[0] == '\0') return false;

    /* 明确拒绝取名或保持“猫”的表达 */
    if (strstr(buf, "不取") != NULL || strstr(buf, "不用") != NULL ||
        strstr(buf, "跳过") != NULL || strstr(buf, "没想好") != NULL ||
        strstr(buf, "就叫猫") != NULL || strcmp(buf, "猫") == 0) {
        return false;
    }

    const char* p = buf;
    static const char* const kPrefixes[] = {
        "以后你就叫", "那你就叫", "你就叫", "叫你", "给你取名叫", "取名叫", "名字叫", "叫"
    };
    for (size_t i = 0; i < sizeof(kPrefixes) / sizeof(kPrefixes[0]); i++) {
        const char* hit = strstr(buf, kPrefixes[i]);
        if (hit != NULL) {
            p = hit + strlen(kPrefixes[i]);
            break;
        }
    }
    while (*p && ((unsigned char)*p <= 0x20 || strncmp(p, "“", 3) == 0 || *p == '"')) {
        if (strncmp(p, "“", 3) == 0) p += 3;
        else p++;
    }

    char cand[64];
    trim_str(p, cand, sizeof(cand));
    strip_trailing_particles(cand);

    if (cand[0] == '\0' || strcmp(cand, "猫") == 0) {
        return false;
    }
    snprintf(out_name, cap, "%s", cand);
    return true;
}

void first_meet_init(first_meet_ctx_t* ctx, const cpet_config_t* cfg) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    if (cfg && cfg->first_meet_done) {
        ctx->step = FM_STEP_DONE;
        snprintf(ctx->cat_utterance, sizeof(ctx->cat_utterance),
                 "人，%s已经准备好陪你啦。", config_store_effective_pet_name(cfg));
        return;
    }
    ctx->step = FM_STEP_INTRO_ASK_NAME;
    snprintf(ctx->cat_utterance, sizeof(ctx->cat_utterance),
             "人，你好呀！我是刚在这台掌机里醒来的小猫。人想给我取个名字吗？如果不取，我就自称“猫”啦。");
}

first_meet_step_t first_meet_on_user_reply(first_meet_ctx_t* ctx,
                                           cpet_config_t* cfg,
                                           memory_store_t* ms,
                                           uint32_t timestamp_sec,
                                           const char* user_text) {
    if (!ctx || !cfg) return FM_STEP_DONE;

    if (ms && user_text && user_text[0]) {
        memory_store_push_turn(ms, true, user_text);
    }

    if (ctx->step == FM_STEP_INTRO_ASK_NAME) {
        char new_name[32];
        if (first_meet_extract_cat_name(user_text, new_name, sizeof(new_name))) {
            config_store_set_pet_name(cfg, new_name);
            snprintf(ctx->cat_utterance, sizeof(ctx->cat_utterance),
                     "好名字，谢谢人！从今天起我就自称“%s”了。人平时最喜欢做什么？告诉%s，%s记在心里。",
                     config_store_effective_pet_name(cfg),
                     config_store_effective_pet_name(cfg),
                     config_store_effective_pet_name(cfg));
        } else {
            config_store_set_pet_name(cfg, "");
            snprintf(ctx->cat_utterance, sizeof(ctx->cat_utterance),
                     "好呀，那我就自称“猫”了。人平时最喜欢做什么或者有什么习惯？告诉猫，猫记在心里。");
        }
        if (ms) {
            memory_store_push_turn(ms, false, ctx->cat_utterance);
        }
        ctx->step = FM_STEP_ASK_MEMORY;
        return ctx->step;
    }

    if (ctx->step == FM_STEP_ASK_MEMORY) {
        const char* cat_name = config_store_effective_pet_name(cfg);
        if (ms && user_text && user_text[0] != '\0') {
            char fact[MEM_FACT_MAX_LEN];
            snprintf(fact, sizeof(fact), "人自述喜好/习惯：%s", user_text);
            memory_store_add_core_fact(ms, fact);
            memory_store_add_journal(ms, timestamp_sec, fact);
        }
        snprintf(ctx->cat_utterance, sizeof(ctx->cat_utterance),
                 "%s记住啦！人，想加计时或传感小工具可去【AI工坊】找我写。现在先试一个吗？（说“不用”跳过）",
                 cat_name);
        if (ms) {
            memory_store_push_turn(ms, false, ctx->cat_utterance);
        }
        ctx->step = FM_STEP_GUIDE_SKILL;
        return ctx->step;
    }

    if (ctx->step == FM_STEP_GUIDE_SKILL) {
        const char* cat_name = config_store_effective_pet_name(cfg);
        char req[128];
        trim_str(user_text, req, sizeof(req));
        const bool skip = (req[0] == '\0' ||
                           strstr(req, "不用") != NULL ||
                           strstr(req, "跳过") != NULL ||
                           strstr(req, "算了") != NULL ||
                           strstr(req, "以后") != NULL ||
                           strstr(req, "不写") != NULL ||
                           strstr(req, "没有") != NULL);
        cfg->first_meet_done = true;
        if (skip) {
            ctx->build_spec[0] = '\0';
            snprintf(ctx->cat_utterance, sizeof(ctx->cat_utterance),
                     "好呀，以后有灵感了随时去【AI 试验工坊】叫%s帮你现场写！", cat_name);
        } else {
            snprintf(ctx->build_spec, sizeof(ctx->build_spec), "%s", req);
            snprintf(ctx->cat_utterance, sizeof(ctx->cat_utterance),
                     "收到！%s这就进沙箱给“人”编写并自检这个技能，稍等一下。", cat_name);
        }
        if (ms) {
            memory_store_push_turn(ms, false, ctx->cat_utterance);
        }
        ctx->step = FM_STEP_DONE;
        return ctx->step;
    }

    return ctx->step;
}
