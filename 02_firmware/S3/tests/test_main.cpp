/**
 * @file test_main.cpp
 * @brief C++ 宿主测试: 直接测试真实固件核心 io_engine.cpp + sandbox_vm.cpp
 * (而非 Python 镜像), 消除 C++/Python 漂移。
 *
 * 编译 (见 dev.py hosttest):
 *   g++ -std=c++11 -I<S3>/include -I<ArduinoJson>/src \
 *       test_main.cpp ../src/io_engine.cpp ../src/sandbox_vm.cpp -o host_test
 * 运行: ./host_test  (exit 0 = 全过)
 */
#include <cstdio>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include "io_engine.h"
#include "sandbox_vm.h"
#include "meme_library.h"   /* MIG(ML-0292)：show_meme 用到的情绪/标签常量 */
#include "meme_render.h"    /* v0.8.63：meme_show_status_t / _name() ——
                             * 用来断言"每种失败原因映射到正确的 fault" */
#include "capability_gate.h"
#include "gnss_parse.h"

static int g_pass = 0, g_fail = 0;
static void check(bool cond, const char* name) {
  if (cond) { g_pass++; printf("  PASS %s\n", name); }
  else { g_fail++; printf("  FAIL %s\n", name); }
}

/* 记录型 HAL: 捕获动作调用顺序与参数 */
struct RecHal : public HardwareHal {
  std::vector<std::string> log;
  void rec(const char* s) { log.push_back(s); }
  void led_set(uint32_t rgb) override { char b[32]; snprintf(b, 32, "led_set:%06X", rgb); rec(b); }
  void led_flash(uint32_t rgb, uint16_t c, uint16_t p) override {
    char b[48]; snprintf(b, 48, "led_flash:%06X:%d:%d", rgb, c, p); rec(b);
  }
  void led_pulse(uint32_t rgb, uint16_t d) override { char b[32]; snprintf(b, 32, "led_pulse:%06X:%d", rgb, d); rec(b); }
  void beep(uint16_t f, uint16_t d) override { char b[32]; snprintf(b, 32, "beep:%d:%d", f, d); rec(b); }
  /* MIG(ML-0287)：震动**单独**记一条，与 beep 分开。
   * 二者在真机上走同一个马达，但语义不同（beep 是"借道"，vibrate 是"表达"）。
   * 测试必须能区分它们，否则这个动词加了也等于没加。 */
  void vibrate(uint16_t d) override { char b[32]; snprintf(b, 32, "vibrate:%d", d); rec(b); }
  void ui_page(UiPage p) override { char b[16]; snprintf(b, 16, "page:%d", (int)p); rec(b); }
  void ui_face(Face f) override { char b[16]; snprintf(b, 16, "face:%d", (int)f); rec(b); }
  void ui_text(const char* t) override { rec((std::string("text:") + (t ? t : "")).c_str()); }
  void a2dp_mute(bool on) override { rec(on ? "a2dp_mute:1" : "a2dp_mute:0"); }
  void a2dp_volume(uint8_t v) override { char b[16]; snprintf(b, 16, "vol:%d", v); rec(b); }
  void mp3_control(Mp3Cmd c) override { char b[16]; snprintf(b, 16, "mp3:%d", (int)c); rec(b); }
  void backlight(uint8_t l) override { char b[16]; snprintf(b, 16, "bl:%d", l); rec(b); }
  void timer_set(const char* n, uint32_t s) override { char b[48]; snprintf(b, 48, "timer:%s:%u", n ? n : "", s); rec(b); }
  void system_action(SystemAction a) override { rec("sys"); }
  int32_t sensor_read(SensorId id) override { return 123; }
  int32_t input_read(InputSrc s) override { return (s == InputSrc::KEY1) ? 1 : 0; }
  void notify(uint32_t e) override { char b[24]; snprintf(b, 24, "notify:%u", e); rec(b); }
  void hid_mouse_move(int16_t dx, int16_t dy) override { char b[32]; snprintf(b, 32, "hid_move:%d:%d", dx, dy); rec(b); }
  void hid_mouse_click(uint8_t b) override { char c[24]; snprintf(c, 24, "hid_click:%d", b); rec(c); }
  void hid_keyboard(uint8_t k, uint8_t p) override { char c[32]; snprintf(c, 32, "hid_key:%d:%d", k, p); rec(c); }
  void cv_text(uint8_t slot, const char* txt) override {
    char b[160]; snprintf(b, sizeof(b), "cv_text:%u:%s", (unsigned)slot, txt ? txt : ""); rec(b);
  }
  void cv_val(uint8_t slot, int32_t v) override {
    char b[48]; snprintf(b, sizeof(b), "cv_val:%u:%d", (unsigned)slot, (int)v); rec(b);
  }
  void cv_color(uint8_t slot, uint32_t rgb) override {
    char b[48]; snprintf(b, sizeof(b), "cv_color:%u:%06X", (unsigned)slot, (unsigned)(rgb & 0xFFFFFFu)); rec(b);
  }
};

static const char* RULE_JSON =
  "{\"schema_version\":\"1.0.0\",\"name\":\"按键1闪灯\",\"rules\":["
  "{\"id\":\"r1\",\"priority\":0,\"when\":{\"type\":\"key_press\",\"key\":\"KEY1\",\"mode\":\"single\"},"
  "\"then\":[{\"do\":\"led_flash\",\"color\":[255,0,0],\"count\":3,\"period_ms\":150},"
  "{\"do\":\"beep\",\"freq_hz\":880,\"duration_ms\":200}]}]}";

static const char* CALC_JSON =
  "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"calc\",\"inputs\":{\"x\":4},"
  "\"code\":[{\"op\":\"load\",\"k\":\"x\"},{\"op\":\"dup\"},{\"op\":\"mul\"},"
  "{\"op\":\"mulc\",\"n\":3},{\"op\":\"load\",\"k\":\"x\"},{\"op\":\"mulc\",\"n\":5},"
  "{\"op\":\"add\"},{\"op\":\"addc\",\"n\":7},{\"op\":\"out\"}]}";

static const char* LOOP_JSON =
  "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"sum\",\"code\":["
  "{\"op\":\"loadc\",\"n\":0},{\"op\":\"store\",\"k\":\"sum\"},"
  "{\"op\":\"loadc\",\"n\":1},{\"op\":\"store\",\"k\":\"i\"},"
  "{\"op\":\"label\",\"id\":\"L\"},"
  "{\"op\":\"load\",\"k\":\"i\"},{\"op\":\"loadc\",\"n\":6},{\"op\":\"lt\"},"
  "{\"op\":\"jz\",\"target\":\"end\"},"
  "{\"op\":\"load\",\"k\":\"sum\"},{\"op\":\"load\",\"k\":\"i\"},{\"op\":\"add\"},{\"op\":\"store\",\"k\":\"sum\"},"
  "{\"op\":\"load\",\"k\":\"i\"},{\"op\":\"loadc\",\"n\":1},{\"op\":\"add\"},{\"op\":\"store\",\"k\":\"i\"},"
  "{\"op\":\"jmp\",\"target\":\"L\"},"
  "{\"op\":\"label\",\"id\":\"end\"},"
  "{\"op\":\"load\",\"k\":\"sum\"},{\"op\":\"out\"}]}";

