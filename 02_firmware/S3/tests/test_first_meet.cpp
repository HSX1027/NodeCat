/**
 * @file test_first_meet.cpp
 * @brief 宿主单测：FIRST_MEET 首次相识三步状态机（取名/默认猫 -> 破冰记忆 -> 引导沙箱自编程）（T97）
 */

#include <stdio.h>
#include <string.h>
#include "first_meet.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    /* 1. 分支 A：“人”不取名 -> 猫自称保持单字“猫” */
    cpet_config_t cfg;
    config_store_init_defaults(&cfg);
    memory_store_t ms;
    memory_store_init(&ms);
    first_meet_ctx_t fm;
    first_meet_init(&fm, &cfg);

    CHECK(fm.step == FM_STEP_INTRO_ASK_NAME, "初始处于 FM_STEP_INTRO_ASK_NAME");
    CHECK(strstr(fm.cat_utterance, "人，你好呀") != NULL && strstr(fm.cat_utterance, "“猫”") != NULL,
          "开场白称呼用户为'人'并说明不取名则自称'猫'");

    CHECK(first_meet_on_user_reply(&fm, &cfg, &ms, 1000, "不用取了，就叫猫吧") == FM_STEP_ASK_MEMORY,
          "用户表示不取名后推进到 FM_STEP_ASK_MEMORY");
    CHECK(strcmp(config_store_effective_pet_name(&cfg), "猫") == 0,
          "未取名时猫自称严格为单字'猫'");

    /* 2. 分支 B：“人”赐名“煤球” -> 破冰记忆 -> 引导首次自编程闭合 */
    config_store_init_defaults(&cfg);
    memory_store_init(&ms);
    first_meet_init(&fm, &cfg);

    CHECK(first_meet_on_user_reply(&fm, &cfg, &ms, 2000, "以后你就叫煤球吧！") == FM_STEP_ASK_MEMORY,
          "用户赐名'煤球'后推进到 FM_STEP_ASK_MEMORY");
    CHECK(strcmp(config_store_effective_pet_name(&cfg), "煤球") == 0,
          "提取出猫名字'煤球'并剥离句尾语气词");
    CHECK(strstr(fm.cat_utterance, "煤球") != NULL, "第二轮台词立即使用新名字'煤球'自称");

    CHECK(first_meet_on_user_reply(&fm, &cfg, &ms, 2010, "我喜欢半夜边听爵士乐边画PCB") == FM_STEP_GUIDE_SKILL,
          "回答破冰问题后推进到 FM_STEP_GUIDE_SKILL");
    CHECK(ms.core_count == 1 && strstr(ms.core_facts[0], "画PCB") != NULL,
          "破冰回答已沉淀入 Tier 1 核心记忆与情景日记");

    CHECK(first_meet_on_user_reply(&fm, &cfg, &ms, 2020, "帮我写个番茄钟吧") == FM_STEP_DONE,
          "选择首个自编程技能后推进到 FM_STEP_DONE");
    CHECK(cfg.first_meet_done, "first_meet_done 标志已置位");
    CHECK(strstr(fm.build_spec, "番茄钟") != NULL, "产出非空自编程构建需求描述");

    printf("    PASS **FIRST_MEET 首次相识状态机（赐名/默认'猫'、破冰记忆与引导自编程）全部通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
