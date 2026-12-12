/**
 * @file test_ai_selftest.cpp
 * @brief AI 自编程链路自检的宿主机测试。
 *
 * 这组用例的价值不在于"自检模块的代码对不对"，而在于**用真实实现**跑一遍
 * 自检的全部断言 —— 包括那三条**反向**断言（坏输入必须被拒）。
 *
 * 为什么反向断言最重要：一个失效的校验器（对坏输入也返回成功）会让整条链路
 * 的测试**静默通过**。所以这里额外做两件事：
 *   ① 用**真实**的 `sandbox_vm.compile()` / `build_payload::validate()` 跑；
 *   ② **人为注入一个"永远接受"的假校验器**，断言自检**必须报 FAIL** ——
 *      证明这组反向用例真的能抓住"校验器失效"，而不是碰巧通过。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include "ai_selftest.h"
#include "sandbox_vm.h"
#include "build_payload.h"
#include "hardware_hal.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 自检需要一个 HAL 才能 run；这里给一个最小实现（自检用的两段程序不碰硬件）。 */
struct NullH : public HardwareHal {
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
};
static NullH g_hal;

/* Program 约 9.4 KB ⇒ 必须 static，不能放栈上（与固件侧同一个理由）。 */
static SandboxVM::Program g_prog;

/* ── 真实依赖 ──────────────────────────────────────────────────────────── */
static int real_compile(const char* json, void* prog_out, char* err, size_t err_cap) {
  return sandbox_vm.compile(json, strlen(json), *(SandboxVM::Program*)prog_out,
                            err, err_cap) ? 1 : 0;
}
static int real_run(const void* prog, int32_t* result_out) {
  int32_t in[1] = {0};
  SandboxVM::RunResult r = sandbox_vm.run(*(const SandboxVM::Program*)prog,
                                          g_hal, in, 0, nullptr);
  if (result_out) *result_out = r.result;
  return r.ok ? 1 : 0;
}
static int real_validate(const char* payload) {
  build_payload::Result vr;
  return build_payload::validate(payload, "auto", vr) ? 1 : 0;
}

/* ── "永远接受"的假校验器：用来证明反向断言真的有效 ───────────────────── */
static int always_accept_compile(const char*, void*, char*, size_t) { return 1; }
static int always_accept_validate(const char*) { return 1; }

static ai_selftest_deps_t real_deps() {
  ai_selftest_deps_t d;
  d.compile = real_compile;
  d.run = real_run;
  d.validate = real_validate;
  d.prog_buf = &g_prog;
  d.prog_buf_size = sizeof(g_prog);
  return d;
}