static void test_io_engine() {
  printf("[io_engine]\n");
  RecHal hal;
  IoRuleEngine eng(hal);

  char err[128] = {0};
  check(eng.load(RULE_JSON, strlen(RULE_JSON), err, sizeof(err)), "装载合法规则");

  IoRuleEngine::Event ev;
  ev.type = IoRuleEngine::TriggerType::KEY_PRESS;
  ev.key = 1; ev.mode = IoRuleEngine::KeyMode::SINGLE; ev.value = 1;
  auto r = eng.dispatch(ev);
  check(r.matched && r.ok, "KEY1 触发匹配");
  check(hal.log.size() == 2 &&
        hal.log[0] == "led_flash:FF0000:3:150" &&
        hal.log[1] == "beep:880:200", "动作按序执行 (led_flash->beep)");

  hal.log.clear();
  IoRuleEngine::Event ev2 = ev; ev2.key = 2;
  auto r2 = eng.dispatch(ev2);
  check(!r2.matched && hal.log.empty(), "KEY2 不触发");

  /* 非法动作拒绝 */
  IoRuleEngine eng2(hal);
  const char* bad = "{\"schema_version\":\"1.0.0\",\"rules\":[{\"id\":\"x\","
                    "\"when\":{\"type\":\"key_press\",\"key\":\"KEY1\"},\"then\":[{\"do\":\"evil\"}]}]}";
  check(!eng2.load(bad, strlen(bad), err, sizeof(err)), "非法动作被拒绝");

  /* 越界颜色拒绝 */
  const char* badc = "{\"schema_version\":\"1.0.0\",\"rules\":[{\"id\":\"x\","
                     "\"when\":{\"type\":\"key_press\",\"key\":\"KEY1\"},\"then\":[{\"do\":\"led_set\",\"color\":[999,0,0]}]}]}";
  check(!eng2.load(badc, strlen(badc), err, sizeof(err)), "越界颜色被拒绝");
}

static void test_sandbox_vm() {
  printf("[sandbox_vm]\n");
  RecHal hal;
  SandboxVM vm;
  SandboxVM::Program prog;
  char err[128] = {0};

  check(vm.compile(CALC_JSON, strlen(CALC_JSON), prog, err, sizeof(err)), "编译计算器");
  auto r = vm.run(prog, hal, nullptr, 0, nullptr);
  check(r.ok && r.result == 75, "计算器 f(4)=75");

  SandboxVM::Program loop;
  check(vm.compile(LOOP_JSON, strlen(LOOP_JSON), loop, err, sizeof(err)), "编译循环求和");
  auto rl = vm.run(loop, hal, nullptr, 0, nullptr);
  check(rl.ok && rl.result == 15, "循环求和 1..5=15");

  const char* div0 = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                     "{\"op\":\"loadc\",\"n\":1},{\"op\":\"loadc\",\"n\":0},{\"op\":\"div\"},{\"op\":\"out\"}]}";
  SandboxVM::Program p2;
  vm.compile(div0, strlen(div0), p2, err, sizeof(err));
  auto r2 = vm.run(p2, hal, nullptr, 0, nullptr);
  check(!r2.ok && r2.fault == SandboxVM::FAULT_DIV0, "除零故障");

  const char* infloop = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                        "{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"jmp\",\"target\":\"L\"}]}";
  SandboxVM::Program p3;
  vm.compile(infloop, strlen(infloop), p3, err, sizeof(err));
  auto r3 = vm.run(p3, hal, nullptr, 0, nullptr);
  check(!r3.ok && r3.fault == SandboxVM::FAULT_BUDGET, "指令预算耗尽");

  /* ── MIG(ML-0287)：震动动词 + **硬上限** ──────────────────────────────
   * 感觉类能力必须有上限：否则 AI 可以写"一直震"。
   * 而且上限必须由代码 clamp，不能只靠提示词劝 ——
   * 所以这里直接断言**越过上限的输入被夹住**，而不是断言"提示词说了别超"。 */
  {
    const char* vib = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                      "{\"op\":\"vibrate\",\"ms\":120},{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}";
    SandboxVM::Program pv;
    hal.log.clear();
    check(vm.compile(vib, strlen(vib), pv, err, sizeof(err)), "编译 vibrate 程序");
    auto rv = vm.run(pv, hal, nullptr, 0, nullptr);
    check(rv.ok, "vibrate 程序跑通");
    check(hal.log.size() == 1 && hal.log[0] == "vibrate:120",
          "震动时长原样送达 HAL（120ms）");

    /* 越界：请求 999999ms 必须被**夹到上限**，且**不报错** ——
     * "要求过头"不是"程序坏了"，让整个程序 fault 反而是错的。 */
    const char* over = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                       "{\"op\":\"vibrate\",\"ms\":999999},{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}";
    SandboxVM::Program po;
    hal.log.clear();
    check(vm.compile(over, strlen(over), po, err, sizeof(err)), "编译超上限 vibrate");
    auto ro = vm.run(po, hal, nullptr, 0, nullptr);
    check(ro.ok, "超上限**不算故障**（夹住即可，程序继续跑）");
    char expect[32];
    snprintf(expect, sizeof(expect), "vibrate:%u", (unsigned)SandboxVM::VIBRATE_MS_MAX);
    check(hal.log.size() == 1 && hal.log[0] == expect,
          "超上限被夹到 VIBRATE_MS_MAX（2000ms）");

    /* 负数 => 0（= 设备默认时长），同样不 fault */
    const char* neg = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                      "{\"op\":\"vibrate\",\"ms\":-5},{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}";
    SandboxVM::Program pn;
    hal.log.clear();
    vm.compile(neg, strlen(neg), pn, err, sizeof(err));
    auto rn = vm.run(pn, hal, nullptr, 0, nullptr);
    check(rn.ok, "负数时长不算故障");
    check(hal.log.size() == 1 && hal.log[0] == "vibrate:0",
          "负数被夹到 0（0 = 用设备默认时长）");

    /* 省略 ms 也要能用（默认 0） */
    const char* nom = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                      "{\"op\":\"vibrate\"},{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}";
    SandboxVM::Program pm;
    hal.log.clear();
    check(vm.compile(nom, strlen(nom), pm, err, sizeof(err)), "省略 ms 也能编译");
    auto rm = vm.run(pm, hal, nullptr, 0, nullptr);
    check(rm.ok && hal.log.size() == 1 && hal.log[0] == "vibrate:0",
          "省略 ms -> 0（设备默认）");
  }

  const char* ovf = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                    "{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"loadc\",\"n\":1},{\"op\":\"jmp\",\"target\":\"L\"}]}";
  SandboxVM::Program povf;
  vm.compile(ovf, strlen(ovf), povf, err, sizeof(err));
  auto r4 = vm.run(povf, hal, nullptr, 0, nullptr);
  check(!r4.ok && r4.fault == SandboxVM::FAULT_STACK_O, "栈上溢故障");

  /* IO 动作 */
  const char* io = "{\"format\":\"cpet-dsl\",\"version\":2,\"strings\":[\"你好\"],"
                   "\"code\":[{\"op\":\"beep\",\"freq\":440,\"dur\":100},"
                   "{\"op\":\"text\",\"s\":\"你好\"},{\"op\":\"led_set\",\"color\":[255,0,0]},{\"op\":\"out\"}]}";
  SandboxVM::Program p5;
  hal.log.clear();
  vm.compile(io, strlen(io), p5, err, sizeof(err));
  vm.run(p5, hal, nullptr, 0, nullptr);
  check(hal.log.size() == 3 && hal.log[0] == "beep:440:100" &&
        hal.log[1] == "text:你好" && hal.log[2] == "led_set:FF0000", "IO 动作执行");
}

static int32_t run_prog(SandboxVM& vm, HardwareHal& hal, const char* json,
                        SandboxVM::RunResult* out) {
  SandboxVM::Program p;
  char err[128] = {0};
  if (!vm.compile(json, strlen(json), p, err, sizeof(err))) {
    printf("  [compile err] %s\n", err);
    out->ok = false;
    return 0;
  }
  *out = vm.run(p, hal, nullptr, 0, nullptr);
  return out->result;
}

/* MIG(ML-0292)：记录 `show_meme` 参数的 HAL 桩。
 * 定义在 test_sandbox_vm_ops 之前 —— 那段用例把它并入了本组。 */
