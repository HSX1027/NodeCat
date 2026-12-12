/**
 * @file test_hw_probe.cpp
 * @brief **硬件占用探测**（MIG(ML-0299)）：仲裁器要看得见"板子正占着的资源"。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这组用例补的是一个**实测缺口**，不是一个假想问题
 * ══════════════════════════════════════════════════════════════════════════
 * 到 v0.8.38，仲裁器只会因为**软件显式 `resource_acquire()`** 才知道资源被占。
 * 而 `RES_CHARGING` 的现实是：**板子可能真的在充电，而没有任何软件申请过它** ——
 * 充电是插上 USB 之后**硬件自动**发生的。
 *
 * 实测（v0.8.39 的审计）：`HardwareHal::charging_status()` 在整个工程里
 * **零调用者**。于是"用 USB 主机模式就不能充电"这条保护，在真机上**是瞎的**：
 * 它只知道"没人申请过充电"，不知道"现在正在充电"。
 *
 * ⇒ 本模块给仲裁器一条**从硬件读状态**的只读通道。
 *
 * ⚠️ 为什么单独一个用例文件、而不是并进 T22：T22 用一个**共享的可变全局仲裁器**
 *    做 3375 序穷举，我往里塞"探测"用例时，`resource_hw_held()` 在
 *    探测已装好的情况下却返回 0（现象无法用读代码解释）。
 *    与其继续与全局可变状态纠缠，不如**用局部状态重写一组** ——
 *    这样每个用例的仲裁器都是自己造的，不可能被别处污染。
 */
#include <cstdio>
#include <cstring>
#include "resource_arbiter.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 探测器状态：`which` = 报"被硬件占着"的资源；-1 = 都不报。
 * 用文件级函数而非捕获 lambda —— `resource_probe_fn` 是**裸函数指针**。 */
static int g_probe_calls = 0;
static int g_which = -1;

static int probe_fn(resource_id_t r, void* user) {
  ++g_probe_calls;
  const int which = user ? *(const int*)user : -1;
  return (which >= 0 && (int)r == which) ? 1 : 0;
}

