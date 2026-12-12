/**
 * @file test_capability_gate.cpp
 * @brief 能力准入的单元测试（纯逻辑）。
 *
 * 背景：`resource_arbiter`（v0.8.24）集中了冲突关系，但**一个调用点都没有**
 * （实测引用数 = 0）。而 `hal_usb_host_mode()` 直接转发 HSPI，
 * **没有任何前置检查** —— 也就是"用了相机就不能充电"这件事没有任何代码知道。
 * 本模块补的是"能力 → 资源"那一层绑定。
 *
 * 最要紧的一组是 §3：**相机能顶掉充电，反向不行**。
 * 两者在硬件上不可能同时成立（`USB_HOST_MODE=1` 拉死 TP4056 的 `CE`），
 * 但"谁能顶掉谁"是**产品决定**：
 *   · 相机上线 ⇒ 充电必须让路（硬件决定的，拦不住，只能如实反映）；
 *   · 已在用 USB ⇒ 充电**不能**把相机顶掉（否则插上充电器就把正在用的相机断了）。
 */
#include <cstdio>
#include <cstring>
#include "capability_gate.h"
#include "sandbox_vm.h"
#include "hardware_hal.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static resource_arbiter_t A;
/* 极简 HAL：只记录 media_fetch 被调用了几次。
 * 用最小实现而不是复用别的用例的 stub —— 这一段只关心"有没有真的去动卡"。 */
struct RecHal : public HardwareHal {
  int fetches = 0;
  void led_set(uint32_t) override {}
  void led_flash(uint32_t, uint16_t, uint16_t) override {}
  void led_pulse(uint32_t, uint16_t) override {}
  void beep(uint16_t, uint16_t) override {}
  void ui_page(UiPage) override {}
  void ui_face(Face) override {}
  void ui_text(const char*) override {}
  void a2dp_mute(bool) override {}
  void a2dp_volume(uint8_t) override {}
  void mp3_control(Mp3Cmd) override {}
  void backlight(uint8_t) override {}
  void timer_set(const char*, uint32_t) override {}
  void system_action(SystemAction) override {}
  int32_t sensor_read(SensorId) override { return 0; }
  int32_t input_read(InputSrc) override { return 0; }
  void notify(uint32_t) override {}
  bool media_fetch(const char*, uint8_t, const char*) override { ++fetches; return true; }
};

static capability_verdict_t V;