struct MemeHal : public HardwareHal {
  int calls = 0;
  int last_mode = -1, last_mood = -1, last_builtin = -1;
  uint16_t last_tags = 0xFFFF;
  int ret = 1;                       /* 默认"显示成功" */
  /* 🔴 v0.8.63：桩要能**指定失败原因**，否则测不出"两种缺口分得开"。
   *    `status` 由用例设定，`meme_show` 原样回填 —— 这样用例可以
   *    逐一枚举每种失败，断言沙盒给出**对应**的 fault。 */
  int status = MEME_SHOW_STATUS_ERR_NO_PROVIDER;
  int last_status_seen = -1;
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
  bool media_fetch(const char*, uint8_t, const char*) override { return true; }
  int meme_show(int mode, int mood, uint16_t tags, int builtin_only,
                int* out_status) override {
    ++calls; last_mode = mode; last_mood = mood; last_tags = tags; last_builtin = builtin_only;
    /* 如实回填用例设定的原因；成功后原因应当是 OK。 */
    last_status_seen = ret ? MEME_SHOW_STATUS_OK : status;
    if (out_status) *out_status = last_status_seen;
    return ret;
  }
};

static void test_sandbox_vm_ops() {
  printf("[sandbox_vm 全指令覆盖]\n");
  RecHal hal;
  SandboxVM vm;
  SandboxVM::RunResult r;
  int32_t v;

  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
    "{\"op\":\"loadc\",\"n\":5},{\"op\":\"call\",\"target\":\"dbl\"},{\"op\":\"out\"},"
    "{\"op\":\"label\",\"id\":\"dbl\"},{\"op\":\"dup\"},{\"op\":\"add\"},{\"op\":\"ret\"}]}", &r);
  check(r.ok && v == 10, "CALL/RET 子程序 double(5)=10");

  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":10},{\"op\":\"loadc\",\"n\":3},{\"op\":\"sub\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 7, "SUB 10-3=7");
  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":10},{\"op\":\"loadc\",\"n\":3},{\"op\":\"mod\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 1, "MOD 10%3=1");
  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":5},{\"op\":\"neg\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == -5, "NEG -5");
  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":10},{\"op\":\"addc\",\"n\":5},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 15, "ADDC 10+5=15");

  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":3},{\"op\":\"loadc\",\"n\":5},{\"op\":\"lt\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 1, "LT 3<5=1");
  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":3},{\"op\":\"loadc\",\"n\":5},{\"op\":\"gt\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 0, "GT 3>5=0");
  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":5},{\"op\":\"loadc\",\"n\":5},{\"op\":\"eq\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 1, "EQ 5==5=1");
  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":5},{\"op\":\"loadc\",\"n\":5},{\"op\":\"ne\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 0, "NE 5!=5=0");
  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":5},{\"op\":\"loadc\",\"n\":5},{\"op\":\"le\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 1, "LE 5<=5=1");
  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":5},{\"op\":\"loadc\",\"n\":5},{\"op\":\"ge\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 1, "GE 5>=5=1");

  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":1},{\"op\":\"loadc\",\"n\":0},{\"op\":\"or\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 1, "OR 1||0=1");
  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":1},{\"op\":\"loadc\",\"n\":0},{\"op\":\"and\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 0, "AND 1&&0=0");
  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":0},{\"op\":\"not\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 1, "NOT !0=1");

  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":1},{\"op\":\"loadc\",\"n\":2},{\"op\":\"swap\"},{\"op\":\"sub\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 1, "SWAP 后 2-1=1");
  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":1},{\"op\":\"loadc\",\"n\":2},{\"op\":\"drop\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 1, "DROP 后栈顶=1");

  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"mem_wr\",\"key\":0,\"value\":42},{\"op\":\"mem_rd\",\"key\":0},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 42, "MEM_WR/RD 往返 42");

  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"rand\",\"n\":10},{\"op\":\"out\"}]}", &r);
  check(r.ok && v >= 0 && v < 10, "RAND 0..9 有界");

  hal.log.clear();
  run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"notify\",\"event\":7},{\"op\":\"out\"}]}", &r);
  check(r.ok && hal.log.size() == 1 && hal.log[0] == "notify:7", "NOTIFY 事件");

  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"sensor\",\"id\":\"temperature\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 123, "SENSOR 只读 123");
  v = run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"input\",\"src\":\"key1\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && v == 1, "INPUT KEY1=1");

  hal.log.clear();
  run_prog(vm, hal, "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
    "{\"op\":\"page\",\"id\":\"env\"},{\"op\":\"face\",\"id\":\"sad\"},{\"op\":\"a2dp_vol\",\"v\":30},"
    "{\"op\":\"mp3_ctrl\",\"cmd\":\"pause\"},{\"op\":\"out\"}]}", &r);
  check(r.ok && hal.log.size() == 4 && hal.log[0] == "page:2" && hal.log[1] == "face:1" &&
        hal.log[2] == "vol:30" && hal.log[3] == "mp3:2", "IO page/face/vol/mp3");

  const char* deep = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
    "{\"op\":\"call\",\"target\":\"L\"},{\"op\":\"label\",\"id\":\"L\"},"
    "{\"op\":\"call\",\"target\":\"L\"},{\"op\":\"out\"}]}";
  run_prog(vm, hal, deep, &r);
  check(!r.ok && r.fault == SandboxVM::FAULT_CALL, "调用深度超限 fault");
  /* ---- MIG(ML-0292)：show_meme 区段（并入本组，避免新增套件与改计数）---- */

  SandboxVM vm2;   /* show_meme 区段复用 */
  char err2[192] = {0};

  /* ① 基本：情绪与标签都送到 HAL，且数值正确 */
  {
    MemeHal hal;
    SandboxVM::Program p;
    const char* js = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"show_meme\",\"mood\":\"bored\",\"tag\":\"tease\",\"builtin_only\":1},"
      "{\"op\":\"out\"}]}";
    check(vm2.compile(js, strlen(js), p, err2, sizeof(err2)), "show_meme 能编译");
    vm2.run(p, hal, nullptr, 0, nullptr);
    check(hal.calls == 1, "HAL 被调用了一次");
    check(hal.last_mood == (int)MEME_MOOD_BORED, "**情绪索引正确送到**（bored -> 4）");
    check(hal.last_tags == MEME_TAG_TEASE, "**标签掩码正确送到**");
    check(hal.last_builtin == 1, "builtin_only 送到");
    check(hal.last_mode == 0, "mode = 0（按情绪显示）");
  }

  /* ② 省略 tag/builtin_only：默认不限标签、允许下载 */
  {
    MemeHal hal;
    SandboxVM::Program p;
    const char* js = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"show_meme\",\"mood\":\"calm\"},{\"op\":\"out\"}]}";
    check(vm2.compile(js, strlen(js), p, err2, sizeof(err2)), "省略可选参数也能编译");
    vm2.run(p, hal, nullptr, 0, nullptr);
    check(hal.last_tags == 0, "省略 tag -> 掩码 0（不限标签）");
    check(hal.last_builtin == 0, "省略 builtin_only -> 0");
    check(hal.last_mood == (int)MEME_MOOD_CALM, "情绪正确");
  }

  /* ③ 🔴 名字写错必须**编译期失败**，且错误信息里带上写错的名字 ——
   *    AI 才可能自己改对。放到运行期就成了一次静默的"没找到合适的图"。 */
  {
    SandboxVM::Program p;
    const char* bad_mood = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"show_meme\",\"mood\":\"bord\"},{\"op\":\"out\"}]}";
    err2[0] = 0;
    check(!vm2.compile(bad_mood, strlen(bad_mood), p, err2, sizeof(err2)),
          "**未知情绪 -> 编译失败**");
    check(strstr(err2, "bord") != nullptr, "**错误信息里带上了写错的名字**");
    printf("       [info] 未知情绪报错: %s\n", err2);

    const char* bad_tag = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"show_meme\",\"mood\":\"calm\",\"tag\":\"funnny\"},{\"op\":\"out\"}]}";
    err2[0] = 0;
    check(!vm2.compile(bad_tag, strlen(bad_tag), p, err2, sizeof(err2)),
          "**未知标签 -> 编译失败**");
    check(strstr(err2, "funnny") != nullptr, "错误信息里带上了写错的标签名");

    /* 组合里有一段不认识，同样整条编不过（与 meme_tag_from_name 的契约一致） */
    const char* half_bad = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"show_meme\",\"mood\":\"calm\",\"tag\":\"funny|nope\"},{\"op\":\"out\"}]}";
    check(!vm2.compile(half_bad, strlen(half_bad), p, err2, sizeof(err2)),
          "**组合里有一段不认识 -> 整体编译失败**");

    /* 缺少 mood 也是编译错误（不能悄悄显示一张无关的图） */
    const char* no_mood = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"show_meme\",\"tag\":\"funny\"},{\"op\":\"out\"}]}";
    check(!vm2.compile(no_mood, strlen(no_mood), p, err2, sizeof(err2)),
          "**缺少 mood -> 编译失败**");
  }

  /* ④ 🔴 两种缺口必须**分得开** —— 这是 v0.8.63 修的核心。
   *
   *    原来这里把所有失败都当 `no_match`（内容缺口）。
   *    但"取不到字节"/"解不开"是**部署缺口**：日志该指向"查卡/查固件"，
   *    而不是"去补素材"。方向指反了，用户会白费功夫且查不出真相。
   *
   *    下面逐一把每种 `meme_show_status_t` 喂给沙盒，断言映射结果。 */
  {
    struct Case { int status; uint8_t want; const char* why; } cases[] = {
      { MEME_SHOW_STATUS_ERR_NO_CANDIDATE,
        SandboxVM::FAULT_NO_MATCH,    "检索为空 -> 内容缺口（补素材）" },
      { MEME_SHOW_STATUS_ERR_NO_PROVIDER,
        SandboxVM::FAULT_NO_PROVIDER, "通路没接 -> 部署缺口（查固件）" },
      { MEME_SHOW_STATUS_ERR_ALL_UNREADABLE,
        SandboxVM::FAULT_NO_PROVIDER, "取不到字节 -> 部署缺口（查卡）" },
      { MEME_SHOW_STATUS_ERR_ALL_UNDECODABLE,
        SandboxVM::FAULT_NO_PROVIDER, "解不开 -> 部署缺口（查文件）" },
      { MEME_SHOW_STATUS_ERR_NO_CANVAS,
        SandboxVM::FAULT_NO_PROVIDER, "画布未就绪 -> 部署缺口（查内存）" },
    };
    int all_ok = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      MemeHal hal;
      hal.ret = 0;                     /* HAL 说"没显示出来" */
      hal.status = cases[i].status;    /* 而原因是这一种 */
      SandboxVM::Program p;
      const char* js = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"show_meme\",\"mood\":\"calm\"},{\"op\":\"out\"}]}";
      if (!vm2.compile(js, strlen(js), p, err2, sizeof(err2))) { all_ok = 0; continue; }
      auto r = vm2.run(p, hal, nullptr, 0, nullptr);
      const int want = (int)cases[i].want;
      printf("       [info] status=%-20s -> fault=%-14s %s\n",
             meme_show_status_name((meme_show_status_t)cases[i].status),
             SandboxVM::fault_name(r.fault), cases[i].why);
      if (r.ok || (int)r.fault != want) all_ok = 0;
    }
    check(all_ok, "**每种失败原因都映射到正确的 fault**（内容缺口 vs 部署缺口分得开）");

    /* 单点重述最关键的一条：**只有 no_candidate 算内容缺口**。 */
    {
      MemeHal hal;
      hal.ret = 0;
      hal.status = MEME_SHOW_STATUS_ERR_NO_CANDIDATE;
      SandboxVM::Program p;
      const char* js = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"show_meme\",\"mood\":\"calm\"},{\"op\":\"out\"}]}";
      vm2.compile(js, strlen(js), p, err2, sizeof(err2));
      auto r = vm2.run(p, hal, nullptr, 0, nullptr);
      check(r.fault == SandboxVM::FAULT_NO_MATCH, "检索为空 -> **no_match**");
      check(strcmp(SandboxVM::fault_name(r.fault), "no_match") == 0, "fault 名字正确");
    }

    /* 而"取不到字节"绝不能报成 no_match —— 那会把用户指向补素材。 */
    {
      MemeHal hal;
      hal.ret = 0;
      hal.status = MEME_SHOW_STATUS_ERR_ALL_UNREADABLE;
      SandboxVM::Program p;
      const char* js = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"show_meme\",\"mood\":\"calm\"},{\"op\":\"out\"}]}";
      vm2.compile(js, strlen(js), p, err2, sizeof(err2));
      auto r = vm2.run(p, hal, nullptr, 0, nullptr);
      check(r.fault != SandboxVM::FAULT_NO_MATCH,
            "**取不到字节绝不报 no_match**（否则用户会去补本来就在的素材）");
      check(r.fault == SandboxVM::FAULT_NO_PROVIDER, "而是 no_provider（查卡/查固件）");
    }
  }

  /* ⑤ 默认 HAL（未实现）必须报 **no_provider**，而不是静默画个空白，
   *    也不是 no_match（那是把"固件没接通路"说成"素材没有"）。
   *    基类默认就把 out_status 填成 no_provider —— 见 hardware_hal.h。 */
  {
    NullHal hal;
    SandboxVM::Program p;
    const char* js = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"show_meme\",\"mood\":\"excited\"},{\"op\":\"out\"}]}";
    check(vm2.compile(js, strlen(js), p, err2, sizeof(err2)), "编译成功");
    auto r = vm2.run(p, hal, nullptr, 0, nullptr);
    check(r.fault == SandboxVM::FAULT_NO_PROVIDER,
          "**默认 HAL 报 no_provider**（部署缺口：这台设备还没有显示通路）");
  }

  /* ⑥ 资源准入：基座占着卡时被拒，且是 resource_busy（可解释，非崩溃） */
  {
    MemeHal hal;
    static resource_arbiter_t arb;
    resource_arbiter_init(&arb);
    resource_decision_t rd;
    resource_acquire(&arb, RES_SD_CARD, OWNER_BASE, &rd);
    SandboxVM::Program p;
    const char* js = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"show_meme\",\"mood\":\"calm\"},{\"op\":\"out\"}]}";
    check(vm2.compile(js, strlen(js), p, err2, sizeof(err2)), "编译成功");
    SandboxVM::RunCtl ctl;
    ctl.prog = &p; ctl.hal = &hal; ctl.arbiter = &arb;
    SandboxVM::Resume res;
    SandboxVM::StepStatus st = SandboxVM::STEP_OK;
    for (int i = 0; i < 64 && st != SandboxVM::STEP_DONE && st != SandboxVM::STEP_FAULT; ++i)
      st = vm2.run_slice(res, ctl, 8);
    check(res.fault == SandboxVM::FAULT_RESOURCE_BUSY,
          "**基座占着卡 -> resource_busy**（不是 no_match）");
    check(hal.calls == 0, "**根本没去取图**（拒绝发生在取字节之前）");
  }

  /* ⑦ 指令编号与名字一致（契约：清单/实现/名字三处对齐） */
  {
    check(strcmp(SandboxVM::op_name(SandboxVM::OP_SHOW_MEME), "show_meme") == 0,
          "op_name(OP_SHOW_MEME) == \"show_meme\"");
    check((int)SandboxVM::OP_SHOW_MEME <= (int)SandboxVM::OP_IO_LAST,
          "**新动词落在 IO 段内**（OP_IO_LAST 已下移）");
  }

  /* ---- MIG(ML-0303)：DSL 版本上界 ----
   *
   * `"version"` 以前**完全没被读**（实测 sandbox_vm.cpp 里没有它），
   * 而提示词的 schema 里就有它 —— 一个"认真填但被无视"的字段。
   *
   * 现在它是**上界**：高于本固件支持的版本一律拒绝。
   * ⚠️ **不是"必须等于"**：低版本（或没写 version 的老 blob）必须仍能跑，
   * 因为它们是**已经落盘的 AI 产物**，拒绝等于把用户的东西弄没。 */
  printf("\n[dsl_version]\n");
  {
    SandboxVM::Program vp;
    char verr[192] = {0};

    const int kMax = (int)SandboxVM::CPET_DSL_VERSION;
    printf("       [info] 本固件支持的 DSL 版本 = %d\n", kMax);

    /* ① 恰好等于上界 -> 通过 */
    {
      char js[192];
      snprintf(js, sizeof(js), "{\"format\":\"cpet-dsl\",\"version\":%d,\"code\":["
               "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}", kMax);
      check(vm2.compile(js, strlen(js), vp, verr, sizeof(verr)),
            "**等于上界 -> 通过**");
    }
    /* ② 高于上界 -> 拒绝，且说明原因与两个版本号 */
    {
      char js[192];
      snprintf(js, sizeof(js), "{\"format\":\"cpet-dsl\",\"version\":%d,\"code\":["
               "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}", kMax + 1);
      verr[0] = 0;
      check(!vm2.compile(js, strlen(js), vp, verr, sizeof(verr)),
            "**高于上界 -> 拒绝**");
      printf("       [info] 拒绝信息: %s\n", verr);
      check(strstr(verr, "版本") != nullptr, "错误信息说明了是版本问题");
      /* 两个版本号都要出现，用户才知道该刷到什么 */
      char want[32];
      snprintf(want, sizeof(want), "%d", kMax + 1);
      check(strstr(verr, want) != nullptr, "带上了 blob 的版本号");
      snprintf(want, sizeof(want), "%d", kMax);
      check(strstr(verr, want) != nullptr, "也带上了本固件支持的版本号");
    }
    /* ③ 低于上界 -> 通过（老 blob 必须还能跑） */
    {
      check(vm2.compile("{\"format\":\"cpet-dsl\",\"version\":1,\"code\":["
                        "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}",
                        strlen("{\"format\":\"cpet-dsl\",\"version\":1,\"code\":["
                               "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}"),
                        vp, verr, sizeof(verr)),
            "**低于上界 -> 通过**（已落盘的老程序不能被弄没）");
    }
    /* ④ 完全没写 version -> 通过（version 是后加的字段，老 blob 可能没有） */
    check(vm2.compile("{\"format\":\"cpet-dsl\",\"code\":["
                      "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}",
                      strlen("{\"format\":\"cpet-dsl\",\"code\":["
                             "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}"),
                      vp, verr, sizeof(verr)),
          "**没写 version -> 通过**（不能因为缺字段就拒绝老 blob）");
    /* ⑤ 非整数 version 也不能崩，且按 0（低于上界）处理 */
    check(vm2.compile("{\"format\":\"cpet-dsl\",\"version\":\"x\",\"code\":["
                      "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}",
                      strlen("{\"format\":\"cpet-dsl\",\"version\":\"x\",\"code\":["
                             "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}"),
                      vp, verr, sizeof(verr)),
          "**version 不是整数 -> 按 0 处理（不崩、不误拒）**");
    /* ⑥ 负数版本同样按低于上界处理 */
    check(vm2.compile("{\"format\":\"cpet-dsl\",\"version\":-1,\"code\":["
                      "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}",
                      strlen("{\"format\":\"cpet-dsl\",\"version\":-1,\"code\":["
                             "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}"),
                      vp, verr, sizeof(verr)),
          "负版本 -> 通过（不误拒）");
  }
  /* ---- MIG(ML-0295)：app_invoke 区段（T3 调用 T2）----
   *
   * 重点不在"能编译"，而在两件事：
   *   ① **不在白名单的组合必须编译失败**，且错误信息里带上那个组合 ——
   *      AI 才可能自己改对（与 show_meme 同一套做法）；
   *   ② 授权了但**资源忙**时要报 `resource_busy` 而**不是** `not_authorized` ——
   *      权限问题与时序问题让 AI 采取的行动完全不同。 */
  printf("\n[app_invoke]\n");
  {
    RecHal h2;

    /* ① 授权组合：编译通过，并把 1 压栈 */
    SandboxVM::Program ap;
    const char* ok_js = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"app_invoke\",\"app\":\"music\",\"action\":\"pause\"},"
      "{\"op\":\"out\"}]}";
    check(vm2.compile(ok_js, strlen(ok_js), ap, err2, sizeof(err2)),
          "**授权组合 music.pause 能编译**");
    auto r_ok = vm2.run(ap, h2, nullptr, 0, nullptr);
    check(r_ok.ok, "运行正常结束");
    printf("       [info] app_invoke 结果 = %d（期望 1）\n", r_ok.result);
    check(r_ok.result == 1, "**把 1(受理) 压栈**（供程序继续判断）");

    /* ② 🔴 不在白名单的组合必须**编译失败** */
    struct AppBad { const char* js; const char* what; };
    const AppBad abads[] = {
      { "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"app_invoke\",\"app\":\"music\",\"action\":\"set_playlist\"},"
        "{\"op\":\"out\"}]}", "music.set_playlist（明确不给 AI）" },
      { "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"app_invoke\",\"app\":\"music\",\"action\":\"current_track\"},"
        "{\"op\":\"out\"}]}", "music.current_track（查询=内部状态）" },
      { "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"app_invoke\",\"app\":\"gallery\",\"action\":\"delete\"},"
        "{\"op\":\"out\"}]}", "gallery.delete" },
      { "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"app_invoke\",\"app\":\"nosuch\",\"action\":\"play\"},"
        "{\"op\":\"out\"}]}", "未知应用" },
      { "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"app_invoke\",\"app\":\"music\",\"action\":\"*\"},"
        "{\"op\":\"out\"}]}", "通配符 action" },
      { "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"app_invoke\",\"app\":\"\"},"
        "{\"op\":\"out\"}]}", "缺 action" },
    };
    for (size_t i = 0; i < sizeof(abads) / sizeof(abads[0]); ++i) {
      SandboxVM::Program bp;
      err2[0] = 0;
      char what[160];
      snprintf(what, sizeof(what), "**拒绝**：%s", abads[i].what);
      check(!vm2.compile(abads[i].js, strlen(abads[i].js), bp, err2, sizeof(err2)), what);
    }
    /* 错误信息要带上那个组合，AI 才能改 */
    {
      SandboxVM::Program bp;
      const char* js = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"app_invoke\",\"app\":\"music\",\"action\":\"set_playlist\"},"
        "{\"op\":\"out\"}]}";
      err2[0] = 0;
      vm2.compile(js, strlen(js), bp, err2, sizeof(err2));
      printf("       [info] 拒绝信息: %s\n", err2);
      check(strstr(err2, "music") != nullptr && strstr(err2, "set_playlist") != nullptr,
            "**错误信息带上了被拒的 app.action**（AI 才可能改对）");
    }

    /* ③ 授权了但基座占着资源 -> resource_busy，**不是** not_authorized */
    {
      SandboxVM::Program bp;
      const char* js = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"app_invoke\",\"app\":\"music\",\"action\":\"play\"},"
        "{\"op\":\"out\"}]}";
      check(vm2.compile(js, strlen(js), bp, err2, sizeof(err2)),
            "music.play 能编译（需要播放资源）");
      static resource_arbiter_t arb2;
      resource_arbiter_init(&arb2);
      resource_decision_t rd2;
      resource_acquire(&arb2, RES_AUDIO_OUT, OWNER_BASE, &rd2);   /* 基座在放歌 */
      RecHal h3;
      SandboxVM::RunCtl c2;
      c2.prog = &bp; c2.hal = &h3; c2.arbiter = &arb2;
      SandboxVM::Resume rs2;
      SandboxVM::StepStatus st2 = SandboxVM::STEP_OK;
      for (int i = 0; i < 64 && st2 != SandboxVM::STEP_DONE && st2 != SandboxVM::STEP_FAULT; ++i)
        st2 = vm2.run_slice(rs2, c2, 8);
      check(rs2.fault == SandboxVM::FAULT_RESOURCE_BUSY,
            "**基座占着播放资源 -> resource_busy**");
      check(rs2.fault != SandboxVM::FAULT_NOT_AUTHORIZED,
            "**不是 not_authorized**（权限没问题，是时序问题）");
      check(strcmp(SandboxVM::fault_name(rs2.fault), "resource_busy") == 0, "fault 名字正确");
    }

    /* ④ 不带仲裁器时：不需要资源的动作仍可用 */
    {
      SandboxVM::Program bp;
      const char* js = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"app_invoke\",\"app\":\"music\",\"action\":\"pause\"},"
        "{\"op\":\"out\"}]}";
      check(vm2.compile(js, strlen(js), bp, err2, sizeof(err2)), "pause 能编译");
      RecHal h4;
      auto r4 = vm2.run(bp, h4, nullptr, 0, nullptr);
      check(r4.ok && r4.result == 1, "**不需要资源的动作，无仲裁器也受理**");
    }

    /* ⑤ 契约：opcode 名字与 IO 段一致 */
    check(strcmp(SandboxVM::op_name(SandboxVM::OP_APP_INVOKE), "app_invoke") == 0,
          "op_name(OP_APP_INVOKE) == \"app_invoke\"");
    check((int)SandboxVM::OP_APP_INVOKE <= (int)SandboxVM::OP_IO_LAST,
          "**新动词落在 IO 段内**（OP_IO_LAST 已下移）");
  }
}