int main() {
  printf("=== ai_selftest 自检链路测试（用真实实现）===\n\n");

  /* ---- 1. 全绿：真实实现下所有用例必须 PASS（不许有 FAIL）---- */
  printf("[1] 真实实现：自检应全绿\n");
  {
    ai_selftest_deps_t d = real_deps();
    ai_selftest_report_t rep;
    const int ok = ai_selftest_run(&d, &rep);
    char buf[1024];
    ai_selftest_render(&rep, buf, sizeof(buf));
    printf("%s", buf);
    check(rep.failed == 0, "没有 FAIL");
    check(rep.count >= 7, "用例数 >= 7（沙盒正向 2 + 编译器反向 2 + 入口 3）");
    check(rep.passed == rep.count - rep.skipped, "PASS 数 = 总数 - 跳过");
    check(ok == 1, "run() 返回 1（全通过）");
    /* 关键几步必须真的跑过（而不是被 SKIP 掉） */
    bool has_arith = false, has_loop = false, has_rej = false;
    for (int i = 0; i < rep.count; ++i) {
      const char* n = rep.cases[i].name;
      if (strstr(n, "arithmetic")) has_arith = true;
      if (strstr(n, "loop")) has_loop = true;
      if (strstr(n, "reject:")) { if (rep.cases[i].status == AI_SELFTEST_PASS) has_rej = true; }
    }
    check(has_arith && has_loop, "算术与控制流用例都在");
    check(has_rej, "至少一条反向用例真的 PASS（即坏输入确实被拒）");
  }

  /* ---- 2. 🔴 注入"永远接受"的校验器 ⇒ 反向用例必须报 FAIL ----
   * 这条是本测试的**核心**：它证明自检的反向断言不是装饰。
   * 一个不会红的自检等于没有自检 —— 它还会给出"链路正常"的错觉。 */
  printf("\n[2] 注入失效校验器：自检必须报 FAIL\n");
  {
    ai_selftest_deps_t d = real_deps();
    d.compile = always_accept_compile;      /* 坏输入也"编译成功" */
    ai_selftest_report_t rep;
    const int ok = ai_selftest_run(&d, &rep);
    check(rep.failed >= 2, "2 条编译器反向用例全部报 FAIL（编译器接受非法程序）");
    check(ok == 0, "run() 返回 0（有 FAIL）");
    /* 正向用例也会因为假编译器的 run 结果不对而失败或跳过，但**反向必须红** */
    bool neg_failed = false;
    for (int i = 0; i < rep.count; ++i)
      if (strstr(rep.cases[i].name, "reject:") &&
          rep.cases[i].status == AI_SELFTEST_FAIL) neg_failed = true;
    check(neg_failed, "至少一条 reject 用例报 FAIL（反向断言有效）");
  }

  /* ---- 3. 只有 validate 失效 ⇒ 入口那条反向用例必须报 FAIL ---- */
  printf("\n[3] 只有入口校验失效\n");
  {
    ai_selftest_deps_t d = real_deps();
    d.validate = always_accept_validate;
    ai_selftest_report_t rep;
    const int ok = ai_selftest_run(&d, &rep);
    check(rep.failed >= 1, "入口校验用例报 FAIL");
    check(ok == 0, "run() 返回 0");
    bool entry_failed = false;
    for (int i = 0; i < rep.count; ++i)
      if (strstr(rep.cases[i].name, "rejects junk") &&
          rep.cases[i].status == AI_SELFTEST_FAIL) entry_failed = true;
    check(entry_failed, "'rejects junk' 报 FAIL（散文被接受了）");
  }

  /* ---- 4. 依赖缺失 ⇒ SKIP 而不是 FAIL，且不算通过 ---- */
  printf("\n[4] 依赖未注入\n");
  {
    ai_selftest_deps_t d;
    memset(&d, 0, sizeof(d));
    ai_selftest_report_t rep;
    const int ok = ai_selftest_run(&d, &rep);
    check(rep.failed == 0, "无钩子 -> 没有 FAIL");
    check(rep.skipped > 0, "无钩子 -> 有 SKIP");
    check(ok == 1, "无 FAIL 即算通过（SKIP 不算失败）");

    check(ai_selftest_run(nullptr, &rep) == 0, "deps=nullptr -> 返回 0");
    check(ai_selftest_run(&d, nullptr) == 0, "out=nullptr -> 返回 0");
  }

  /* ---- 5. 渲染：不越界，且含汇总行 ---- */
  printf("\n[5] 报告渲染\n");
  {
    ai_selftest_deps_t d = real_deps();
    ai_selftest_report_t rep;
    ai_selftest_run(&d, &rep);

    char big[2048];
    const int n = ai_selftest_render(&rep, big, sizeof(big));
    check(n > 0 && n < (int)sizeof(big), "正常容量下渲染成功");
    check(strstr(big, "项：") != nullptr, "含汇总行");
    check(strstr(big, "PASS") != nullptr, "含 PASS 标记");

    /* 极小缓冲必须安全截断。用哨兵字节验证：渲染只允许写到 cap-1 且以 0 结尾，
     * 缓冲**之后**的字节不能被碰。
     * ⚠️ 第一版这里写的是"遍历缓冲、什么断言都没有"——那等于没测。
     *    现在在缓冲后放一个哨兵，检测越界写。 */
    struct { char buf[24]; char guard; } g;
    memset(&g, 0x7F, sizeof(g));
    const int sn = ai_selftest_render(&rep, g.buf, sizeof(g.buf));
    check(g.guard == 0x7F, "极小缓冲：**缓冲之后的哨兵字节未被改写**（不越界）");
    check(sn >= 0, "极小缓冲：渲染返回非负");
    check(memchr(g.buf, 0, sizeof(g.buf)) != nullptr,
          "极小缓冲：已写入的字符串以 0 结尾");
    check(ai_selftest_render(nullptr, g.buf, sizeof(g.buf)) == 0, "rep=nullptr -> 0");
    check(ai_selftest_render(&rep, g.buf, 0) == 0, "cap=0 -> 0");
  }

  /* ---- 6. 状态名可读 ---- */
  printf("\n[6] 状态名\n");
  {
    check(strcmp(ai_selftest_status_name(AI_SELFTEST_PASS), "PASS") == 0, "PASS");
    check(strcmp(ai_selftest_status_name(AI_SELFTEST_FAIL), "FAIL") == 0, "FAIL");
    check(strcmp(ai_selftest_status_name(AI_SELFTEST_SKIP), "SKIP") == 0, "SKIP");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
