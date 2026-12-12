/**
 * @file build_pipeline.h
 * @brief AI 沙箱自编程 2.0 闭环管线（BM25 增强 -> 编译+干跑自检 -> 最多 3 轮自动修复 -> 错题沉淀 -> .cpskill 签名包）
 */

#ifndef CPET_BUILD_PIPELINE_H
#define CPET_BUILD_PIPELINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "kb_store.h"
#include "pet_identity.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BUILD_MAX_REPAIR_ROUNDS 3

typedef enum {
    BPIPE_STATE_IDLE        = 0,
    BPIPE_STATE_GENERATING  = 1,  /**< 等待第 0 轮初次生成 */
    BPIPE_STATE_REPAIRING   = 2,  /**< 编译/干跑未通过，正在进行第 1..3 轮自动修复 */
    BPIPE_STATE_READY       = 3,  /**< 编译与干跑自检全部通过，可原子安装 */
    BPIPE_STATE_UNSUPPORTED = 4,  /**< 模型明确返回 {"unsupported":true} */
    BPIPE_STATE_FAILED      = 5,  /**< 耗尽 3 轮修复仍未通过，保持旧版本不损坏 */
} bpipe_state_t;

typedef struct {
    bpipe_state_t state;
    uint8_t       repair_round;        /**< 已执行的修复轮数 (0..BUILD_MAX_REPAIR_ROUNDS) */
    uint8_t       ai_perm_mode;        /**< MCP 三档权限模式 (0=极简, 1=标准, 2=创造) */
    char          app_id[24];
    char          user_spec[192];
    char          first_error[160];    /**< 初次失败原因（修复成功后自动沉淀入 kb_store 错题本） */
    char          last_error[160];     /**< 最近一轮编译或干跑自检诊断 */
    char          repair_prompt[512];  /**< 发给下一轮自动修复的带诊断提示词 */
    char          verified_json[8192]; /**< 通过静态编译与干跑自检的最终 JSON 载荷（对齐 CPET_PAYLOAD_JSON_MAX） */
} build_pipeline_ctx_t;

void build_pipeline_init(build_pipeline_ctx_t* ctx);

/**
 * @brief 启动一次自编程任务，结合 `kb_store_t` 生成带 BM25 Golden 范例的增强用户输入。
 */
size_t build_pipeline_start(build_pipeline_ctx_t* ctx,
                            const kb_store_t* kb,
                            const char* user_spec,
                            char* out_initial_prompt,
                            size_t cap);

/**
 * @brief 处理模型的一轮返回（执行 JSON 提取、静态编译、64 步干跑沙箱自检；若失败则自动组装修复提示词）。
 * @return 当前管线状态 (`BPIPE_STATE_READY` / `BPIPE_STATE_REPAIRING` / `BPIPE_STATE_FAILED` / `BPIPE_STATE_UNSUPPORTED`)
 */
bpipe_state_t build_pipeline_on_reply(build_pipeline_ctx_t* ctx,
                                      kb_store_t* kb,
                                      const char* raw_model_reply);

/**
 * @brief 将已验证的技能导出为带设备身份签名的 `.cpskill` JSON 包。
 */
bool cpskill_export_signed(const pet_identity_record_t* id,
                           const char* app_id,
                           const char* dsl_json,
                           char* out_pkg,
                           size_t cap);

/**
 * @brief 校验并导入 `.cpskill` 技能包（签名篡改或无法通过真编译器校验时一律拒绝）。
 */
bool cpskill_import_verified(const pet_identity_record_t* id,
                             const char* pkg_json,
                             size_t pkg_len,
                             char* out_app_id,
                             size_t app_id_cap,
                             char* out_dsl_json,
                             size_t dsl_cap);

#ifdef __cplusplus
}
#endif

#endif /* CPET_BUILD_PIPELINE_H */