static void test_gnss() {
  printf("[gnss]\n");
  gnss_fix_t f;
  const char* gga = "$GPGGA,064036.000,3113.45678,N,12128.12345,E,1,08,1.0,15.6,M,10.2,M,,*4F";
  check(gnss_parse_gga(gga, &f), "GPGGA 解析成功");
  check(fabsf(f.lat - 31.224279f) < 0.0005f && fabsf(f.lon - 121.468724f) < 0.0005f,
        "经纬度换算正确");
  check(f.alt_m == 15.6f && f.fix == 1 && f.sats == 8, "海拔/质量/卫星");
  gnss_fix_t f2;
  check(gnss_parse_gga("$GPGGA,000000,3352.5000,S,15112.5000,W,2,12,1.0,50.0,M,20.0,M,,*xx", &f2)
        && f2.lat < 0 && f2.lon < 0, "南纬/西经为负");
  check(!gnss_parse_gga("$GPRMC,000000,A,3113.45,N,12128.12,E,0.0,0.0,010100,,,A*xx", &f2),
        "非 GGA 拒绝");

}

static void test_hid() {
  printf("[hid]\n");
  RecHal hal;
  SandboxVM vm;
  SandboxVM::Program p;
  char err[128] = {0};
  const char* js = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
    "{\"op\":\"loadc\",\"n\":5},{\"op\":\"loadc\",\"n\":-2},{\"op\":\"hid_move\"},"
    "{\"op\":\"hid_click\",\"button\":1},{\"op\":\"hid_key\",\"keycode\":40,\"press\":1},"
    "{\"op\":\"out\"}]}";
  check(vm.compile(js, strlen(js), p, err, sizeof(err)), "编译 HID 程序");
  vm.run(p, hal, nullptr, 0, nullptr);
  check(hal.log.size() == 3 && hal.log[0] == "hid_move:5:-2" &&
        hal.log[1] == "hid_click:1" && hal.log[2] == "hid_key:40:1", "HID 动作执行");
}