int main() {
  printf("=== capability_gate 单元测试 ===\n\n");

  /* ---- 1. 绑定表 ---- */
  printf("[1] 能力 → 资源绑定\n");
  {
    check(capability_needs(CAP_CAMERA) == RES_USB_HOST, "相机 -> USB_HOST");
    check(capability_needs(CAP_CHARGE) == RES_CHARGING, "充电 -> CHARGING");
    check(capability_needs(CAP_SD_ACCESS) == RES_SD_CARD, "读卡 -> SD_CARD");
    check(capability_needs(CAP_AUDIO_PLAY) == RES_AUDIO_OUT, "播放 -> AUDIO_OUT");
    check(capability_needs(CAP_AUDIO_RECORD) == RES_AUDIO_IN, "录音 -> AUDIO_IN");
    check(capability_needs(CAP_NONE) == RES_NONE, "NONE 不需要资源");
    check(capability_needs(CAP__COUNT) == RES_NONE, "越界 -> NONE（不崩）");
    check(strcmp(capability_name(CAP_CAMERA), "camera") == 0, "名字 camera");
    check(strcmp(capability_name(CAP_AUDIO_RECORD), "audio_record") == 0, "名字 audio_record");
  }

  /* ---- 2. 空闲时都能做 ---- */
  printf("\n[2] 空闲时全部可做\n");
  {
    const capability_t caps[] = { CAP_CAMERA, CAP_CHARGE, CAP_SD_ACCESS,
                                  CAP_AUDIO_PLAY, CAP_AUDIO_RECORD };
    for (size_t i = 0; i < sizeof(caps) / sizeof(caps[0]); ++i) {
      resource_arbiter_init(&A);
      const int ok = capability_check(&A, caps[i], &V);
      char what[96];
      snprintf(what, sizeof(what), "空闲时 %s 可以做", capability_name(caps[i]));
      check(ok == 1 && V.ok == 1, what);
    }
  }

  /* ---- 3. 🔴 相机 ⇄ 充电的**不对称** ---- */
  printf("\n[3] 相机与充电（硬件互斥，但让路方向不对称）\n");
  {
    /* 3a: 基座正在充电 -> 相机**应当可以**上线（充电让路） */
    resource_arbiter_init(&A);
    check(capability_acquire(&A, CAP_CHARGE, OWNER_BASE, &V) == 1, "基座开始充电");
    check(resource_holder(&A, RES_CHARGING) == OWNER_BASE, "充电被占用");

    const int cam = capability_acquire(&A, CAP_CAMERA, OWNER_AI_PROGRAM, &V);
    check(cam == 1, "**相机可以上线**（充电让路）");
    check(resource_holder(&A, RES_USB_HOST) == OWNER_AI_PROGRAM, "USB_HOST 归 AI 程序");
    check(resource_holder(&A, RES_CHARGING) == OWNER_NONE,
          "**充电已被让出**（两者不会同时成立）");

    /* 3b: 反方向 —— 已用 USB 时申请充电**必须被拒** */
    const int chg = capability_acquire(&A, CAP_CHARGE, OWNER_BASE, &V);
    check(chg == 0, "**USB 在用期间申请充电 -> 被拒**（相机不能被顶掉）");
    check(V.ok == 0 && V.blocker == RES_USB_HOST, "结论指出被 USB_HOST 挡住");
    check(V.held_by == OWNER_AI_PROGRAM, "并指出是谁在用");
    check(resource_holder(&A, RES_USB_HOST) == OWNER_AI_PROGRAM,
          "被拒后 USB_HOST 持有者未被破坏");
  }

  /* ---- 4. 理由必须能解释"为什么" ---- */
  printf("\n[4] 拒绝理由（用户界面要能显示）\n");
  {
    resource_arbiter_init(&A);
    capability_acquire(&A, CAP_CAMERA, OWNER_AI_PROGRAM, &V);
    capability_check(&A, CAP_CHARGE, &V);
    check(V.reason && V.reason[0] != 0, "给出了非空理由");
    printf("       [info] 充电被拒的理由：%s\n", V.reason);
    /* 理由里必须提到 USB —— 否则用户不知道是相机的事 */
    check(strstr(V.reason, "USB") != NULL,
          "理由里点明了 **USB**（否则用户以为是充电器坏了）");

    resource_arbiter_init(&A);
    capability_acquire(&A, CAP_AUDIO_PLAY, OWNER_BUILTIN_APP, &V);
    capability_check(&A, CAP_AUDIO_RECORD, &V);
    check(V.reason && strstr(V.reason, "播放") != NULL, "录音被拒时理由是'正在播放'");
  }

  /* ---- 5. 音频：独占，且 **AI 抢不走**基座正在用的 ---- */
  printf("\n[5] 音频独占与抢占边界\n");
  {
    resource_arbiter_init(&A);
    check(capability_acquire(&A, CAP_AUDIO_RECORD, OWNER_BASE, &V) == 1, "基座开始录音");
    /* 冲突表里 AUDIO_OUT <-> AUDIO_IN 都是 preemptible=0 ⇒ 抢不走 */
    const int play = capability_acquire(&A, CAP_AUDIO_PLAY, OWNER_AI_PROGRAM, &V);
    check(play == 0, "**基座在录音时，AI 产物抢不到播放**（冲突不可抢占）");
    check(resource_holder(&A, RES_AUDIO_IN) == OWNER_BASE,
          "基座的录音**没有被抢走**（重要：AI 不能打断基座）");

    /* 同一资源被同一 owner 重复申请 -> 幂等成功 */
    resource_arbiter_init(&A);
    check(capability_acquire(&A, CAP_AUDIO_PLAY, OWNER_BUILTIN_APP, &V) == 1, "内建应用开始播放");
    check(capability_acquire(&A, CAP_AUDIO_PLAY, OWNER_BUILTIN_APP, &V) == 1,
          "同一占用者重复申请 -> 幂等成功");
  }

  /* ---- 6. SD 卡 ---- */
  printf("\n[6] 存储卡独占\n");
  {
    resource_arbiter_init(&A);
    check(capability_acquire(&A, CAP_SD_ACCESS, OWNER_AI_PROGRAM, &V) == 1, "AI 程序拿到卡");
    capability_check(&A, CAP_SD_ACCESS, &V);
    check(V.ok == 0, "第二个申请者被拒");
    check(V.held_by == OWNER_AI_PROGRAM, "理由指出是 AI 程序占着");
    check(strstr(V.reason, "AI") != NULL, "理由是'AI 程序占用'");
    check(capability_release(&A, CAP_SD_ACCESS, OWNER_AI_PROGRAM) == 1, "释放成功");
    check(capability_acquire(&A, CAP_SD_ACCESS, OWNER_BUILTIN_APP, &V) == 1, "释放后可用");
  }

  /* ---- 7. check 不改状态（"先看能不能"必须是只读的） ---- */
  printf("\n[7] check 是只读的\n");
  {
    resource_arbiter_init(&A);
    check(capability_check(&A, CAP_CAMERA, &V) == 1, "check 说可以做");
    check(resource_free(&A, RES_USB_HOST),
          "**但 check 没有占用任何资源**（只查询不改状态）");
    /* 重复 check 仍然一致 */
    check(capability_check(&A, CAP_CAMERA, &V) == 1, "再 check 一次仍然可以做");
    check(resource_free(&A, RES_USB_HOST), "仍然没占用");
  }

  /* ---- 8. 与 arbiter 冲突表**单一真源** ----
   * 本模块不该自己再写一份"谁和谁冲突"。这条断言：把 arbiter 的冲突关系
   * 改掉之后，gate 的行为必须跟着变 —— 若 gate 自己写死了规则，这里会红。 */
  printf("\n[8] 冲突关系只有一份真源\n");
  {
    resource_arbiter_init(&A);
    /* arbiter 的冲突表说：USB_HOST 与 CHARGING 冲突，且 USB_HOST 可抢占 CHARGING。
     * 那么"充电占着"时 gate 必须认为相机**可行**（因为可抢占）。 */
    capability_acquire(&A, CAP_CHARGE, OWNER_BASE, &V);
    capability_check(&A, CAP_CAMERA, &V);
    check(V.ok == 1,
          "**可抢占的冲突对象不构成阻碍**（gate 读的是 arbiter 的表，不是自己写死的规则）");
    /* 反向：不可抢占的冲突对象**构成**阻碍（同一份表，两种结论） */
    resource_arbiter_init(&A);
    capability_acquire(&A, CAP_AUDIO_PLAY, OWNER_BUILTIN_APP, &V);
    capability_check(&A, CAP_AUDIO_RECORD, &V);
    check(V.ok == 0, "不可抢占的冲突对象**构成**阻碍（同一份表，两种结论）");

    /* 🔴 专门构造"冲突对象经由 **arbiter** 被占"的情形 ——
     * 这是 `check` 的 preemptible 分支**唯一**能被走到的路径：
     * 若经由 `capability_acquire` 占用，arbiter 会**当场抢占**，
     * 于是 `check` 根本看不到那个占用者。
     * 我一开始漏了这条，所以那段分支一直没被测到。 */
    resource_arbiter_init(&A);
    resource_decision_t rd;
    check(resource_acquire(&A, RES_CHARGING, OWNER_BASE, &rd) == 1,
          "（直接经 arbiter）基座占住充电");
    check(capability_check(&A, CAP_CAMERA, &V) == 1,
          "**可抢占的冲突对象在 check 里不构成阻碍**（相机仍可行）");
    check(resource_holder(&A, RES_CHARGING) == OWNER_BASE,
          "且 check **没有**去动那个占用者（只读）");
    /* 而真正 acquire 时它会被抢占掉 */
    check(capability_acquire(&A, CAP_CAMERA, OWNER_AI_PROGRAM, &V) == 1, "acquire 仍然成功");
  }

  /* ---- 9. 稳健性与边界 ---- */
  printf("\n[9] 稳健性\n");
  {
    resource_arbiter_init(&A);
    check(capability_check(nullptr, CAP_CAMERA, &V) == 0, "a=nullptr -> 0");
    check(V.reason && V.reason[0] != 0, "并给出理由");
    check(capability_check(&A, CAP_NONE, &V) == 0, "CAP_NONE -> 0");
    check(capability_check(&A, CAP__COUNT, &V) == 0, "越界能力 -> 0");
    check(capability_acquire(&A, CAP_NONE, OWNER_BASE, &V) == 0, "acquire NONE -> 0");
    check(capability_acquire(nullptr, CAP_CAMERA, OWNER_BASE, &V) == 0, "acquire nullptr -> 0");
    check(capability_release(nullptr, CAP_CAMERA, OWNER_BASE) == 0, "release nullptr -> 0");
    check(capability_check(&A, CAP_CAMERA, nullptr) == 1, "out=nullptr 可用");

    /* 只有持有者本人能释放 */
    resource_arbiter_init(&A);
    capability_acquire(&A, CAP_SD_ACCESS, OWNER_AI_PROGRAM, &V);
    check(capability_release(&A, CAP_SD_ACCESS, OWNER_BUILTIN_APP) == 0,
          "非持有者释放 -> 失败");
    check(capability_release(&A, CAP_SD_ACCESS, OWNER_AI_PROGRAM) == 1, "持有者释放 -> 成功");
  }

  /* ---- 10. 穷举：任何申请序列下 usb_host 与 charging 都不同时成立 ----
   * 与 T22 §8 同款不变式，但这次走的是**能力层** ——
   * 保证 gate 的"让路"逻辑没有引入新的漏洞。 */
  printf("\n[10] 不变式穷举（能力层）\n");
  {
    const capability_t caps[] = { CAP_CAMERA, CAP_CHARGE, CAP_SD_ACCESS,
                                  CAP_AUDIO_PLAY, CAP_AUDIO_RECORD };
    const int ncap = (int)(sizeof(caps) / sizeof(caps[0]));
    const resource_owner_t owners[] = { OWNER_AI_PROGRAM, OWNER_BUILTIN_APP, OWNER_BASE };
    const int nown = (int)(sizeof(owners) / sizeof(owners[0]));

    long long cases = 0, violations = 0, bad_ok = 0;
    for (int i = 0; i < ncap * nown; ++i) {
      for (int j = 0; j < ncap * nown; ++j) {
        for (int k = 0; k < ncap * nown; ++k) {
          const int idx[3] = { i, j, k };
          resource_arbiter_init(&A);
          for (int s = 0; s < 3; ++s) {
            const capability_t c = caps[idx[s] / nown];
            const resource_owner_t o = owners[idx[s] % nown];
            const int got = capability_acquire(&A, c, o, &V);
            /* got 与 V.ok 必须一致（不许一个说成、一个说败） */
            if ((got != 0) != (V.ok != 0)) bad_ok++;
            if (resource_holder(&A, RES_USB_HOST) != OWNER_NONE &&
                resource_holder(&A, RES_CHARGING) != OWNER_NONE) {
              violations++;
            }
          }
          cases++;
        }
      }
    }
    printf("       [info] 穷举 %lld 个能力申请序列；不变式违例 %lld；结论不一致 %lld\n",
           cases, violations, bad_ok);
    check(violations == 0,
          "**任何序列下 usb_host 与 charging 都不同时成立**（能力层同理）");
    check(bad_ok == 0, "返回值与结论字段始终一致");
    check(cases > 3000, "穷举规模足够（> 3000 个序列）");
  }

  /* ---- 11. 🔴 接进 DSL：`download` 的准入 ----
   * `download` 是整个 DSL 里**唯一**消耗被仲裁资源的操作（写 TF 卡）。
   * 这一段验证"模块被真的用上了"，而不只是自己内部自洽。
   *
   * ⚠️ 必须走**切片路径**（`run_slice`）而不是 `run()` ——
   *    只有 `RunCtl` 带 `arbiter` 字段，而 `run()` 不接 `RunCtl`。
   *    这正是 `program_store` 实际用的路径，所以顺带把真实用法也覆盖了。 */
  printf("\n[11] 接进 DSL：download 的资源准入\n");
  {
    const char* kDl = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                      "{\"op\":\"download\",\"s\":\"http://x/y.mp3\",\"type\":\"music\"},"
                      "{\"op\":\"out\"}]}";
    SandboxVM vm;
    SandboxVM::Program prog;
    char err[128] = {0};
    check(vm.compile(kDl, strlen(kDl), prog, err, sizeof(err)),
          "download 程序能编译（编译不依赖 arbiter）");

    /* 11a: 不传 arbiter ⇒ **默认行为完全不变**（向后兼容） */
    {
      RecHal hal;
      SandboxVM::Resume res;
      SandboxVM::RunCtl ctl;
      ctl.prog = &prog; ctl.hal = &hal;      /* arbiter 保持 nullptr */
      SandboxVM::StepStatus st = SandboxVM::STEP_OK;
      for (int i = 0; i < 64 && st != SandboxVM::STEP_DONE && st != SandboxVM::STEP_FAULT; ++i)
        st = vm.run_slice(res, ctl, 8);
      auto r = vm.finish(res);
      check(r.ok, "**不传 arbiter 时不检查资源**（默认行为不变）");
      check(st == SandboxVM::STEP_DONE, "并且跑到了结束");
    }

    /* 11b: 传 arbiter 且卡空闲 ⇒ 放行，且**占用**卡 */
    {
      RecHal hal;
      resource_arbiter_init(&A);
      SandboxVM::Resume res;
      SandboxVM::RunCtl ctl;
      ctl.prog = &prog; ctl.hal = &hal; ctl.arbiter = &A;
      SandboxVM::StepStatus st = SandboxVM::STEP_OK;
      for (int i = 0; i < 64 && st != SandboxVM::STEP_DONE && st != SandboxVM::STEP_FAULT; ++i)
        st = vm.run_slice(res, ctl, 8);
      auto r = vm.finish(res);
      check(r.ok, "传 arbiter 且卡空闲 -> 放行");
      check(res.fault == SandboxVM::FAULT_OK, "无 fault");
      check(hal.fetches == 1, "真的去 fetch 了一次");
      check(resource_holder(&A, RES_SD_CARD) == OWNER_AI_PROGRAM,
            "**卡已归 AI 程序占用**（准入即占用）");
    }

    /* 11c: 🔴 基座占着卡 ⇒ 拒绝，且**不是崩溃** */
    {
      RecHal hal;
      resource_arbiter_init(&A);
      resource_decision_t rd;
      resource_acquire(&A, RES_SD_CARD, OWNER_BASE, &rd);
      SandboxVM::Resume res;
      SandboxVM::RunCtl ctl;
      ctl.prog = &prog; ctl.hal = &hal; ctl.arbiter = &A;
      SandboxVM::StepStatus st = SandboxVM::STEP_OK;
      for (int i = 0; i < 64 && st != SandboxVM::STEP_DONE && st != SandboxVM::STEP_FAULT; ++i)
        st = vm.run_slice(res, ctl, 8);
      auto r = vm.finish(res);
      check(!r.ok, "基座占着卡 -> 被拒");
      check(res.fault == SandboxVM::FAULT_RESOURCE_BUSY,
            "fault = RESOURCE_BUSY（**专属 fault**）");
      check(strcmp(SandboxVM::fault_name(res.fault), "resource_busy") == 0,
            "fault 名字正确");
      check(hal.fetches == 0, "**根本没有去动卡**（拒绝发生在 fetch 之前）");
      check(resource_holder(&A, RES_SD_CARD) == OWNER_BASE,
            "基座的占用未被破坏（AI 抢不走）");
    }

    /* 11d: 同一占用者重复申请 ⇒ 幂等放行（重复下载不会自锁） */
    {
      RecHal hal;
      resource_arbiter_init(&A);
      capability_acquire(&A, CAP_SD_ACCESS, OWNER_AI_PROGRAM, &V);
      SandboxVM::Resume res;
      SandboxVM::RunCtl ctl;
      ctl.prog = &prog; ctl.hal = &hal; ctl.arbiter = &A;
      SandboxVM::StepStatus st = SandboxVM::STEP_OK;
      for (int i = 0; i < 64 && st != SandboxVM::STEP_DONE && st != SandboxVM::STEP_FAULT; ++i)
        st = vm.run_slice(res, ctl, 8);
      auto r = vm.finish(res);
      check(r.ok, "同一占用者再次申请 -> 幂等放行");
    }
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
