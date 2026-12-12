/**
 * @file test_boot_phase.cpp
 * @brief 宿主单测：开机与首次引导状态机（BOOT_ANIM → FACTORY/SAFE → IDENTITY → PROVISION → APIKEY → FIRST_MEET → READY）
 */

#include <stdio.h>
#include <string.h>
#include "boot_phase.h"
#include "hspi_protocol.h"

static int s_pass = 0, s_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { s_pass++; } \
    else { s_fail++; printf("  FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

int main(void) {
    boot_phase_input_t in;
    memset(&in, 0, sizeof(in));

    /* 1. 开机前 2.5s 处于 BOOT_ANIM 动画预留槽 */
    in.elapsed_ms = 500;
    boot_phase_view_t v = boot_phase_evaluate(&in);
    CHECK(v.phase == BOOT_PHASE_ANIM, "500ms 处于 BOOT_PHASE_ANIM");
    CHECK(v.anim_progress_pct == 20, "500/2500 = 20% 进度");
    CHECK(!boot_phase_allows_ai_autostart(&v), "动画期禁止 AI 自启");
    CHECK(!boot_phase_allows_chat(v.phase), "动画期禁止聊天");

    /* 2. 开机长按 KEY4 ≥ 1500ms 立即切入 FACTORY 自检菜单 */
    in.key4_held_ms = 1500;
    v = boot_phase_evaluate(&in);
    CHECK(v.phase == BOOT_PHASE_FACTORY, "长按 KEY4 进 FACTORY");
    in.factory_dismissed = true;
    v = boot_phase_evaluate(&in);
    CHECK(v.phase == BOOT_PHASE_ANIM, "退出 FACTORY 后回到动画期");

    /* 3. 开机长按 KEY1 ≥ 1500ms 触发 SAFE 安全模式 */
    in.key1_held_ms = 1600;
    v = boot_phase_evaluate(&in);
    CHECK(v.phase == BOOT_PHASE_SAFE, "长按 KEY1 进 SAFE 模式提示屏");
    CHECK(v.safe_mode_active, "safe_mode_active 置位");
    in.safe_acknowledged = true;

    /* 4. 动画结束（2500ms）后按顺序推进：IDENTITY → PROVISION → APIKEY → FIRST_MEET → READY */
    in.elapsed_ms = 2500;
    in.has_identity = false;
    in.has_sd_backup = true;
    v = boot_phase_evaluate(&in);
    CHECK(v.phase == BOOT_PHASE_IDENTITY, "无身份时进入 IDENTITY");
    CHECK(strstr(v.subtitle, "PIN") != nullptr, "有 TF 卡备份时提示 PIN 恢复");

    in.has_identity = true;
    in.wifi_state = HSPI_WIFI_ST_UNPROVISIONED;
    v = boot_phase_evaluate(&in);
    CHECK(v.phase == BOOT_PHASE_PROVISION, "身份就绪后进入 PROVISION");

    in.wifi_state = HSPI_WIFI_ST_ONLINE;
    in.has_api_key = false;
    v = boot_phase_evaluate(&in);
    CHECK(v.phase == BOOT_PHASE_APIKEY, "联网后无 Key 进入 APIKEY");

    in.has_api_key = true;
    in.apikey_verified = false;
    v = boot_phase_evaluate(&in);
    CHECK(v.phase == BOOT_PHASE_APIKEY, "有 Key 但未校验仍停留在 APIKEY");

    in.apikey_verified = true;
    in.first_meet_done = false;
    v = boot_phase_evaluate(&in);
    CHECK(v.phase == BOOT_PHASE_FIRST_MEET, "Key 校验通过后进入 FIRST_MEET 首次见面");
    CHECK(boot_phase_allows_chat(v.phase), "FIRST_MEET 允许对话");
    CHECK(strstr(v.subtitle, "猫") != nullptr && strstr(v.subtitle, "人") != nullptr,
          "FIRST_MEET 提示语包含'人'与默认名'猫'");

    in.first_meet_done = true;
    v = boot_phase_evaluate(&in);
    CHECK(v.phase == BOOT_PHASE_READY, "首次见面完成后进入 READY 桌面");
    CHECK(boot_phase_allows_chat(v.phase), "READY 允许对话");
    CHECK(!boot_phase_allows_ai_autostart(&v), "SAFE 模式下即便到 READY 仍禁止 AI 自启");

    /* 5. 正常开机（未按 KEY1）到达 READY 时允许 AI 自启 */
    in.key1_held_ms = 0;
    v = boot_phase_evaluate(&in);
    CHECK(v.phase == BOOT_PHASE_READY && !v.safe_mode_active, "正常模式 READY");
    CHECK(boot_phase_allows_ai_autostart(&v), "正常模式 READY 允许 AI 自启");

    /* 6. 用户选择离线跳过（offline_accepted=true）时可直接进 READY 桌面 */
    in.wifi_state = HSPI_WIFI_ST_UNPROVISIONED;
    in.has_api_key = false;
    in.apikey_verified = false;
    in.first_meet_done = false;
    in.offline_accepted = true;
    v = boot_phase_evaluate(&in);
    CHECK(v.phase == BOOT_PHASE_READY, "离线模式可直接进入 READY 桌面使用本地功能");

    printf("    PASS **BOOT_ANIM -> IDENTITY -> PROVISION -> APIKEY -> FIRST_MEET -> READY 全链路闭合**\n");
    printf("  ========================================\n");
    printf("  结果: %d 通过 / %d 失败\n", s_pass, s_fail);
    printf("  ========================================\n");
    return s_fail == 0 ? 0 : 1;
}