/* ============================================================================
 * MIG(ML-0292)：`show_meme` —— AI 产物主动发一张图
 *
 * 这组用例守的是"能力在、但沙盒里没有动词能触达"这一类缺陷
 * （本项目第 12 次）。所以它不只测"能编译"，而是**真的把参数送到了 HAL** ——
 * 名字在清单里但编译器不认、或编译过了但参数传错，都是这一类的常见失败模式。
 * ========================================================================== */

/* ============================================================================
 * MIG(ML-0263)：可切片执行 + WAIT 语义
 *
 * 这组用例守的是本轮修掉的两个**已实测**缺口：
 *   · A1：`WAIT` 原为 `pc++`（不消耗时间），于是"边等边循环"会瞬间烧完指令
 *     预算 ⇒ FAULT_BUDGET ⇒ 装载层当崩溃回滚 + 拉黑。即**按提示词写的常驻
 *     程序必定被判死**。
 *   · A2：`run()` 一次跑到结束，期间主循环（按键/触摸/UI/音频）全停。
 *
 * 关键区分：**"等一会儿再做一次"必须能跑完，而"真死循环"仍必须被拦下。**
 * 这两条同时成立才算修好 —— 只放宽预算会把死循环也放进来。
 * ========================================================================== */
static void test_vm_slicing() {
  printf("[sandbox_vm 切片与 WAIT]\n");
  RecHal hal;
  SandboxVM vm;
  char err[128] = {0};

  /* --- ① 带 WAIT 的有界循环：必须跑完，且不许因预算被判故障 ---
   * 形状与提示词现在教的范例一致（计数递减 + 跳回 + 每轮 wait）。
   * 旧实现下 wait 不消耗时间 ⇒ 每次循环只花约 8 条指令 ⇒ 这个 2000 次的
   * 循环累计 16000+ 条指令，会撞上 100000 预算？不会 —— 但**每次** wait
   * 都不推进"时间"，于是"等 5 秒"的程序会在一瞬间跑完 2000 轮。
   * 真正的判据是：程序能正常结束，且 elapsed_ms 真的累计了等待时长。 */
  const char* bounded =
    "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"tick\","
    "\"inputs\":{\"n\":2000},\"code\":["
    "{\"op\":\"label\",\"id\":\"L\"},"
    "{\"op\":\"load\",\"k\":\"n\"},{\"op\":\"addc\",\"n\":-1},{\"op\":\"store\",\"k\":\"n\"},"
    "{\"op\":\"wait\",\"ms\":5},"
    "{\"op\":\"load\",\"k\":\"n\"},{\"op\":\"jnz\",\"target\":\"L\"},"
    "{\"op\":\"load\",\"k\":\"n\"},{\"op\":\"out\"}]}";
  {
    SandboxVM::Program p;
    check(vm.compile(bounded, strlen(bounded), p, err, sizeof(err)), "编译带 wait 的有界循环");
    SandboxVM::RunResult r = vm.run(p, hal, nullptr, 0, nullptr);
    check(r.ok, "有界 wait 循环正常跑完（不判故障）");
    check(r.result == 0, "循环计数递减到 0");
    /* 2000 轮 × 5ms = 10000ms。这是 WAIT **真实语义**的证据：
     * 旧实现下 elapsed_ms 恒为 0。 */
    check(r.elapsed_ms == 10000, "WAIT 时长被累计（2000×5ms=10000ms）");
    printf("       实测 elapsed_ms=%u insns=%u\n",
           (unsigned)r.elapsed_ms, (unsigned)r.insns);
  }

  /* --- ② 真正的死循环（**不含 WAIT**）仍必须被预算拦下 ---
   * 只放宽 WAIT 而不放宽预算，才能保住"时间有界"这条红线。 */
  {
    const char* tight =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"nop\"},{\"op\":\"jmp\",\"target\":\"L\"}]}";
    SandboxVM::Program p;
    vm.compile(tight, strlen(tight), p, err, sizeof(err));
    SandboxVM::RunResult r = vm.run(p, hal, nullptr, 0, nullptr);
    check(!r.ok && r.fault == SandboxVM::FAULT_BUDGET,
          "紧死循环仍被指令预算拦下（红线未破）");
  }

  /* --- ③ 含 WAIT 的死循环：**不能**靠 wait 无限续命 ---
   * 这是 ① 的直接反面。若 WAIT 既不消耗预算、又能无限重复，那么
   * `label: wait 1; jmp label` 将永远跑不完 —— 比旧行为更糟（旧行为至少会
   * 因预算耗尽而终止）。所以 WAIT 必须**仍然计入预算**：
   *   预算按"执行了几条指令"算，WAIT 也是执行了一条指令。
   * 注意与 ① 的区别：① 是有界循环（2000 轮），预算够；
   * ③ 是无界循环，预算必然耗尽。 */
  {
    const char* waitloop =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"wait\",\"ms\":1},{\"op\":\"jmp\",\"target\":\"L\"}]}";
    SandboxVM::Program p;
    vm.compile(waitloop, strlen(waitloop), p, err, sizeof(err));
    SandboxVM::RunResult r = vm.run(p, hal, nullptr, 0, nullptr);
    check(!r.ok && r.fault == SandboxVM::FAULT_BUDGET,
          "含 WAIT 的无界循环同样被拦下（wait 不能无限续命）");
  }

  /* --- ④ 切片执行：状态必须跨切片保留，且结果与一次跑完**完全一致** ---
   * 这是 A2 的地基：能切才能让主循环喘气。若切片之间状态丢失，切片就是错的。 */
  {
    SandboxVM::Program p;
    vm.compile(bounded, strlen(bounded), p, err, sizeof(err));
    SandboxVM::RunResult whole = vm.run(p, hal, nullptr, 0, nullptr);

    static SandboxVM::Resume res;
    memset(&res, 0, sizeof(res));
    res.budget = SandboxVM::INSN_BUDGET;
    res.fault = SandboxVM::FAULT_OK;

    SandboxVM::RunCtl ctl;
    ctl.prog = &p;
    ctl.hal = &hal;
    ctl.inputs = nullptr;
    ctl.input_count = 0;
    ctl.clock = nullptr;

    int slices = 0, waits = 0;
    SandboxVM::StepStatus st = SandboxVM::STEP_OK;
    while (slices < 100000) {
      st = vm.run_slice(res, ctl, 100);     /* 每片最多 100 条指令 */
      ++slices;
      if (st == SandboxVM::STEP_WAIT) ++waits;
      if (st == SandboxVM::STEP_DONE || st == SandboxVM::STEP_FAULT) break;
    }
    check(st == SandboxVM::STEP_DONE, "切片执行最终到达 DONE");
    check(slices > 20, "确实被切成了多片（不是一次跑完）");
    printf("       实测切片数=%d（其中 WAIT 收尾 %d 次）\n", slices, waits);

    SandboxVM::RunResult cut = vm.finish(res);
    check(cut.ok && cut.result == whole.result,
          "切片结果与一次跑完一致（状态跨切片无损）");
    check(cut.elapsed_ms == whole.elapsed_ms,
          "切片累计的 WAIT 时长与一次跑完一致");
  }

  /* --- ⑤ 每片只给 1 条指令也必须能跑完（极端切片） ---
   * 主循环最坏情况下可能每帧只能给很少的指令；若切片实现要求"至少 N 条"，
   * 就会在这里暴露。 */
  {
    SandboxVM::Program p;
    const char* small =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"loadc\",\"n\":7},{\"op\":\"dup\"},{\"op\":\"add\"},{\"op\":\"out\"}]}";
    vm.compile(small, strlen(small), p, err, sizeof(err));
    static SandboxVM::Resume res;
    memset(&res, 0, sizeof(res));
    res.budget = SandboxVM::INSN_BUDGET;
    SandboxVM::RunCtl ctl;
    ctl.prog = &p; ctl.hal = &hal;
    int n = 0;
    while (n < 100) {
      if (vm.step(res, ctl) == SandboxVM::STEP_DONE) break;
      ++n;
    }
    SandboxVM::RunResult r = vm.finish(res);
    check(r.ok && r.result == 14, "逐条 step 也能得到 14（7+7）");
  }

  /* --- ⑥ 切片模式下的 fault 必须被保留（回滚判断依赖它） --- */
  {
    const char* div0 = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                       "{\"op\":\"loadc\",\"n\":1},{\"op\":\"loadc\",\"n\":0},"
                       "{\"op\":\"div\"},{\"op\":\"out\"}]}";
    SandboxVM::Program p;
    vm.compile(div0, strlen(div0), p, err, sizeof(err));
    static SandboxVM::Resume res;
    memset(&res, 0, sizeof(res));
    res.budget = SandboxVM::INSN_BUDGET;
    SandboxVM::RunCtl ctl;
    ctl.prog = &p; ctl.hal = &hal;
    SandboxVM::StepStatus st = SandboxVM::STEP_OK;
    for (int i = 0; i < 50 && st != SandboxVM::STEP_FAULT && st != SandboxVM::STEP_DONE; ++i)
      st = vm.step(res, ctl);
    check(st == SandboxVM::STEP_FAULT && res.fault == SandboxVM::FAULT_DIV0,
          "切片模式下除零 fault 保留");
    SandboxVM::RunResult r = vm.finish(res);
    check(!r.ok && r.fault == SandboxVM::FAULT_DIV0, "finish() 如实报告 fault");
  }

  /* --- ⑦ 状态名/故障名可读（日志与黑名单决策要看懂原因） --- */
  check(strcmp(SandboxVM::status_name(SandboxVM::STEP_DONE), "done") == 0,
        "status_name(DONE)");
  check(strcmp(SandboxVM::fault_name(SandboxVM::FAULT_BUDGET), "budget") == 0,
        "fault_name(BUDGET)");
}

