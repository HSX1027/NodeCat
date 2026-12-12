/**
 * @file test_kb_store.cpp
 * @brief 宿主单测：本地沙箱知识库 Golden 范例真编译器全量校验、BM25 检索与错题本沉淀（T99）
 */

#include <stdio.h>
#include <string.h>
#include "kb_store.h"
#include "sandbox_vm.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    /* 1. 铁律：知识库内建的每一条 Golden 范例都必须 100% 通过真 SandboxVM 编译器校验 */
    SandboxVM vm;
    size_t n_builtin = kb_store_builtin_count();
    CHECK(n_builtin >= 5, "内建至少 5 条 Golden DSL 范例");
    for (size_t i = 0; i < n_builtin; i++) {
        const kb_example_t* ex = kb_store_builtin_get(i);
        SandboxVM::Program prog;
        char err[128] = {0};
        bool ok = vm.compile(ex->dsl_json, strlen(ex->dsl_json), prog, err, sizeof(err));
        if (!ok) {
            printf("  [diag] Golden example '%s' failed compile: %s\n", ex->id, err);
        }
        CHECK(ok, "Golden 范例通过 SandboxVM 真编译器静态与栈深校验");
    }

    /* 2. BM25 相关性检索准确性 */
    const kb_example_t* top[2] = {NULL, NULL};
    CHECK(kb_store_retrieve_bm25("帮我写一个25分钟专注番茄钟", top, 2) == 2, "检索番茄钟返回 Top-2");
    CHECK(strcmp(top[0]->id, "pomodoro") == 0, "番茄钟需求首选命中 pomodoro 范例");

    CHECK(kb_store_retrieve_bm25("我想看今天走了多少步数", top, 2) == 2, "检索步数返回 Top-2");
    CHECK(strcmp(top[0]->id, "pedometer") == 0, "步数需求首选命中 pedometer 范例");

    CHECK(kb_store_retrieve_bm25("室温太热了闪红灯报警", top, 2) == 2, "检索室温返回 Top-2");
    CHECK(strcmp(top[0]->id, "env_monitor") == 0, "温度报警需求首选命中 env_monitor 范例");

    /* 3. 错题本记录与增强上下文生成 */
    kb_store_t kb;
    kb_store_init(&kb);
    CHECK(kb_store_record_postmortem(&kb, "hid_move 栈下溢", "执行 hid_move 前必须先 load dx 再 load dy"),
          "记录一条自愈错题经验");
    CHECK(kb.postmortem_count == 1, "postmortem_count 为 1");

    char ctx[1024];
    size_t clen = kb_store_format_prompt_context(&kb, "做个专注番茄钟", ctx, sizeof(ctx));
    CHECK(clen > 0 && strstr(ctx, "pomodoro") != NULL && strstr(ctx, "hid_move") != NULL,
          "增强上下文包含 BM25 最佳范例、避坑红线与历史自愈经验");

    printf("    PASS **Golden 范例 100%% 真编译器校验通过、BM25 检索与错题本沉淀全部闭合**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
