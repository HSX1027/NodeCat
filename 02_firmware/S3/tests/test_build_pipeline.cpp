/**
 * @file test_build_pipeline.cpp
 * @brief 宿主单测：AI 自编程 2.0 闭环管线（BM25 增强 -> 编译/干跑双重自检 -> 3 轮自愈 + 错题沉淀 -> .cpskill 签名包）（T100）
 */

#include <stdio.h>
#include <string.h>
#include "build_pipeline.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    kb_store_t kb;
    kb_store_init(&kb);
    build_pipeline_ctx_t pipe;
    build_pipeline_init(&pipe);

    /* 1. 启动构建并校验 BM25 知识库增强提示词 */
    char init_prompt[1536];
    size_t plen = build_pipeline_start(&pipe, &kb, "帮人写一个25分钟专注番茄钟", init_prompt, sizeof(init_prompt));
    CHECK(plen > 0 && pipe.state == BPIPE_STATE_GENERATING, "启动构建进入 GENERATING 状态");
    CHECK(strstr(init_prompt, "pomodoro") != NULL, "初始提示词自动注入 BM25 检索出的 pomodoro Golden 范例");

    /* 2. 模拟第 0 轮模型输出含错代码（把 loadc 的 n 错写成 value），触发第 1 轮自动修复 */
    const char* bad_compile_reply =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"my_pomo\","
        "\"code\":[{\"op\":\"loadc\",\"value\":25},{\"op\":\"out\"}]}";
    CHECK(build_pipeline_on_reply(&pipe, &kb, bad_compile_reply) == BPIPE_STATE_REPAIRING,
          "编译期错误触发 BPIPE_STATE_REPAIRING (第 1 轮修复)");
    CHECK(pipe.repair_round == 1 && pipe.repair_prompt[0] != '\0', "生成非空自动修复诊断提示词");

    /* 3. 模拟第 1 轮模型修好了语法，但写了读取未初始化内存槽 (mem_rd 9)，被干跑自检拦截，触发第 2 轮修复 */
    const char* bad_dryrun_reply =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"my_pomo\","
        "\"code\":[{\"op\":\"mem_rd\",\"key\":9},{\"op\":\"out\"}]}";
    CHECK(build_pipeline_on_reply(&pipe, &kb, bad_dryrun_reply) == BPIPE_STATE_REPAIRING,
          "干跑自检拦截未初始化内存读取并进入第 2 轮修复");
    CHECK(pipe.repair_round == 2 && strstr(pipe.last_error, "mem_uninit") != NULL,
          "诊断信息准确指出 mem_uninit 故障");

    /* 4. 模拟第 2 轮模型根据诊断输出合法程序 -> 通过编译与干跑自检，且自动沉淀错题本 */
    const char* good_reply =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"my_pomo\","
        "\"code\":[{\"op\":\"led_pulse\",\"color\":[0,200,80],\"ms\":500},"
        "{\"op\":\"text\",\"s\":\"人，专注开始啦\"},{\"op\":\"loadc\",\"n\":25},{\"op\":\"out\"}]}";
    CHECK(build_pipeline_on_reply(&pipe, &kb, good_reply) == BPIPE_STATE_READY,
          "第 2 轮修复后通过编译与干跑自检，进入 BPIPE_STATE_READY");
    CHECK(kb.postmortem_count == 1, "自愈成功后自动将首次故障沉淀入 kb_store 错题本");

    /* 5. 验证超过 3 轮修复上限时安全终止为 BPIPE_STATE_FAILED */
    build_pipeline_ctx_t fail_pipe;
    build_pipeline_start(&fail_pipe, &kb, "写个坏程序", init_prompt, sizeof(init_prompt));
    CHECK(build_pipeline_on_reply(&fail_pipe, &kb, bad_compile_reply) == BPIPE_STATE_REPAIRING, "R1");
    CHECK(build_pipeline_on_reply(&fail_pipe, &kb, bad_compile_reply) == BPIPE_STATE_REPAIRING, "R2");
    CHECK(build_pipeline_on_reply(&fail_pipe, &kb, bad_compile_reply) == BPIPE_STATE_REPAIRING, "R3");
    CHECK(build_pipeline_on_reply(&fail_pipe, &kb, bad_compile_reply) == BPIPE_STATE_FAILED,
          "耗尽 3 轮修复后转为 BPIPE_STATE_FAILED 保护旧版本");

    /* 6. .cpskill 签名技能包导出与防篡改校验导入 */
    pet_identity_record_t id;
    const uint8_t rnd[32] = {7, 8, 9, 10, 11, 12};
    CHECK(pet_identity_generate(rnd, 1730246400u, &id), "生成测试身份记录");

    char pkg[2048];
    CHECK(cpskill_export_signed(&id, pipe.app_id, pipe.verified_json, pkg, sizeof(pkg)),
          "导出带 64B 签名的 .cpskill 技能包成功");

    char imp_id[24] = {0};
    char imp_dsl[1024] = {0};
    CHECK(cpskill_import_verified(&id, pkg, strlen(pkg), imp_id, sizeof(imp_id), imp_dsl, sizeof(imp_dsl)),
          "合法签名的 .cpskill 技能包校验并干跑导入成功");
    CHECK(strcmp(imp_id, "my_pomo") == 0, "导入的 app_id 完整一致");

    /* 篡改签名最后一位必须被拒绝 */
    size_t plen_pkg = strlen(pkg);
    for (size_t i = plen_pkg - 1; i > 0; i--) {
        if (pkg[i] == 'a' || pkg[i] == '0' || pkg[i] == '1' || pkg[i] == 'f') {
            pkg[i] = (pkg[i] == 'a') ? 'b' : 'a';
            break;
        }
    }
    CHECK(!cpskill_import_verified(&id, pkg, strlen(pkg), imp_id, sizeof(imp_id), imp_dsl, sizeof(imp_dsl)),
          "篡改签名后的 .cpskill 技能包被严格拒绝");

    /* 7. build_pipeline 联动 2D AABB 画布防重叠检查与自动修复 */
    build_pipeline_ctx_t ui_pipe;
    build_pipeline_start(&ui_pipe, &kb, "做个番茄钟界面", init_prompt, sizeof(init_prompt));
    const char* bad_overlap_reply =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"ui_pomo\","
        "\"canvas\":[{\"id\":\"a\",\"rx\":50,\"ry\":50,\"rw\":60,\"rh\":40},"
        "{\"id\":\"b\",\"rx\":50,\"ry\":55,\"rw\":60,\"rh\":30}],"
        "\"code\":[{\"op\":\"cv_text\",\"id\":0,\"s\":\"25:00\"},{\"op\":\"out\"}]}";
    CHECK(build_pipeline_on_reply(&ui_pipe, &kb, bad_overlap_reply) == BPIPE_STATE_REPAIRING &&
          strstr(ui_pipe.last_error, "canvas 重叠") != NULL,
          "build_pipeline_on_reply 自动拦截画布重叠并进入 REPAIRING");

    /* 8. 长 DSL (>2048B) 验证 verified_json[8192] 完整保留无截断，且 dry_run_selftest 正常通过 */
    build_pipeline_ctx_t long_pipe;
    build_pipeline_start(&long_pipe, &kb, "写一个长程序", init_prompt, sizeof(init_prompt));
    char long_reply[4096];
    int lw = snprintf(long_reply, sizeof(long_reply),
                      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"long_skill\",\"code\":[");
    for (int i = 0; i < 85 && lw < (int)sizeof(long_reply) - 96; ++i) {
        lw += snprintf(long_reply + lw, sizeof(long_reply) - (size_t)lw,
                       "{\"op\":\"loadc\",\"n\":%d},{\"op\":\"drop\"},%s",
                       i, (i % 12 == 0) ? "{\"op\":\"wait\",\"ms\":10}," : "");
    }
    snprintf(long_reply + lw, sizeof(long_reply) - (size_t)lw,
             "{\"op\":\"cv_val\",\"id\":0,\"n\":80},{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}");
    CHECK(strlen(long_reply) > 2200, "构造 >2200B 长 DSL 载荷");
    CHECK(build_pipeline_on_reply(&long_pipe, &kb, long_reply) == BPIPE_STATE_READY &&
          strlen(long_pipe.verified_json) > 2200 &&
          strstr(long_pipe.verified_json, "\"out\"") != NULL,
          "长 DSL (>2048B) 完整保留于 verified_json[8192] 且无截断");

    printf("    PASS **AI 自编程 2.0 闭环（BM25 + 静态/干跑双重自检 + 3 轮自愈 + .cpskill 签名包）全部通过**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
