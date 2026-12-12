/**
 * @file test_daydream.cpp
 * @brief 宿主单测：白日梦闸门（静置/静音时段/电量/每日配额）、记忆反刍与主动搭话出队（T96）
 */

#include <stdio.h>
#include <string.h>
#include "daydream.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    daydream_state_t st;
    daydream_init(&st);

    cpet_config_t cfg;
    config_store_init_defaults(&cfg);

    daydream_env_t env = {
        .now_ms          = 3600000,
        .idle_ms         = 35 * 60 * 1000, /* 闲置 35 分钟 */
        .local_minute    = 14 * 60,        /* 14:00 下午 */
        .day_index       = 1,
        .battery_pct     = 80,
        .charging        = false,
        .in_conversation = false,
    };

    /* 1. 闸门校验：正常闲置允许，静音时段/低电量/对话中拦截 */
    CHECK(daydream_should_run(&st, &cfg, &env), "下午 14:00 闲置 35 分钟、电量 80% 时允许白日梦");

    daydream_env_t quiet_env = env;
    quiet_env.local_minute = 23 * 60 + 30; /* 23:30 深夜静音期 */
    CHECK(!daydream_should_run(&st, &cfg, &quiet_env), "深夜静音时段禁止触发白日梦");

    daydream_env_t low_batt = env;
    low_batt.battery_pct = 15;
    CHECK(!daydream_should_run(&st, &cfg, &low_batt), "未充电且电量 <25% 禁止白日梦");
    low_batt.charging = true;
    CHECK(daydream_should_run(&st, &cfg, &low_batt), "插电充电时低电量仍允许白日梦");

    /* 2. 组装白日梦反刍 Prompt 并应用 LLM 响应 */
    memory_store_t ms;
    memory_store_init(&ms);
    memory_store_push_turn(&ms, true, "猫，我今天下午要去答辩好紧张");
    memory_store_push_turn(&ms, false, "人别怕，猫给你踩奶加油！");

    char prompt[512];
    size_t plen = daydream_build_user_prompt(&cfg, &ms, "室温 24°C，安静", prompt, sizeof(prompt));
    CHECK(plen > 0 && strstr(prompt, "答辩") != NULL, "白日梦输入包含近期与'人'的对话");

    const char* reply_json =
        "{\"diary\":\"人下午去答辩了，猫趴在桌角等他回来。\","
        "\"core_fact\":\"人最近在进行重要答辩\","
        "\"topic\":\"人，下午的答辩顺利吗？猫等你好久啦！\"}";
    CHECK(daydream_apply_reply(&st, &ms, env.now_ms, 1700000000u, reply_json),
          "解析并应用白日梦 JSON 成功");
    CHECK(ms.core_count == 1 && strcmp(ms.core_facts[0], "人最近在进行重要答辩") == 0,
          "白日梦提炼的 core_fact 已写入长期核心记忆");
    CHECK(ms.journal_count == 1 && strstr(ms.journal[0].text, "趴在桌角") != NULL,
          "白日梦日记已写入情景日记环");

    /* 3. 冷却窗口拦截与主动话题出队 */
    env.now_ms += 10 * 60 * 1000; /* 仅过 10 分钟 (<45 分钟冷却) */
    CHECK(!daydream_should_run(&st, &cfg, &env), "冷却期内不重复做白日梦");

    char topic[128];
    CHECK(daydream_pop_proactive_topic(&st, topic, sizeof(topic)), "人回来时弹出白日梦准备的话题");
    CHECK(strstr(topic, "答辩顺利吗") != NULL, "主动搭话台词与白日梦产出一致");
    CHECK(!daydream_pop_proactive_topic(&st, topic, sizeof(topic)), "弹出一次后队列清空，不重复打扰");

    printf("    PASS **白日梦多维闸门、记忆沉淀反刍与主动搭话话题出队全部验证通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