/* ============================================================================
 * MIG(ML-0265)：长驻模式（unlimited）
 *
 * 这组守住的核心区分：**"每次都让出的长驻程序"是合法的，"从不让出的紧循环"不是。**
 * 单靠"调大预算"做不到这个区分 —— 前者工作总量必然超过任何固定预算。
 * ========================================================================== */
static void test_vm_resident() {
  printf("[sandbox_vm 长驻模式]\n");
  RecHal hal;
  SandboxVM vm;
  char err[128] = {0};

  /* 一个"永远在跑、但每次都让出"的长驻程序：wait 后跳回，无出口。
   * 形状与 AI 会为"持续做某事"生成的程序一致。 */
  const char* resident =
    "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"resident\",\"code\":["
    "{\"op\":\"label\",\"id\":\"L\"},"
    "{\"op\":\"wait\",\"ms\":20},"
    "{\"op\":\"jmp\",\"target\":\"L\"}]}";

  SandboxVM::Program p;
  check(vm.compile(resident, strlen(resident), p, err, sizeof(err)), "编译长驻程序");

  /* --- ① 同步入口（run）仍然必须有上限：这是"跑到结束拿结果"的契约 ---
   * 若长驻模式泄漏到 run()，一个死循环会把调用它的任务永久卡住。 */
  {
    SandboxVM::RunResult r = vm.run(p, hal, nullptr, 0, nullptr);
    check(!r.ok && r.fault == SandboxVM::FAULT_BUDGET,
          "同步 run() 仍把长驻程序判为预算耗尽（不会永久卡住调用方）");
  }

  /* --- ② 切片入口 + unlimited：它必须**活着**，而不是被判故障 ---
   * 这是修好的证据：旧行为下它会被判 FAULT_BUDGET ⇒ 装载层当崩溃回滚并拉黑。 */
  {
    static SandboxVM::Resume res;
    memset(&res, 0, sizeof(res));
    res.budget = SandboxVM::INSN_BUDGET;
    res.fault = SandboxVM::FAULT_OK;
    res.unlimited = true;

    SandboxVM::RunCtl ctl;
    ctl.prog = &p;
    ctl.hal = &hal;

    /* 跑 50 片、每片 100 条指令 —— 累计 5000 条，远超单片额度。
     * 全程不得出现 FAULT；elapsed_ms 必须单调增长。 */
    bool faulted = false;
    uint32_t last = 0;
    bool monotonic = true;
    for (int i = 0; i < 50; ++i) {
      SandboxVM::StepStatus st = vm.run_slice(res, ctl, 100);
      if (st == SandboxVM::STEP_FAULT || st == SandboxVM::STEP_DONE) { faulted = true; break; }
      if (res.elapsed_ms < last) monotonic = false;
      last = res.elapsed_ms;
    }
    check(!faulted, "长驻程序跨 50 片仍存活（不判故障）");
    check(monotonic && last >= 50 * 20, "长驻程序的 elapsed_ms 单调增长（确有等待语义）");
    printf("       实测：50 片后 elapsed_ms=%u insns=%u fault=%u\n",
           (unsigned)res.elapsed_ms, (unsigned)res.insns, (unsigned)res.fault);

    /* 预算不再无意义回绕：到 0 就停在那里（否则这个可观测值会突然变成天文数字） */
    check(res.budget <= SandboxVM::INSN_BUDGET,
          "unlimited 下 budget 不回绕（到 0 即停）");
  }

  /* --- ③ 紧死循环 + unlimited：**仍然**会被拦下 ---
   * 这条是本设计的红线。它不靠总预算（那条已关掉），而靠调用方按
   * "模拟时间毫无推进"判定 —— 在 VM 层等价于：跑满整片且 elapsed_ms 不变。 */
  {
    const char* tight =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"nop\"},{\"op\":\"jmp\",\"target\":\"L\"}]}";
    SandboxVM::Program tp;
    vm.compile(tight, strlen(tight), tp, err, sizeof(err));

    static SandboxVM::Resume res;
    memset(&res, 0, sizeof(res));
    res.budget = SandboxVM::INSN_BUDGET;
    res.unlimited = true;

    SandboxVM::RunCtl ctl;
    ctl.prog = &tp;
    ctl.hal = &hal;

    /* 跑满 8 片，每片都用光额度：elapsed_ms 恒为 0 ⇒ 调用方据此判死。
     * VM 自己不再判（unlimited），所以这里断言的是**可判据**存在，
     * 而不是 VM 会替你做这件事。 */
    bool all_slices_consumed = true;
    for (int i = 0; i < 8; ++i) {
      SandboxVM::StepStatus st = vm.run_slice(res, ctl, 100);
      if (st != SandboxVM::STEP_OK) { all_slices_consumed = false; break; }
    }
    check(all_slices_consumed, "紧循环在 unlimited 下每片都用光额度（可被调度方识别）");
    check(res.elapsed_ms == 0, "紧循环的 elapsed_ms 恒为 0 —— 这就是'毫无进展'的判据");
    printf("       实测：8 片后 elapsed_ms=%u insns=%u\n",
           (unsigned)res.elapsed_ms, (unsigned)res.insns);
  }

  /* --- ④ 默认（非 unlimited）行为一个字都没变 --- */
  {
    static SandboxVM::Resume res;
    memset(&res, 0, sizeof(res));
    res.budget = 10;              /* 故意给小预算 */
    res.unlimited = false;        /* 默认 */
    SandboxVM::RunCtl ctl;
    ctl.prog = &p;                /* 长驻程序 */
    ctl.hal = &hal;
    SandboxVM::StepStatus st = SandboxVM::STEP_OK;
    for (int i = 0; i < 100 && st != SandboxVM::STEP_FAULT; ++i) st = vm.step(res, ctl);
    check(st == SandboxVM::STEP_FAULT && res.fault == SandboxVM::FAULT_BUDGET,
          "unlimited=false 时小预算照旧判 FAULT_BUDGET（默认行为未改）");
  }
}

