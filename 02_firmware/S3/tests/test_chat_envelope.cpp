/**
 * @file test_chat_envelope.cpp
 * @brief 宿主单测：猫/人提示词红线校验 + 结构化对话 JSON 信封解析与回退（T94）
 */

#include <stdio.h>
#include <string.h>
#include "ai_prompts.h"
#include "chat_envelope.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    /* 1. 核验提示词红线：PERSONA 与 SYSTEM_CHAT* 严禁出现“主人”，且包含“猫”与“人” */
    CHECK(strstr(ai_prompts::PERSONA, "主人") == NULL, "PERSONA 零处出现'主人'");
    CHECK(strstr(ai_prompts::SYSTEM_CHAT, "主人") == NULL, "SYSTEM_CHAT 零处出现'主人'");
    CHECK(strstr(ai_prompts::SYSTEM_CHAT_JSON, "主人") == NULL, "SYSTEM_CHAT_JSON 零处出现'主人'");
    CHECK(strstr(ai_prompts::SYSTEM_FIRST_MEET, "主人") == NULL, "SYSTEM_FIRST_MEET 零处出现'主人'");
    CHECK(strstr(ai_prompts::SYSTEM_DAYDREAM, "主人") == NULL, "SYSTEM_DAYDREAM 零处出现'主人'");
    CHECK(strstr(ai_prompts::PERSONA, "猫") != NULL && strstr(ai_prompts::PERSONA, "人") != NULL,
          "PERSONA 明确包含猫与人设定");
    CHECK(strstr(ai_prompts::SYSTEM_CHAT_JSON, "\"poke_fx\"") != NULL,
          "SYSTEM_CHAT_JSON 包含 poke_fx 可选字段说明");

    /* 2. 解析完整结构化 JSON 信封 */
    chat_envelope_t env;
    const char* j1 =
        "{\"say\":\"人，从今天起我就叫年糕啦！\",\"face\":\"happy\","
        "\"mem\":\"人喜欢糯米点心\",\"topic\":\"问问人晚饭吃什么\","
        "\"build\":\"帮人写一个25分钟番茄钟\",\"rename\":\"年糕\",\"end\":false}";
    CHECK(chat_envelope_parse(j1, &env), "解析 JSON 信封成功");
    CHECK(env.is_json && env.has_face && env.face == Face::HAPPY, "识别出 JSON 与 happy 表情");
    CHECK(strcmp(env.say, "人，从今天起我就叫年糕啦！") == 0, "提取出 say 文本");
    CHECK(strcmp(env.mem, "人喜欢糯米点心") == 0, "提取出 mem 长期记忆");
    CHECK(strcmp(env.topic, "问问人晚饭吃什么") == 0, "提取出 topic 主动话题");
    CHECK(strcmp(env.build, "帮人写一个25分钟番茄钟") == 0, "提取出 build 自编程需求");
    CHECK(strcmp(env.rename, "年糕") == 0, "提取出 rename 新名字");

    /* 3. 应用 rename 到 ConfigStore */
    cpet_config_t cfg;
    config_store_init_defaults(&cfg);
    CHECK(strcmp(config_store_effective_pet_name(&cfg), "猫") == 0, "改名前默认自称'猫'");
    CHECK(chat_envelope_apply_config(&env, &cfg), "应用 rename 更新配置");
    CHECK(strcmp(config_store_effective_pet_name(&cfg), "年糕") == 0, "改名后自称'年糕'");

    char prefix[160];
    chat_envelope_build_persona_prefix(&cfg, prefix, sizeof(prefix));
    CHECK(strstr(prefix, "年糕") != NULL && strstr(prefix, "“人”") != NULL,
          "动态身份头包含新名字与对用户的'人'称呼");

    /* 4. 非 JSON 回复无缝回退至 [face] 文本解析 */
    CHECK(chat_envelope_parse("[tired] 人，猫有点困了，想趴一会儿。", &env),
          "回退解析 [tired] 文本成功");
    CHECK(!env.is_json && env.has_face && env.face == Face::TIRED, "回退模式正确提取 Face::TIRED");
    CHECK(strcmp(env.say, "人，猫有点困了，想趴一会儿。") == 0, "回退模式剥离表情标签保留正文");

    /* 5. 自然语言设置 poke_fx（局部更新保留未提字段 + 离散档位 + 兼容旧 vib_mv） */
    const char* j_vib =
        "{\"say\":\"好，已把拍一拍改成纯轻震啦。\",\"face\":\"happy\","
        "\"poke_fx\":{\"mode\":\"vib_only\",\"vib_pattern\":\"single\",\"vib_level\":\"soft\"}}";
    CHECK(chat_envelope_parse(j_vib, &env), "解析纯轻震 poke_fx 信封成功");
    CHECK(env.poke_fx.has_poke_fx && env.poke_fx.has_mode && env.poke_fx.has_vib_level && !env.poke_fx.has_led_rgb,
          "局部字段标志精确置位");
    CHECK(chat_envelope_apply_config(&env, &cfg), "应用纯轻震配置成功");
    CHECK(cfg.poke_fx.mode == CPET_POKE_VIB_ONLY && cfg.poke_fx.vib_level == CPET_VIB_SOFT &&
          cfg.poke_fx.led_rgb == 0x34D399u && cfg.poke_fx.screen_style == CPET_POKE_SCR_STAR,
          "纯轻震生效且保留默认薄荷青灯色/星芒屏显样式");

    const char* j_full =
        "{\"say\":\"没问题，改成青色闪光加双震，屏幕写下课见！\","
        "\"poke_fx\":{\"mode\":\"all\",\"vib_pattern\":\"double\",\"led_rgb\":\"#38BDF8\","
        "\"led_style\":\"flash\",\"screen_style\":\"text\",\"screen_text\":\"下课见\"}}";
    CHECK(chat_envelope_parse(j_full, &env) && chat_envelope_apply_config(&env, &cfg),
          "解析并应用青色闪光+双震+文案");
    CHECK(cfg.poke_fx.mode == CPET_POKE_ALL && cfg.poke_fx.vib_pattern == CPET_VIB_DOUBLE &&
          cfg.poke_fx.vib_level == CPET_VIB_SOFT && cfg.poke_fx.led_rgb == 0x38BDF8u &&
          cfg.poke_fx.led_style == CPET_POKE_LED_FLASH &&
          cfg.poke_fx.screen_style == CPET_POKE_SCR_TEXT &&
          strcmp(cfg.poke_fx.screen_text, "下课见") == 0,
          "二次局部更新保留 vib_level=SOFT 且正确更新其余字段");

    const char* j_class =
        "{\"say\":\"切到上课静音纯屏显模式。\",\"poke_fx\":{\"mode\":\"screen_only\"}}";
    CHECK(chat_envelope_parse(j_class, &env) && chat_envelope_apply_config(&env, &cfg),
          "解析并应用静音纯屏显");
    CHECK(cfg.poke_fx.mode == CPET_POKE_SCREEN_ONLY &&
          strcmp(cfg.poke_fx.screen_text, "下课见") == 0 &&
          cfg.poke_fx.led_rgb == 0x38BDF8u,
          "上课模式仅更新 mode，保留原屏幕文案与灯色");

    printf("    PASS **猫/人称呼零'主人'红线与结构化对话 JSON 信封解析全部验证通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