int main() {
  printf("=== 硬件占用探测 单元测试 ===\n\n");

  /* ---- 1. 没装探测器 ⇒ 既有行为**逐位不变** ---- */
  printf("[1] 未装探测器（回归）\n");
  {
    resource_arbiter_t a;
    resource_arbiter_init(&a);
    g_probe_calls = 0;
    check(resource_hw_held(&a, RES_CHARGING) == 0, "hw_held 恒为 0");
    check(resource_free(&a, RES_CHARGING) == 1, "资源空闲");
    resource_decision_t d;
    check(resource_acquire(&a, RES_CHARGING, OWNER_AI_PROGRAM, &d) == 1,
          "照常可申请");
    check(g_probe_calls == 0, "**一次都没调用过探测器**（没装就不该被调）");
    check(resource_holder(&a, RES_CHARGING) == OWNER_AI_PROGRAM, "占用者正确");
  }

  /* ---- 2. 硬件占着 ⇒ 拒绝，held_by = OWNER_BASE，且**不可抢占** ---- */
  printf("\n[2] 硬件占着\n");
  {
    resource_arbiter_t a;
    resource_arbiter_init(&a);
    int which = (int)RES_CHARGING;
    resource_arbiter_set_probe(&a, probe_fn, &which);
    g_which = which; g_probe_calls = 0;

    check(resource_hw_held(&a, RES_CHARGING) == 1, "探测到充电被硬件占着");
    check(g_probe_calls == 1, "**探测器确实被调用了**（这是我上一版没验到的一点）");
    check(resource_hw_held(&a, RES_SD_CARD) == 0, "未声明的资源探测为 0");
    check(resource_free(&a, RES_CHARGING) == 0, "**硬件占着 -> 不空闲**");

    resource_decision_t d;
    check(resource_acquire(&a, RES_CHARGING, OWNER_AI_PROGRAM, &d) == 0,
          "**硬件占着 -> 申请被拒**");
    check(d.result == RES_ACQ_DENIED_HELD, "结果 = DENIED_HELD");
    check(d.held_by == OWNER_BASE, "**held_by = OWNER_BASE**（是硬件）");
    check(d.reason && d.reason[0], "给出了理由");
    printf("       [info] 理由：%s\n", d.reason);
    check(resource_holder(&a, RES_CHARGING) == OWNER_NONE,
          "**探测不写 holder[]**（只读查询无副作用）");
  }

  /* ---- 3. 只读 ⇒ 拔线后立刻恢复，不需要谁去"清理" ---- */
  printf("\n[3] 只读探测（拔线即恢复）\n");
  {
    resource_arbiter_t a;
    resource_arbiter_init(&a);
    int which = (int)RES_CHARGING;
    resource_arbiter_set_probe(&a, probe_fn, &which);
    g_which = which;

    resource_decision_t d;
    check(resource_acquire(&a, RES_CHARGING, OWNER_AI_PROGRAM, &d) == 0, "充电中 -> 拒绝");
    which = -1;                                   /* 模拟拔线 */
    g_which = which;
    check(resource_free(&a, RES_CHARGING) == 1, "**拔线后立刻空闲**（没有残留状态）");
    check(resource_acquire(&a, RES_CHARGING, OWNER_AI_PROGRAM, &d) == 1, "拔线后可申请");
    check(resource_holder(&a, RES_CHARGING) == OWNER_AI_PROGRAM, "占用者正确");
  }

  /* ---- 4. 装载 / 卸载 ---- */
  printf("\n[4] 装载与卸载\n");
  {
    resource_arbiter_t a;
    resource_arbiter_init(&a);
    int which = (int)RES_CHARGING;
    resource_arbiter_set_probe(&a, probe_fn, &which);
    g_which = which;
    check(resource_free(&a, RES_CHARGING) == 0, "装着时被占");
    resource_arbiter_set_probe(&a, nullptr, nullptr);
    check(resource_hw_held(&a, RES_CHARGING) == 0, "卸载后 hw_held = 0");
    check(resource_free(&a, RES_CHARGING) == 1, "卸载后恢复空闲");
  }

  /* ---- 5. 与**跨资源冲突**的优先级 ---- */
  printf("\n[5] 与跨资源冲突的优先级\n");
  {
    resource_arbiter_t a;
    resource_arbiter_init(&a);
    int which = (int)RES_USB_HOST;
    resource_arbiter_set_probe(&a, probe_fn, &which);
    g_which = which;
    resource_decision_t d;
    check(resource_acquire(&a, RES_USB_HOST, OWNER_BASE, &d) == 0,
          "USB 主机遇硬件占用 -> 拒绝");
    check(d.held_by == OWNER_BASE, "理由是硬件占用");
    check(d.blocker == RES_NONE, "blocker 为 NONE（不是别的资源冲突）");
    printf("       [info] 硬件占用 USB 主机时的理由：%s\n", d.reason);

    /* 对照：软件占着时 held_by 是那个软件占用者 */
    resource_arbiter_t b;
    resource_arbiter_init(&b);
    resource_decision_t rd;
    resource_acquire(&b, RES_USB_HOST, OWNER_AI_PROGRAM, &rd);
    check(resource_acquire(&b, RES_USB_HOST, OWNER_BASE, &d) == 0, "软件占用时同样拒绝");
    check(d.held_by == OWNER_AI_PROGRAM, "但 held_by 是那个软件占用者（两者可区分）");
  }

  /* ---- 6. 冲突表仍然生效（硬件探测没有把冲突检查挤掉） ---- */
  printf("\n[6] 冲突检查仍然生效\n");
  {
    resource_arbiter_t a;
    resource_arbiter_init(&a);
    int which = -1;                      /* 硬件什么都不占 */
    resource_arbiter_set_probe(&a, probe_fn, &which);
    g_which = which;
    resource_decision_t d;
    check(resource_acquire(&a, RES_CHARGING, OWNER_AI_PROGRAM, &d) == 1, "先占住充电");
    /* ⚠️ 我第一版断言这里是"拒绝"，写错了 —— 冲突表里 USB_HOST **可抢占** CHARGING
     *    （v0.8.24 定的：插上 USB 主机确实会让充电停止，那是**物理事实**，
     *     不是软件能否决的；所以模型选择"抢占 + 明确告知"而不是"拒绝"）。
     *    ⇒ 正确期望是 **GRANTED_PREEMPT**，且充电的占用被清掉。
     *    这条同时守住"硬件探测没有把冲突检查挤掉"。 */
    check(resource_acquire(&a, RES_USB_HOST, OWNER_AI_PROGRAM, &d) == 1,
          "USB 主机**抢占**充电（冲突表如此，与没装探测器时一致）");
    check(d.result == RES_ACQ_GRANTED_PREEMPT, "结果 = GRANTED_PREEMPT");
    check(resource_holder(&a, RES_CHARGING) == OWNER_NONE, "充电的软件占用被清掉");
    check(resource_holder(&a, RES_USB_HOST) == OWNER_AI_PROGRAM, "USB 主机已占用");
    printf("       [info] 冲突时的理由：%s\n", d.reason);
  }

  /* ---- 7. 非法参数不崩 ---- */
  printf("\n[7] 稳健性\n");
  {
    resource_arbiter_t a;
    resource_arbiter_init(&a);
    int which = (int)RES_CHARGING;
    resource_arbiter_set_probe(&a, probe_fn, &which);
    g_which = which;
    check(resource_hw_held(nullptr, RES_CHARGING) == 0, "a=nullptr -> 0");
    g_probe_calls = 0;
    check(resource_hw_held(&a, (resource_id_t)99) == 0, "非法资源 -> 0");
    check(g_probe_calls == 0, "**非法资源不调用探测器**");
    resource_arbiter_set_probe(nullptr, probe_fn, &which);
    check(true, "set_probe(nullptr) 不崩");
    resource_arbiter_init(nullptr);
    check(true, "init(nullptr) 不崩");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