/* Optional suite selection.
 *
 * This binary carries THREE different modules (sandbox VM, io_engine, GNSS).
 * The test-hygiene rule requires that a test be able to run on its own, and a
 * single unconditional sequence does not satisfy it: the modules share one
 * process, so a hard fault in one -- and this project has already seen
 * native crashes of exactly that kind -- takes the other two down with it,
 * leaving no way to tell which module actually broke.
 *
 * With no arguments the whole sequence still runs, so the existing aggregate
 * invocation and its tally are unchanged. Naming any substring runs only the
 * matching functions. Run each name separately and the per-suite tallies must
 * sum to the aggregate; run_host_tests.ps1 now does exactly that, which is what
 * makes the claim checkable rather than assumed. */
static void test_sandbox_upgrade() {
  printf("[sandbox_upgrade]\n");
  SandboxVM vm;
  char err[160] = {0};
  /* 1. 字符串池去重 + MAX_STRINGS=64 容量验证 */
  static SandboxVM::Program p_dedup;
  std::string js_dedup = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[";
  for (int i = 0; i < 30; ++i) {
    js_dedup += "{\"op\":\"text\",\"s\":\"same_txt\"},";
  }
  for (int i = 0; i < 24; ++i) {
    char buf[64];
    snprintf(buf, sizeof(buf), "{\"op\":\"text\",\"s\":\"uniq_%d\"},", i);
    js_dedup += buf;
  }
  js_dedup += "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}";
  check(vm.compile(js_dedup.c_str(), js_dedup.size(), p_dedup, err, sizeof(err)),
        "30次重复+24个唯一字符串突破旧16上限编译成功");
  check(p_dedup.string_count == 25, "字符串池去重生效(30重复+24唯一 => string_count==25)");

  /* 2. 运行期 {var} 与 {var:02} 插值 + cv_text/cv_val/cv_color */
  static SandboxVM::Program p_cv;
  const char* js_cv = "{\"format\":\"cpet-dsl\",\"version\":2,\"inputs\":{\"min\":5,\"sec\":9,\"pct\":75},\"code\":["
    "{\"op\":\"cv_color\",\"id\":1,\"color\":[0,220,255]},"
    "{\"op\":\"cv_text\",\"id\":0,\"s\":\"专注 {min:02}:{sec:02} 未知:{nope}\"},"
    "{\"op\":\"text\",\"s\":\"进度:{pct}\"},"
    "{\"op\":\"load\",\"k\":\"pct\"},{\"op\":\"cv_val\",\"id\":0},"
    "{\"op\":\"cv_val\",\"id\":1,\"n\":33},"
    "{\"op\":\"out\"}]}";
  check(vm.compile(js_cv, strlen(js_cv), p_cv, err, sizeof(err)), "编译动态画布与变量插值程序");
  RecHal hal;
  auto rr = vm.run(p_cv, hal, nullptr, 0, nullptr);
  check(rr.ok, "动态画布与插值程序运行成功");
  check(hal.log.size() == 5 &&
        hal.log[0] == "cv_color:1:00DCFF" &&
        hal.log[1] == "cv_text:0:专注 05:09 未知:{nope}" &&
        hal.log[2] == "text:进度:75" &&
        hal.log[3] == "cv_val:0:75" &&
        hal.log[4] == "cv_val:1:33",
        "运行期 {var}/{var:02} 插值及 cv_text/cv_val/cv_color 精确命中 HAL");

  /* 3. 结构化诊断 op#<idx> <op>: 与禁止整数 k:0 */
  static SandboxVM::Program p_bad;
  const char* js_int_k = "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":1},{\"op\":\"store\",\"k\":0}]}";
  check(!vm.compile(js_int_k, strlen(js_int_k), p_bad, err, sizeof(err)), "禁用整数变量键 k:0");
  check(strstr(err, "op#1 store:") != nullptr && strlen(err) < 160,
        "报错带精确指令索引 op#1 store 且长度 < 160 字节");
}

struct TestCase { const char* name; void (*fn)(); };

int main(int argc, char** argv) {
  const TestCase cases[] = {
    { "io_engine",     test_io_engine },
    { "sandbox_vm",    test_sandbox_vm },
    { "sandbox_ops",   test_sandbox_vm_ops },
    { "sandbox_slice", test_vm_slicing },
    { "sandbox_resident", test_vm_resident },
    { "sandbox_upgrade", test_sandbox_upgrade },
    { "hid",           test_hid },
    { "gnss",          test_gnss },
  };
  const int n = (int)(sizeof(cases) / sizeof(cases[0]));

  /* Fail closed on an unmatched filter: running nothing and reporting "0/0
   * passed" would look like success while testing absolutely nothing. */
  int selected = 0;
  for (int i = 0; i < n; ++i) {
    bool run = (argc <= 1);
    for (int a = 1; a < argc && !run; ++a) {
      if (strstr(cases[i].name, argv[a]) != nullptr) { run = true; }
    }
    if (run) { cases[i].fn(); selected++; }
  }
  if (selected == 0) {
    fprintf(stderr, "no suite matched:");
    for (int a = 1; a < argc; ++a) { fprintf(stderr, " %s", argv[a]); }
    fprintf(stderr, "\n");
    return 2;
  }
  printf("\n结果: %d/%d 通过\n", g_pass, g_pass + g_fail);
  return g_fail == 0 ? 0 : 1;
}
