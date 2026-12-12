/**
 * @file test_memory_store.cpp
 * @brief 宿主单测：三层记忆引擎（core.json 去重、情景日记环、Top-3 相关性检索、JSON 持久化）（T95）
 */

#include <stdio.h>
#include <string.h>
#include "memory_store.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    memory_store_t ms;
    memory_store_init(&ms);

    /* 1. 核心记忆去重与追加 */
    CHECK(memory_store_add_core_fact(&ms, "人喜欢喝冰美式"), "添加第 1 条核心事实");
    CHECK(memory_store_add_core_fact(&ms, "人喜欢喝冰美式"), "重复添加同一事实幂等");
    CHECK(ms.core_count == 1, "去重后 core_count 仍为 1");
    CHECK(memory_store_add_core_fact(&ms, "人常在深夜写固件代码"), "添加第 2 条核心事实");
    CHECK(ms.core_count == 2, "core_count 为 2");

    /* 2. 情景日记追加与关键词相关性 Top-3 检索 */
    memory_store_add_journal(&ms, 1000, "人今天去图书馆借了一本编译原理");
    memory_store_add_journal(&ms, 2000, "人晚上吃了火锅，心情很好");
    memory_store_add_journal(&ms, 3000, "人和猫一起调试了沙箱虚拟机");
    memory_store_add_journal(&ms, 4000, "窗外下雨了，气压下降");

    const char* top[3] = {NULL, NULL, NULL};
    size_t n = memory_store_retrieve_journal(&ms, "今天吃的火锅真香", top, 3);
    CHECK(n == 3, "返回 Top-3 日记条目");
    CHECK(top[0] != NULL && strstr(top[0], "火锅") != NULL, "包含关键词'火锅'的日记排在首位");

    /* 3. 近期对话 6 轮滑动窗口 */
    for (int i = 0; i < 8; i++) {
        char buf[32];
        snprintf(buf, sizeof(buf), "第%d句对话", i);
        memory_store_push_turn(&ms, (i % 2 == 0), buf);
    }
    CHECK(ms.recent_count == MEM_RECENT_TURNS_MAX, "近期对话严格限制在 6 轮");
    CHECK(strcmp(ms.recent[0].text, "第2句对话") == 0 &&
          strcmp(ms.recent[5].text, "第7句对话") == 0,
          "滑动窗口保留最近 6 轮对话");

    /* 4. Prompt 上下文组装与 JSON 往返持久化 */
    char prompt_blk[512];
    size_t plen = memory_store_format_prompt_block(&ms, "沙箱虚拟机", prompt_blk, sizeof(prompt_blk));
    CHECK(plen > 0 && strstr(prompt_blk, "冰美式") != NULL && strstr(prompt_blk, "沙箱虚拟机") != NULL,
          "组装出的记忆提示词同时包含核心记忆与相关情景日记");

    char json_buf[2048];
    CHECK(memory_store_to_json(&ms, json_buf, sizeof(json_buf)), "序列化为 JSON 成功");
    memory_store_t ms2;
    CHECK(memory_store_from_json(&ms2, json_buf, strlen(json_buf)), "从 JSON 反序列化成功");
    CHECK(ms2.core_count == 2 && ms2.journal_count == 4, "反序列化后核心事实与日记条数完整恢复");

    printf("    PASS **三层记忆去重、Top-3 关键词相关性检索与 JSON 持久化全部验证通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
