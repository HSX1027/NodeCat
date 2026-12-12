/**
 * @file first_meet.h
 * @brief 首次开机相识向导（FIRST_MEET 状态机：自我介绍与赐名 -> 破冰记忆 -> 引导沙箱自编程）
 *
 * 严格遵循产品设定：
 *   - 宠物是一只电子小猫，对用户的称呼恒定为“人”（单字）。
 *   - 第一步主动向“人”自我介绍并请“人”为它取名；若“人”表示不取/跳过/就叫猫，则保持默认自称“猫”（单字）。
 *   - 第二步向“人”发起一次破冰提问，将“人”的回答写入三层记忆库 (`memory_store_t`)。
 *   - 第三步引导“人”体验一次 AI 沙箱自编程（例如番茄钟、计步器、桌面呼吸灯或自定义技能），
 *     产出 `out_build_spec` 交由自编程管线编译运行，并将 `cfg->first_meet_done` 置为 `true`。
 */

#ifndef CPET_FIRST_MEET_H
#define CPET_FIRST_MEET_H

#include <stdbool.h>
#include <stddef.h>
#include "config_store.h"
#include "memory_store.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FM_STEP_INTRO_ASK_NAME = 0,  /**< 猫自我介绍并请“人”赐名 */
    FM_STEP_ASK_MEMORY     = 1,  /**< 破冰提问并写入第一条关于“人”的核心记忆 */
    FM_STEP_GUIDE_SKILL    = 2,  /**< 引导“人”下达第一个沙箱自编程技能需求 */
    FM_STEP_DONE           = 3,  /**< 首次相识完成，切入 READY 桌面常态 */
} first_meet_step_t;

typedef struct {
    first_meet_step_t step;
    char              cat_utterance[192];  /**< 当前步骤猫主动对“人”说的话 */
    char              build_spec[160];     /**< 第三步产出的自编程需求描述 */
} first_meet_ctx_t;

/**
 * @brief 初始化首次相识状态机，生成猫的第一句主动问候与请“人”取名台词。
 */
void first_meet_init(first_meet_ctx_t* ctx, const cpet_config_t* cfg);

/**
 * @brief 处理“人”在当前步骤的语音/打字回复（或快捷按键选择），推进状态机并更新配置与记忆。
 * @return 推进后的步骤
 */
first_meet_step_t first_meet_on_user_reply(first_meet_ctx_t* ctx,
                                           cpet_config_t* cfg,
                                           memory_store_t* ms,
                                           uint32_t timestamp_sec,
                                           const char* user_text);

/**
 * @brief 从“人”的一句话中提取猫名字（如“你就叫年糕吧” -> “年糕”；“不取了/就叫猫” -> 空串表示默认“猫”）。
 * @return true = 用户给了明确新名字；false = 保持默认自称“猫”
 */
bool first_meet_extract_cat_name(const char* user_text, char* out_name, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* CPET_FIRST_MEET_H */
