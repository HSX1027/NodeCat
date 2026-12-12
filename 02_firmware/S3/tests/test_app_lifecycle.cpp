/**
 * @file test_app_lifecycle.cpp
 * @brief 应用运行期决策的宿主机单元测试（**纯逻辑，无需文件系统/硬件**）。
 *
 * 为什么这组用例重要：这些判据原本长在 `ProgramStore::tick()` 里，而那个文件
 * 依赖 ESP-IDF 的 LittleFS + esp_timer ⇒ **宿主机编译不了** ⇒ 本工程最容易
 * 搞错的几条判据（死循环识别、配额、结束分类）**一条都没有测试**。
 *
 * 守住的三个不变量，每一个都对应一次真实踩过的坑：
 *   ① "每次都让出的长驻程序"必须判**继续** —— 否则退回 v0.8.1 的处境
 *      （`wait` 后重复的程序被总预算判死）
 *   ② "跑满整片但模拟时间没动"必须判**死循环** —— 否则紧循环永久占着运行槽
 *   ③ 配额到量必须判**配额结束**而不是崩溃 —— 否则一个行为完全正常的长驻程序
 *      会被反复回滚 + 拉黑（v0.8.0 修掉的那类错误）
 */
#include <cstdio>
#include <cstring>
#include "app_lifecycle.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("=== app_lifecycle 单元测试（运行期决策）===\n\n");

  const app_limits_t lim = { /*max_elapsed_ms=*/ 60000, /*max_ticks=*/ 100,
                             /*stall_ticks_limit=*/ 8 };
  uint16_t stall = 0;

  /* ---- 1. 长驻程序（每片都让出）必须继续 ---- */
  printf("[1] 让出的长驻程序 -> 继续\n");
  {
    uint32_t elapsed = 0;
    int continues = 0;
    for (int i = 0; i < 20; ++i) {
      const uint32_t prev = elapsed;
      elapsed += 20;                       /* 每片 wait 20ms ⇒ 模拟时间推进 */
      app_step_action_t a = app_decide_step(0, 0, elapsed, prev, stall, (uint32_t)(i + 1),
                                            &lim, &stall);
      if (a == APP_STEP_CONTINUE) ++continues;
      else { printf("      [diag] 第 %d 片得到 %d（期望 CONTINUE）\n", i, (int)a); break; }
    }
    check(continues == 20, "20 片全部判为继续（常驻程序不被误杀）");
    check(stall == 0, "推进中 stall 计数保持 0");
  }

  /* ---- 2. 紧循环（模拟时间零推进）必须判死循环 ---- */
  printf("\n[2] 零推进 -> 死循环\n");
  {
    stall = 0;
    int crashed_at = -1;
    for (int i = 0; i < 20; ++i) {
      app_step_action_t a = app_decide_step(0, 0, /*elapsed=*/0, /*prev=*/0,
                                            stall, (uint32_t)(i + 1), &lim, &stall);
      if (a == APP_STEP_CRASHED) { crashed_at = i; break; }
    }
    check(crashed_at == 8 - 1, "第 8 片（stall_ticks_limit）判为死循环");
    check(stall == 8, "stall 计数到 8");
  }

  /* ---- 3. 零推进后又推进 -> stall 归零（瞬时卡顿不算死循环）---- */
  printf("\n[3] 中途恢复推进 -> stall 归零\n");
  {
    stall = 0;
    for (int i = 0; i < 5; ++i) app_decide_step(0, 0, 0, 0, stall, (uint32_t)i, &lim, &stall);
    check(stall == 5, "连续 5 片零推进 -> stall=5");
    app_step_action_t a = app_decide_step(0, 0, 10, 0, stall, 6, &lim, &stall);
    check(a == APP_STEP_CONTINUE && stall == 0, "第 6 片推进了 -> CONTINUE 且 stall 归零");
  }

  /* ---- 4. 配额：模拟时间到量 -> QUOTA（不是崩溃）---- */
  printf("\n[4] 配额到量 -> QUOTA 而非崩溃\n");
  {
    uint16_t s = 0;
    app_step_action_t a = app_decide_step(0, 0, 60000, 59000, s, 10, &lim, &s);
    check(a == APP_STEP_QUOTA, "模拟时间达上限 -> QUOTA");
    a = app_decide_step(0, 0, 60001, 59000, s, 10, &lim, &s);
    check(a == APP_STEP_QUOTA, "超过上限 -> QUOTA");
    a = app_decide_step(0, 0, 59999, 59000, s, 10, &lim, &s);
    check(a == APP_STEP_CONTINUE, "未到上限 -> CONTINUE");
  }

  /* ---- 5. 配额：片数到量 -> QUOTA ---- */
  printf("\n[5] 片数配额\n");
  {
    uint16_t s = 0;
    check(app_decide_step(0, 0, 100, 50, s, 99, &lim, &s) == APP_STEP_CONTINUE, "99 片 -> 继续");
    check(app_decide_step(0, 0, 100, 50, s, 100, &lim, &s) == APP_STEP_QUOTA, "100 片 -> QUOTA");
  }

  /* ---- 6. 0 = 不限制 ---- */
  printf("\n[6] 配额为 0 表示不限制\n");
  {
    const app_limits_t none = {0, 0, 8};
    uint16_t s = 0;
    check(app_decide_step(0, 0, 999999, 998000, s, 99999, &none, &s) == APP_STEP_CONTINUE,
          "时间与片数都不限 -> 继续");
    /* 但不限额度**不豁免**死循环判据 */
    s = 0;
    for (int i = 0; i < 8; ++i) app_decide_step(0, 0, 0, 0, s, (uint32_t)i, &none, &s);
    check(s == 8, "不限额度时死循环判据仍然生效");
  }

  /* ---- 7. 故障与结束优先于配额 ---- */
  printf("\n[7] 判据优先级\n");
  {
    uint16_t s = 0;
    /* 沙盒报故障，同时配额也到量 -> 必须报崩溃（真错误不该被配额掩盖） */
    check(app_decide_step(1, 0, 60000, 59000, s, 500, &lim, &s) == APP_STEP_CRASHED,
          "故障优先于配额");
    /* 正常结束，同时配额也到量 -> 报结束（它自己走完了） */
    check(app_decide_step(0, 1, 60000, 59000, s, 500, &lim, &s) == APP_STEP_FINISHED,
          "正常结束优先于配额");
    /* 死循环优先于配额：一个紧循环同时"片数到量"时，
     * 必须报死循环 —— 否则死循环会被记成正常收尾，用户看不出程序有问题。 */
    s = 7;
    check(app_decide_step(0, 0, 0, 0, s, 100, &lim, &s) == APP_STEP_CRASHED,
          "死循环优先于配额（否则死循环被记成正常结束）");
  }

  /* ---- 8. 无 limits 指针 -> 用默认（不死循环阈值 8）---- */
  printf("\n[8] limits 为空\n");
  {
    uint16_t s = 0;
    check(app_decide_step(0, 0, 100, 50, s, 10, nullptr, &s) == APP_STEP_CONTINUE,
          "空 limits -> 用默认（且默认不设时间/片数上限）");
    s = 8;
    check(app_decide_step(0, 0, 0, 0, s, 10, nullptr, &s) == APP_STEP_CRASHED,
          "空 limits 下死循环阈值仍为 8");
    /* stall_out 可为空 */
    check(app_decide_step(0, 0, 100, 50, s, 10, &lim, nullptr) == APP_STEP_CONTINUE,
          "stall_out 可传 nullptr（不崩）");
  }

  /* ---- 9. 回滚分类：只有真崩溃才回滚 ---- */
  printf("\n[9] 回滚分类（后果最重的一条判据）\n");
  {
    check(app_end_should_rollback(APP_END_CRASHED) == 1, "CRASHED -> 回滚");
    check(app_end_should_rollback(APP_END_QUOTA) == 0,
          "QUOTA -> **不回滚**（正常长驻程序不该被拉黑）");
    check(app_end_should_rollback(APP_END_DONE) == 0, "DONE -> 不回滚");
    check(app_end_should_rollback(APP_END_ABORTED) == 0, "ABORTED -> 不回滚（用户主动停）");
    check(app_end_should_rollback(APP_END_LOAD_FAILED) == 0, "LOAD_FAILED -> 不回滚");
    check(app_end_should_rollback(APP_END_NONE) == 0, "NONE -> 不回滚");
  }

  /* ---- 10. 名称可读（日志要能分辨四种结束）---- */
  printf("\n[10] 结束原因名称\n");
  {
    check(strcmp(app_end_name(APP_END_DONE), "done") == 0, "done");
    check(strcmp(app_end_name(APP_END_CRASHED), "crashed") == 0, "crashed");
    check(strcmp(app_end_name(APP_END_QUOTA), "quota") == 0, "quota");
    check(strcmp(app_end_name(APP_END_ABORTED), "aborted") == 0, "aborted");
    check(strcmp(app_end_name(APP_END_LOAD_FAILED), "load_failed") == 0, "load_failed");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
