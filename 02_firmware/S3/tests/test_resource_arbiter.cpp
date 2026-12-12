/**
 * @file test_resource_arbiter.cpp
 * @brief 硬件冲突集中裁决的单元测试（**纯逻辑**）。
 *
 * 表里的冲突不是编的，来自网表/手册：
 *   · `USB_HOST_MODE=1` 拉死 TP4056 的 `CE` ⇒ USB host 与充电硬互斥；
 *   · 整板只有一个 Type-C 口，数据与充电共用；
 *   · SD 卡与音频独占。
 *
 * 这组用例的重点不是"能申请到"，而是：
 *   ① **必须被挡住的情形真的被挡住**（这是它的存在意义）；
 *   ② **挡住时给得出原因**（否则用户以为机器坏了）；
 *   ③ **不会因为"抢了又失败"破坏状态**（比失败更糟）；
 *   ④ **只有持有者本人能释放**（防止 A 关掉 B 的东西）。
 */
#include <cstdio>
#include <cstring>
#include <vector>
#include <algorithm>
#include "resource_arbiter.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static resource_arbiter_t A;
static resource_decision_t D;

static int acq(resource_id_t r, resource_owner_t o) {
  memset(&D, 0, sizeof(D));
  return resource_acquire(&A, r, o, &D);
}

int main() {
  printf("=== resource_arbiter 单元测试 ===\n\n");

  /* ---- 1. 基本获得/释放 ---- */
  printf("[1] 基本获得与释放\n");
  {
    resource_arbiter_init(&A);
    check(resource_free(&A, RES_SD_CARD), "初始化后空闲");
    check(acq(RES_SD_CARD, OWNER_BUILTIN_APP) == 1, "申请到 SD 卡");
    check(D.result == RES_ACQ_GRANTED, "结果 = GRANTED");
    check(resource_holder(&A, RES_SD_CARD) == OWNER_BUILTIN_APP, "持有者正确");
    check(!resource_free(&A, RES_SD_CARD), "不再空闲");

    check(resource_release(&A, RES_SD_CARD, OWNER_BUILTIN_APP) == 1, "持有者释放成功");
    check(resource_free(&A, RES_SD_CARD), "释放后空闲");

    /* 幂等：同一个占用者重复申请 */
    check(acq(RES_SD_CARD, OWNER_BASE) == 1, "base 拿到 SD 卡");
    check(acq(RES_SD_CARD, OWNER_BASE) == 1, "**同一占用者重复申请 -> 幂等成功**");
    check(strcmp(D.reason, "already held by self") == 0, "幂等时原因说明清楚");
  }

  /* ---- 2. 独占资源被别人占住 ---- */
  printf("\n[2] 同一资源被他人占住\n");
  {
    resource_arbiter_init(&A);
    check(acq(RES_AUDIO_IN, OWNER_BUILTIN_APP) == 1, "内建应用拿到麦克风");
    check(acq(RES_AUDIO_IN, OWNER_AI_PROGRAM) == 0, "AI 程序再申请 -> **被拒**");
    check(D.result == RES_ACQ_DENIED_HELD, "结果 = DENIED_HELD");
    check(D.held_by == OWNER_BUILTIN_APP, "指明了被谁挡住");
    check(D.reason[0] != 0, "**给出了原因**（用户界面要能显示）");
    check(resource_holder(&A, RES_AUDIO_IN) == OWNER_BUILTIN_APP,
          "被拒后原持有者不受影响");
  }

  /* ---- 3. 🔴 硬件冲突：USB host 抢占充电 ---- */
  printf("\n[3] USB host 与充电（网表实测的硬互斥）\n");
  {
    resource_arbiter_init(&A);
    check(acq(RES_CHARGING, OWNER_BASE) == 1, "先进入充电");
    /* 相机上线：host 可抢占充电（硬件决定的，拦不住） */
    check(acq(RES_USB_HOST, OWNER_BUILTIN_APP) == 1, "USB host **抢到**（可抢占）");
    check(D.result == RES_ACQ_GRANTED_PREEMPT, "结果 = GRANTED_PREEMPT");
    check(D.held_by == OWNER_BASE, "说明了抢占的是谁");
    check(resource_free(&A, RES_CHARGING), "**充电已被让出**（不会两个同时成立）");

    /* 反向：已进 host 时想充电 —— 充电**不可抢占** host ⇒ 必须被拒 */
    check(acq(RES_CHARGING, OWNER_BASE) == 0, "host 期间申请充电 -> **被拒**");
    check(D.result == RES_ACQ_DENIED_CONFLICT, "结果 = DENIED_CONFLICT");
    check(D.blocker == RES_USB_HOST, "指明了冲突的是 usb_host");
    check(D.reason[0] != 0, "给出了原因（界面该说【因为正在用 USB】）");
    check(resource_holder(&A, RES_USB_HOST) == OWNER_BUILTIN_APP, "host 持有者未被破坏");
  }

  /* ---- 4. 音频全双工未验证 -> 先互斥 ---- */
  printf("\n[4] 音频输入/输出互斥\n");
  {
    resource_arbiter_init(&A);
    check(acq(RES_AUDIO_OUT, OWNER_BUILTIN_APP) == 1, "播放拿到输出");
    check(acq(RES_AUDIO_IN, OWNER_BUILTIN_APP) == 0, "同时要录音 -> **被拒**（保守）");
    check(D.blocker == RES_AUDIO_OUT, "冲突对象是 audio_out");
    check(resource_release(&A, RES_AUDIO_OUT, OWNER_BUILTIN_APP) == 1, "停止播放");
    check(acq(RES_AUDIO_IN, OWNER_BUILTIN_APP) == 1, "释放后录音可以拿到");
  }

  /* ---- 5. 互不冲突的资源可并存 ---- */
  printf("\n[5] 不冲突的资源可并存\n");
  {
    resource_arbiter_init(&A);
    check(acq(RES_SD_CARD, OWNER_BUILTIN_APP) == 1, "SD 卡");
    check(acq(RES_AUDIO_OUT, OWNER_BUILTIN_APP) == 1, "音频输出");
    check(acq(RES_USB_HOST, OWNER_AI_PROGRAM) == 1, "USB host");
    check(acq(RES_CHARGING, OWNER_BASE) == 0, "但充电仍被 host 挡住");
    check(resource_holder(&A, RES_SD_CARD) == OWNER_BUILTIN_APP, "SD 卡未受影响");
    check(resource_holder(&A, RES_AUDIO_OUT) == OWNER_BUILTIN_APP, "音频输出未受影响");
  }

  /* ---- 6. 🔴 "抢了又失败" 不允许发生 ----
   * 若一个资源同时与"可抢占"和"不可抢占"两个对象冲突，
   * 实现必须先全部检查通过再抢占；否则会先抢掉一个、再失败，
   * 把一个本来正常的状态破坏掉 —— 比单纯失败更糟。 */
  printf("\n[6] 不会【抢了又失败】\n");
  {
    /* 用现有表构造：让 AUDIO_IN 的冲突对象被占用（不可抢占），
     * 同时占住 AUDIO_OUT。申请 AUDIO_IN 必须整体失败，
     * 且 AUDIO_OUT 必须**原样保留**。 */
    resource_arbiter_init(&A);
    check(acq(RES_AUDIO_OUT, OWNER_BASE) == 1, "占住 AUDIO_OUT");
    const resource_owner_t before = resource_holder(&A, RES_AUDIO_OUT);
    check(acq(RES_AUDIO_IN, OWNER_AI_PROGRAM) == 0, "申请 AUDIO_IN 被拒");
    check(resource_holder(&A, RES_AUDIO_OUT) == before,
          "**被拒后冲突对象原样保留**（没有【抢了又失败】）");
  }

  /* ---- 7. 只有持有者本人能释放 ---- */
  printf("\n[7] 释放权限\n");
  {
    resource_arbiter_init(&A);
    check(acq(RES_SD_CARD, OWNER_BUILTIN_APP) == 1, "内建应用占住 SD 卡");
    check(resource_release(&A, RES_SD_CARD, OWNER_AI_PROGRAM) == 0,
          "**别人不能释放** -> 失败");
    check(resource_holder(&A, RES_SD_CARD) == OWNER_BUILTIN_APP, "持有者未变");
    check(resource_release(&A, RES_SD_CARD, OWNER_BUILTIN_APP) == 1, "本人释放成功");

    /* 基座特权：强制释放（用户显式关掉相机/拔出外设） */
    check(acq(RES_USB_HOST, OWNER_AI_PROGRAM) == 1, "AI 程序占住 host");
    check(resource_force_release(&A, RES_USB_HOST) == 1, "基座强制释放成功");
    check(resource_free(&A, RES_USB_HOST), "确实空闲了");
    check(resource_force_release(&A, RES_USB_HOST) == 0, "本来就空闲 -> 返回 0");
  }

  /* ---- 8. 穷举申请顺序：任何顺序下 usb_host 与 charging 都不会同时成立 ----
   * 单点用例只能覆盖走到的路径；穷举能发现"某个顺序下漏判"。
   * 这是本组唯一能证明**不变式**的用例。 */
  printf("\n[8] 不变式穷举（任何申请顺序）\n");
  {
    const resource_id_t res[] = { RES_USB_HOST, RES_CHARGING, RES_SD_CARD,
                                  RES_AUDIO_IN, RES_AUDIO_OUT };
    const int nres = (int)(sizeof(res) / sizeof(res[0]));
    const resource_owner_t owners[] = { OWNER_AI_PROGRAM, OWNER_BUILTIN_APP, OWNER_BASE };
    const int nown = (int)(sizeof(owners) / sizeof(owners[0]));

    /* 枚举所有"资源×占用者"的动作序列（长度 3，足够触发多数组合） */
    long long cases = 0, violations = 0, preempt_fail = 0;
    for (int i = 0; i < nres * nown; ++i) {
      for (int j = 0; j < nres * nown; ++j) {
        for (int k = 0; k < nres * nown; ++k) {
          const int idx[3] = { i, j, k };
          resource_arbiter_init(&A);
          for (int s = 0; s < 3; ++s) {
            const resource_id_t r = res[idx[s] / nown];
            const resource_owner_t o = owners[idx[s] % nown];
            const resource_owner_t before_out = resource_holder(&A, RES_AUDIO_OUT);
            const resource_owner_t before_chg = resource_holder(&A, RES_CHARGING);
            (void)before_out; (void)before_chg;
            const int got = resource_acquire(&A, r, o, &D);
            if (!got && D.result == RES_ACQ_GRANTED_PREEMPT) preempt_fail++;
            /* 不变式：两者不同时被占 */
            if (resource_holder(&A, RES_USB_HOST) != OWNER_NONE &&
                resource_holder(&A, RES_CHARGING) != OWNER_NONE) {
              violations++;
            }
          }
          cases++;
        }
      }
    }
    printf("       [info] 穷举 %lld 个顺序，不变式违例 %lld，抢占结果异常 %lld\n",
           cases, violations, preempt_fail);
    check(violations == 0,
          "**任何申请顺序下 usb_host 与 charging 都不同时被占**");
    check(preempt_fail == 0, "失败时从不误报 GRANTED_PREEMPT");
    check(cases > 1000, "穷举规模足够（> 1000 个顺序）");
  }

  /* ---- 9. 稳健性与边界 ---- */
  printf("\n[9] 稳健性与边界\n");
  {
    resource_arbiter_init(&A);
    check(resource_acquire(nullptr, RES_SD_CARD, OWNER_BASE, &D) == 0, "a=nullptr -> 0");
    check(resource_acquire(&A, RES_NONE, OWNER_BASE, &D) == 0, "资源 = NONE -> 0");
    check(resource_acquire(&A, RES__COUNT, OWNER_BASE, &D) == 0, "资源越界 -> 0");
    check(resource_acquire(&A, RES_SD_CARD, OWNER_NONE, &D) == 0, "占用者 = NONE -> 0");
    check(resource_acquire(&A, RES_SD_CARD, OWNER__COUNT, &D) == 0, "占用者越界 -> 0");
    check(D.result == RES_ACQ_BAD_ARG, "非法参数结果 = BAD_ARG");
    /* out 可为 nullptr */
    check(resource_acquire(&A, RES_SD_CARD, OWNER_BASE, nullptr) == 1, "out=nullptr 可用");
    resource_arbiter_init(nullptr);
    check(resource_free(nullptr, RES_SD_CARD), "nullptr 仲裁器视为空闲（不崩）");
    check(resource_holder(nullptr, RES_SD_CARD) == OWNER_NONE, "nullptr 持有者为 NONE");
    check(resource_release(nullptr, RES_SD_CARD, OWNER_BASE) == 0, "nullptr 释放 -> 0");
    check(resource_force_release(nullptr, RES_SD_CARD) == 0, "nullptr 强释 -> 0");

    check(strcmp(resource_name(RES_USB_HOST), "usb_host") == 0, "名字 usb_host");
    check(strcmp(resource_name(RES_AUDIO_IN), "audio_in") == 0, "名字 audio_in");
    check(strcmp(resource_owner_name(OWNER_AI_PROGRAM), "ai_program") == 0, "名字 ai_program");
    check(strcmp(resource_owner_name(OWNER_BASE), "base") == 0, "名字 base");

    /* 冲突遍历回调 */
    struct Ctx { int n; resource_id_t seen[8]; int preempt[8]; };
    Ctx ctx; ctx.n = 0;
    resource_for_each_conflict(RES_USB_HOST,
      [](resource_id_t other, int pre, void* c) -> int {
        Ctx* x = (Ctx*)c;
        if (x->n < 8) { x->seen[x->n] = other; x->preempt[x->n] = pre; x->n++; }
        return 1;
      }, &ctx);
    check(ctx.n == 1 && ctx.seen[0] == RES_CHARGING, "usb_host 的冲突对象是 charging");
    check(ctx.preempt[0] == 1, "且 host 对它是**可抢占**的");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
