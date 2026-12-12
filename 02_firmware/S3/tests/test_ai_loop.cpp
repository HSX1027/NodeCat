/**
 * @file test_ai_loop.cpp
 * @brief **AI 自编程闭环的端到端宿主机测试**（从 LLM 原始响应到程序跑出结果）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要它
 * ══════════════════════════════════════════════════════════════════════════
 * 到 v0.8.17，这条链路的**每一环**都有宿主测试：
 *   `build_payload` 63 项 · `sandbox_vm` 67 项 · `program_store` 84 项 ·
 *   `ai_selftest` 28 项 · 契约 87+45 项 …
 * 但**从来没有一次把它们串起来跑过**。于是下面这些"只在接缝处"才会出现的问题
 * 一直没人问过：
 *
 *   · LLM 的**响应信封**（`choices[0].message.content`）取出来后，
 *     交给 `validate` 的那一步，形状对不对？
 *   · 校验通过的 JSON 原样交给 `install`，**装进去的和校验过的是不是同一个**？
 *   · 装进去之后 `launch` → `tick` 到结束，跑出来的结果是不是**AI 想要的那个**？
 *   · 崩溃之后 `record_crash` 的回滚，对**刚装进来的那个程序**是否真的生效？
 *
 * 本测试就用一条**真实形状的 DeepSeek 响应**把这几步串起来，
 * 每一步都断言，并且**刻意包含失败路径**（模型输出跑偏 → 拒绝 → 不落地）。
 *
 * ⚠️ 它测不到"HTTP 真的发出去没有"（那需要真机与网络）。它测的是
 *    **从拿到响应正文到程序在设备上跑起来**这一段 —— 也就是设备侧的全部逻辑。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include "program_store.h"
#include "sandbox_vm.h"
#include "build_payload.h"
#include "ai_prompts.h"
#include "cpet_fs_host.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* ── 宿主机垫层需要的全局符号 ─────────────────────────────────────────── */
static uint32_t g_now_ms = 1000;
extern "C" uint32_t millis(void) { return g_now_ms; }
CpetHostSerial Serial;

struct TestHal : public HardwareHal {
  int beeps = 0;
  int leds = 0;
  /* v0.10.45：记最后一次鼠标位移 —— 用来断言 `hid_move` 真的把**栈上**
   * 的两个值送到了 HAL（而不是去读指令里的 dx/dy 字段，那是它踩过的坑）。 */
  int16_t last_dx = 0, last_dy = 0;
  void hid_mouse_move(int16_t dx, int16_t dy) override { last_dx = dx; last_dy = dy; }
  void led_set(uint32_t) override { ++leds; }
  void led_flash(uint32_t, uint16_t, uint16_t) override {}
  void led_pulse(uint32_t, uint16_t) override {}
  void beep(uint16_t, uint16_t) override { ++beeps; }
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
static TestHal g_hal;

/* ── 模仿 `CloudAIEngine::parse_chat_reply` 的取正文 ──────────────────────
 * 真品是 `doc["choices"][0]["message"]["content"]`。这里用**同一路径**把正文取出来，
 * 以便测试从"HTTP 响应体"这个真实的入口开始（network_ai.cpp 依赖 ESP 头，
 * 上不了宿主机，所以这一步用等价的 JSON 路径复现；形状由下面的用例钉住）。 */
static bool take_content(const char* http_body, std::string* out) {
  JsonDocument doc;
  if (deserializeJson(doc, http_body)) return false;
  const char* c = doc["choices"][0]["message"]["content"] | (const char*)nullptr;
  if (!c) return false;
  *out = c;
  return true;
}

/** 构造一条真实形状的 DeepSeek 响应：content 里放给定正文。 */
static std::string wrap_as_deepseek(const std::string& content) {
  JsonDocument doc;
  doc["id"] = "chatcmpl-test";
  doc["object"] = "chat.completion";
  JsonArray ch = doc["choices"].to<JsonArray>();
  JsonObject c0 = ch.add<JsonObject>();
  c0["index"] = 0;
  c0["message"]["role"] = "assistant";
  c0["message"]["content"] = content;
  c0["finish_reason"] = "stop";
  std::string s;
  serializeJson(doc, s);
  return s;
}

static void fresh() {
  cpet_fs_host::fs_reset();
  g_now_ms = 1000;
  g_hal.beeps = 0;
  g_hal.leds = 0;
  program_store.abort_run();
}

/* AI 会产出的那段 DSL：点亮灯并把 7 输出出来（结果可断言）。
 *
 * ⚠️ `led_set` 的参数是 **`color:[r,g,b]` 数组**，不是三个压栈的值 ——
 *    编译器会自己把它折成一个立即数再 push（见 sandbox_vm.cpp）。
 *    我第一版写成"压三个 loadc 再 led_set"，被编译器判"color 非法" ——
 *    这正是**照 DSL 提示词写**与**凭印象写**的区别；提示词里写得很清楚。 */
static const char* kAiDsl =
  "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"ai_hello\",\"code\":["
  "{\"op\":\"led_set\",\"color\":[0,128,255]},"
  "{\"op\":\"loadc\",\"n\":7},{\"op\":\"out\"}]}";

int main() {
  printf("=== AI 自编程闭环 端到端测试 ===\n\n");

  /* ---- 1. 正常一轮：响应 → 校验 → 装载 → 点火 → 跑出结果 ---- */
  printf("[1] 完整一轮（happy path）\n");
  {
    fresh();
    check(program_store.begin(), "program_store 就绪");

    /* ① LLM 响应的**真实信封** */
    const std::string body = wrap_as_deepseek(kAiDsl);
    check(body.find("choices") != std::string::npos, "响应体含 choices（真实信封形状）");
    std::string content;
    check(take_content(body.c_str(), &content), "从 choices[0].message.content 取出正文");
    check(content == kAiDsl, "取出的正文与原 DSL **逐字节相同**（没有转义/截断问题）");

    /* ② 入口校验 */
    build_payload::Result vr;
    check(build_payload::validate(content.c_str(), "auto", vr), "入口校验通过");
    check(vr.kind == build_payload::Kind::DSL, "判定为 DSL（不是 rule/unsupported）");
    check(vr.json[0] != 0, "校验后带出规范化 JSON");

    /* ③ 装载（注意：装的是 **vr.json**，不是原始 content）
     *    这一条是"被检查的 == 被安装的"的落地断言。 */
    char err[160] = {0};
    check(program_store.install("ai_hello", vr.json, strlen(vr.json), err, sizeof(err)),
          "install 成功（装的是校验后的 JSON）");
    check(program_store.count() == 1, "存储里有 1 个 app");

    /* ④ 点火并跑到结束 */
    check(program_store.launch("ai_hello", g_hal, nullptr), "launch 成功");
    int guard = 0;
    while (program_store.running() && guard++ < 500) program_store.tick(g_hal);
    check(!program_store.running(), "tick 推到结束");
    check(program_store.last_stop_reason() == ProgramStore::StopReason::DONE,
          "结束原因 = DONE（不是崩溃）");

    /* ⑤ 副作用与结果：AI 想要的效果**真的发生了** */
    check(g_hal.leds == 1, "灯被点了一次（AI 的 led_set 真的到了 HAL）");
    check(program_store.last_elapsed_ms() >= 0, "有 elapsed 统计");

    /* ⑥ 重新装载（模拟重启）后仍能跑出同样结果 */
    SandboxVM::Program p;
    check(program_store.load_active("ai_hello", p), "重启后能重新装载");
    int32_t in[1] = {0};
    SandboxVM::RunResult r2 = sandbox_vm.run(p, g_hal, in, 0, nullptr);
    check(r2.ok && r2.result == 7, "重启后跑出的结果仍是 7（持久化正确）");
  }

  /* ---- 2. 模型跑偏：正文是散文 ⇒ 必须被拒且**不落地** ---- */
  printf("\n[2] 模型跑偏（散文 / 坏 JSON）\n");
  {
    const char* bad[] = {
      "好的，我帮你做了一个亮灯程序！",
      "{\"format\":\"cpet-dsl\",\"code\":[{\"op\":\"no_such_op\"}]}",
      "{\"format\":\"wrong-format\",\"code\":[{\"op\":\"halt\"}]}",
    };
    for (const char* b : bad) {
      fresh();
      program_store.begin();
      const std::string body = wrap_as_deepseek(b);
      std::string content;
      check(take_content(body.c_str(), &content), "能从信封取出正文");
      build_payload::Result vr;
      const bool ok = build_payload::validate(content.c_str(), "auto", vr);
      check(!ok, "坏正文被**拒绝**");
      check(vr.error[0] != 0, "拒绝时给出了原因（可用于纠偏重试）");
    }
    check(program_store.count() == 0, "被拒的内容**一个都没落地**（存储仍为空）");
  }

  /* ---- 3. 模型把 schema 和程序一起吐出来（两个 JSON 对象）----
   * 这是真实会发生的情况：模型先复述格式再给程序。
   *
   * v0.8.19 起：`CloudAIEngine::extract_json` 的朴素截取已**删除**
   * （零调用者），真正在用的是 `build_payload::extract_json_object`。
   * 所以本段同时验证两件事：
   *   ① 真正的截取器能从两个对象里**挑出程序那一个**；
   *   ② 就算拿朴素截取的结果去校验，也**必须被拒**（下游兜底仍在）。 */
  printf("\n[3] 两个 JSON 对象（先复述格式再给程序）\n");
  {
    fresh();
    program_store.begin();
    const std::string two =
      std::string("格式如下：{\"format\":\"cpet-dsl\"}\n我的程序：") + kAiDsl;
    const std::string body = wrap_as_deepseek(two);
    std::string content;
    take_content(body.c_str(), &content);

    /* ① 真正的截取器：必须挑出**程序**那个对象 */
    char picked[2048] = {0};
    check(build_payload::extract_json_object(content.c_str(), picked, sizeof(picked)),
          "extract_json_object 能从两个对象里取出一个");
    check(strstr(picked, "ai_hello") != nullptr,
          "取出的是**程序**那个对象（含 ai_hello），不是前面复述格式的那个");
    check(strstr(picked, "我的程序") == nullptr, "取出的 JSON 里不含散文");

    build_payload::Result vr;
    check(build_payload::validate(content.c_str(), "auto", vr),
          "整段原文交给入口校验 -> 通过（截取器自己会挑）");
    check(vr.kind == build_payload::Kind::DSL, "判定为 DSL");
    char err[160] = {0};
    check(program_store.install("twoobj", vr.json, strlen(vr.json), err, sizeof(err)),
          "并且能真正编译装载");

    /* ② 对照：**老实现**（首 `{` 到末 `}`）在这段输入上会得到什么。
     *    v0.8.19 之前 `CloudAIEngine::extract_json` 就是这么干的（现已删除）。
     *    它只能截到"两边都粘着散文"的整段 —— 无法独立使用。 */
    const char* s = strchr(content.c_str(), '{');
    const char* e = strrchr(content.c_str(), '}');
    std::string naive(s, (size_t)(e - s + 1));
    printf("       [info] 老实现的截取长度 %zu（原文 %zu）\n", naive.size(), two.size());
    check(naive.find("我的程序") != std::string::npos,
          "老实现把中间的**散文**一起吞了（这正是要淘汰它的原因）");

    /* ③ 但"真·第一个对象"（只有 format 的空壳）**必须仍被拒** ——
     *    证明下游校验没有被这次修改削弱：空壳照样进不来。 */
    build_payload::Result vr3;
    const bool skeleton_ok = build_payload::validate("{\"format\":\"cpet-dsl\"}", "auto", vr3);
    check(!skeleton_ok, "只有 format 的空壳仍被拒（下游校验未被削弱）");
    check(vr3.error[0] != 0, "拒绝时给出原因（可用于纠偏重试）");
    (void)s; (void)e;
  }

  /* ---- 4. 崩溃回滚作用在**刚装进来的 AI 程序**上 ---- */
  printf("\n[4] AI 程序崩溃后的回滚\n");
  {
    fresh();
    program_store.begin();
    /* 先装一版好的（模拟 AI 第一次成功） */
    char err[160] = {0};
    check(program_store.install("ai", kAiDsl, strlen(kAiDsl), err, sizeof(err)),
          "装好版本 v0");
    /* AI 再改一版，改坏了（除以零） */
    const char* broken =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"ai\",\"code\":["
      "{\"op\":\"loadc\",\"n\":1},{\"op\":\"loadc\",\"n\":0},{\"op\":\"div\"},{\"op\":\"out\"}]}";
    check(program_store.install("ai", broken, strlen(broken), err, sizeof(err)),
          "装坏版本 v1");
    program_store.launch("ai", g_hal, nullptr);
    int guard = 0;
    while (program_store.running() && guard++ < 500) program_store.tick(g_hal);
    check(program_store.last_stop_reason() == ProgramStore::StopReason::CRASHED,
          "坏版本被判崩溃");
    check(!program_store.boot_blocked("ai"),
          "**有可回滚的好版本 ⇒ 不拉黑**（否则用户会觉得'改坏一次就永久失效'）");

    /* 回滚后再跑，应当跑出好版本的结果 */
    SandboxVM::Program p;
    check(program_store.load_active("ai", p), "回滚后仍能装载");
    int32_t in[1] = {0};
    SandboxVM::RunResult r = sandbox_vm.run(p, g_hal, in, 0, nullptr);
    check(r.ok && r.result == 7, "回滚后跑出好版本的结果 7");
  }

  /* ---- 5. 提示词与闭环的一致性：AI 照提示词写的形状**必须能通过** ----
   * 这条把"提示词教什么"与"入口收什么"绑在一起 ——
   * 本项目已经因为两者不一致栽过多次（见架构文档 §四之一）。 */
  printf("\n[5] 提示词里给出的 DSL 形状必须真的可用\n");
  {
    /* 从 `SYSTEM_BT` 里摘下 `wait` 的用法 —— 那段"陀螺仪鼠标"范例明确写了
     * `{"op":"wait","ms":15}`（在 SYSTEM_BT，**不在** SYSTEM_DSL）。
     * 组装一段同形状的程序，断言它能编译、能跑。
     *
     * ⚠️ 我第一版在 SYSTEM_DSL 里搜它，于是明明存在却报"没有" ——
     *    又一次**检测器错、不是产品错**（同一轮内第二次）。 */
    /* 🔴 这里刻意**不再**搜索提示词里的转义字面量。
     *
     * 我连着写错两次：先搜未转义的 `"op":"wait"`（来源处已把转义处理掉了），
     * 再搜双反斜杠的 `\\\"op\\\"`。两次都"明明存在却报没有"。
     * 根因是：`ai_prompts.h` 里写的是 C 字符串，**编译后反斜杠已经没了**，
     * 所以 `SYSTEM_BT` 里存的是 `wait","ms":15`。
     *
     * 与其继续和转义较劲，不如换一个**功能性**断言 —— 它其实更强：
     * 直接按提示词那段的**字段形状**（`label.id` + `wait.ms` + `jmp.target`）
     * 组装程序，断言**真的能编译**。字段名字一旦被改掉，这条立刻红，
     * 而字符串搜索只能证明"文本里有这几个字"，证明不了它可用。 */
    {
      const char* same_shape_as_prompt =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"shp\",\"code\":["
        "{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"wait\",\"ms\":15},"
        "{\"op\":\"jmp\",\"target\":\"L\"}]}";
      SandboxVM::Program pp;
      char perr[160] = {0};
      check(sandbox_vm.compile(same_shape_as_prompt, strlen(same_shape_as_prompt), pp,
                               perr, sizeof(perr)),
            "按提示词范例的字段形状（label.id / wait.ms / jmp.target）写的程序能编译");
      if (perr[0]) printf("       [diag] %s\n", perr);
    }
    /* 与提示词同形状的**常驻**程序：wait 让出后跳回。
     *
     * ⚠️ 第一版我在循环体里放了 `out` —— 而 `out` 会**终止程序**，
     *    于是它跑一次就结束（stop=done），配额根本用不上。
     *    要测配额必须构造**真正不终止**的循环：只 wait + jmp。 */
    const char* per_prompt =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"pp\",\"code\":["
      "{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"wait\",\"ms\":15},"
      "{\"op\":\"jmp\",\"target\":\"L\"}]}";
    build_payload::Result vr;
    check(build_payload::validate(per_prompt, "auto", vr), "照提示词形状写的程序被接受");
    fresh();
    program_store.begin();
    char err[160] = {0};
    check(program_store.install("pp", vr.json, strlen(vr.json), err, sizeof(err)),
          "并且能真正编译装载");
    /* 这是个常驻程序：给个配额让它自己停下，验证配额路径在闭环里也通 */
    ProgramStore::Limits lim;
    lim.max_elapsed_ms = 60;
    lim.max_ticks = 1000;
    check(program_store.launch("pp", g_hal, nullptr, &lim), "点火（带配额）");
    int guard = 0;
    while (program_store.running() && guard++ < 5000) program_store.tick(g_hal, 100);
    check(program_store.last_stop_reason() == ProgramStore::StopReason::QUOTA,
          "常驻程序被配额正常停下（不是崩溃）");
    check(!program_store.boot_blocked("pp"), "配额停止不拉黑");
  }

  /* ---- 5b. 程序**自己声明**的运行配额（MIG(ML-0286) / F2）----
   *
   * 为什么做成元数据而不是塞进 `Program`：`Program` 是落盘的字节码结构，
   * 加字段会改变既有 blob 格式 ⇒ 老文件读不出来。放清单侧则**不动字节码**。
   *
   * 🔴 这组里最关键的一条是"**声明了 0**"与"**没声明**"必须分开：
   *    若把 0 当成"没写"，用户/模型显式写的"不限制"会被悄悄换成默认的 1 小时，
   *    于是一个正常的长驻程序被无故停掉。 */
  printf("\n[5b] 程序自声明的配额\n");
  {
    /* ① 没写 limits -> limits_declared = false，安装后保留默认 */
    {
      build_payload::Result vr;
      check(build_payload::validate(kAiDsl, "auto", vr), "无 limits 的 DSL 通过校验");
      check(!vr.limits_declared, "没写 limits -> limits_declared = false");
      fresh();
      program_store.begin();
      char err[160] = {0};
      check(program_store.install("nl", vr.json, strlen(vr.json), err, sizeof(err), nullptr),
            "install 不传 declared");
      ProgramStore::Limits got = program_store.limits_of("nl");
      check(got.max_elapsed_ms == ProgramStore::DEFAULT_MAX_ELAPSED_MS,
            "没声明 -> 落到全局默认值");
    }

    /* ② 写了 limits -> 被解析出来，并随 install 落进 manifest */
    {
      const char* withLim =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"lim\","
        "\"limits\":{\"max_elapsed_ms\":250,\"max_ticks\":77},"
        "\"code\":[{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"wait\",\"ms\":5},"
        "{\"op\":\"jmp\",\"target\":\"L\"}]}";
      build_payload::Result vr;
      check(build_payload::validate(withLim, "auto", vr), "带 limits 的 DSL 通过校验");
      check(vr.limits_declared, "limits_declared = true");
      check(vr.limits_max_elapsed_ms == 250 && vr.limits_max_ticks == 77,
            "limits 被正确解析（250 / 77）");

      fresh();
      program_store.begin();
      char err[160] = {0};
      ProgramStore::Limits decl;
      decl.max_elapsed_ms = vr.limits_max_elapsed_ms;
      decl.max_ticks = vr.limits_max_ticks;
      check(program_store.install("lim", vr.json, strlen(vr.json), err, sizeof(err), &decl),
            "install 带 declared 成功");
      ProgramStore::Limits got = program_store.limits_of("lim");
      check(got.max_elapsed_ms == 250 && got.max_ticks == 77,
            "声明的配额已随 install 落进 manifest");

      /* 真跑一遍：应当被**程序自己声明**的 250ms 停下 */
      check(program_store.launch("lim", g_hal, nullptr), "launch（不传 limits）");
      int guard = 0;
      while (program_store.running() && guard++ < 5000) program_store.tick(g_hal, 100);
      check(program_store.last_stop_reason() == ProgramStore::StopReason::QUOTA,
            "被配额停下（不是 DONE/CRASHED）");
      check(program_store.last_elapsed_ms() >= 250, "停在了程序自己声明的位置附近");
    }

    /* ③ 🔴 显式声明 0（=不限制）必须**保持 0**，不能被当成"没声明"。
     *
     * ⚠️ 这条的**构造**很关键，我第一版写成了 `{"max_elapsed_ms":0,"max_ticks":0}`，
     *    那**证明不了任何事**：两个键都存在，任一命中都会把 `limits_declared` 置真
     *    ⇒ 就算实现里把 0 当"没写"，两个键也都会置真，结果一样。
     *    实测：把实现改成"0 不置真"后，那条用例**照样通过**。
     *
     *    真正能区分的构造是：**显式写一个 0，另一个键干脆不写**。
     *    这样"0 是否置真"就是唯一变量：
     *      · 正确实现 ⇒ declared=true（那个 0 是声明）
     *      · 错误实现（0 不置真）⇒ declared=false（把它当成没写） */
    {
      const char* zeroLim =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"zero\","
        "\"limits\":{\"max_elapsed_ms\":0},"
        "\"code\":[{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}";
      build_payload::Result vr;
      check(build_payload::validate(zeroLim, "auto", vr), "只声明 max_elapsed_ms=0 的 DSL 通过校验");
      check(vr.limits_declared,
            "**显式写 0 也算声明**（这是'0 不置真'实现唯一会失败的地方）");
      check(vr.limits_max_elapsed_ms == 0, "该维度为 0（不限制）");
      /* 未声明的那个维度保持 Result 的默认 0 —— 它由 install 侧决定是否使用
       * （这里传 nullptr 则保留既有值），所以不在这里断言"等于默认 1 小时"。 */

      fresh();
      program_store.begin();
      char err[160] = {0};
      ProgramStore::Limits decl;
      decl.max_elapsed_ms = vr.limits_max_elapsed_ms;   /* = 0 = 不限制 */
      decl.max_ticks = 9999;                            /* 另一维随便给个有限值 */
      program_store.install("zero", vr.json, strlen(vr.json), err, sizeof(err), &decl);
      ProgramStore::Limits got = program_store.limits_of("zero");
      check(got.max_elapsed_ms == 0,
            "**显式声明的 0 落到 manifest 仍是 0**（没被误判成'没声明'而换回默认值）");
      check(got.max_ticks == 9999, "另一维按调用方给的值存下");
    }

    /* ④ 非法 limits（非整数）**不该让程序装不上** —— 配额是增强信息 */
    {
      const char* badLim =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"bad\","
        "\"limits\":{\"max_elapsed_ms\":\"很久\"},"
        "\"code\":[{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}";
      build_payload::Result vr;
      check(build_payload::validate(badLim, "auto", vr),
            "limits 写错类型 -> 程序**仍然通过**校验（配额是增强信息，不该阻断）");
      check(!vr.limits_declared, "非整数视为没声明");
      char err[160] = {0};
      ProgramStore::Limits dummy;
      check(program_store.install("bad", vr.json, strlen(vr.json), err, sizeof(err), &dummy),
            "仍能装载（用调用方给的配额兜底）");
    }
  }

  /* ---- 6. 🔴 用**真模型实测**踩出来的两个编译器缺陷（v0.10.44）----
   *
   * 这一节的两个用例都是 DeepSeek 的**真实产出形状**，不是我编的：
   * 它们能通过"编译成功"，却会让程序**静默地做错事**或让报错**无法排障**。
   */
  printf("\n[6] 真模型踩出来的两个编译器缺陷\n");
  {
    /* ① 必需参数缺失被**静默当成 0**。
     *
     * 实测：模型写过 `{"op":"loadc","value":7}`（键名用 value 而不是 n）。
     * 而编译器的 `gi(o,"n",0)` 在键缺失时**返回默认 0** ⇒
     * 编译**成功**、程序**能跑**，只是那句话变成了 `loadc 0`。
     * 现象是"程序跑通了但结果不对"，错误信息里**一个字都不提 n**。
     *
     * ⇒ 现在必须**编译期失败并指名缺什么**。 */
    {
      char err[256] = {0};
      SandboxVM::Program p;
      const char* bad =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"v\",\"code\":["
        "{\"op\":\"loadc\",\"value\":7},{\"op\":\"out\"}]}";
      check(!sandbox_vm.compile(bad, strlen(bad), p, err, sizeof(err)),
            "**loadc 用 value 而不是 n ⇒ 编译失败**（不再静默变成 loadc 0）");
      check(strstr(err, "n") != nullptr,
            "**报错里指出了缺的是 n**（不指名就没法让模型改对）");
      printf("       [info] 实际报错: %s\n", err);
    }
    /* 正例：用对了就必须能编译 —— 否则上面那条可能只是"把所有 loadc 都拒了" */
    {
      char err[256] = {0};
      SandboxVM::Program p;
      const char* good =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"v\",\"code\":["
        "{\"op\":\"loadc\",\"n\":7},{\"op\":\"out\"}]}";
      check(sandbox_vm.compile(good, strlen(good), p, err, sizeof(err)),
            "**用对了 n 就能编译**（证明上一条不是一刀切）");
      int32_t in[1] = {0};
      TestHal h;
      SandboxVM::RunResult r = sandbox_vm.run(p, h, in, 0, nullptr);
      check(r.ok && r.result == 7, "并且跑出的是 7（不是被改写成 0）");
    }
    /* addc / mulc 同理：它们的 n 也是必需的 */
    {
      char err[256] = {0};
      SandboxVM::Program p;
      const char* bad =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"v\",\"code\":["
        "{\"op\":\"loadc\",\"n\":1},{\"op\":\"addc\"},{\"op\":\"out\"}]}";
      check(!sandbox_vm.compile(bad, strlen(bad), p, err, sizeof(err)),
            "**addc 缺 n ⇒ 编译失败**（同一类缺陷的另外两处）");
    }

    /* ② 跳转目标为空时，报错**什么都没说**。
     *
     * 实测：模型写过 `{"op":"jz","label":"end"}` —— 跳转用了 `label` 这个键，
     * 而编译器读的是 `target` ⇒ 目标是空串 ⇒ 原来报的是 `未知标签: `
     * （冒号后面什么都没有）。看的人会以为"标签名写错了"，
     * 而真实原因是**键名不对**，且模型**确实写了**一个叫 end 的标签。
     *
     * ⇒ 现在必须说清"缺 target"，并提示它读的是哪个键。 */
    {
      char err[256] = {0};
      SandboxVM::Program p;
      const char* bad =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"v\",\"code\":["
        "{\"op\":\"jz\",\"label\":\"end\"},"
        "{\"op\":\"label\",\"id\":\"end\"},{\"op\":\"halt\"}]}";
      check(!sandbox_vm.compile(bad, strlen(bad), p, err, sizeof(err)),
            "**跳转写了 label 而不是 target ⇒ 编译失败**");
      check(strstr(err, "target") != nullptr,
            "**报错里指名 target**（而不是只说'未知标签: '加一个空名字）");
      printf("       [info] 实际报错: %s\n", err);
    }
    /* 正例：target 写对了必须通过 */
    {
      char err[256] = {0};
      SandboxVM::Program p;
      const char* good =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"v\",\"code\":["
        "{\"op\":\"loadc\",\"n\":1},{\"op\":\"jz\",\"target\":\"end\"},"
        "{\"op\":\"label\",\"id\":\"end\"},{\"op\":\"halt\"}]}";
      check(sandbox_vm.compile(good, strlen(good), p, err, sizeof(err)),
            "**用对了 target 就能编译**");
    }
    /* 而"标签名真的写错"仍要说名字 —— 那条信息是最有用的纠偏线索，
     * 不能被上面新加的"缺 target"分支吃掉。 */
    {
      char err[256] = {0};
      SandboxVM::Program p;
      const char* bad =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"v\",\"code\":["
        "{\"op\":\"jmp\",\"target\":\"nope\"}]}";
      check(!sandbox_vm.compile(bad, strlen(bad), p, err, sizeof(err)) &&
            strstr(err, "nope") != nullptr,
            "**标签名写错时仍把名字带回来**（缺失与写错是两种诊断）");
    }
  }

  /* ---- 7. 🔴 v0.10.45：本轮真模型实测发现的三处缺陷 ----
   *
   * 这三条都是**只有在"让真模型写一个具体功能"时才暴露**的：
   * 前面那些用例喂的是我手写的程序，而手写的不会踩到这些坑。
   */
  printf("\n[7] 真模型实测发现的三处缺陷\n");
  {
    /* ① `sensor` 名字表漏了触摸三项。
     *
     * `SensorId` 枚举有 15 项（TOUCH_X/Y/DOWN 是追加的），而
     * `SENSOR_NAMES` 一直只有 12 项 ⇒ AI 照提示词写 `sensor(id:"touch_x")`
     * 被判"未知传感器" ⇒ **"触屏当触摸板"这个需求在 DSL 层面根本不可能实现**。
     * 而提示词里明确写着可以读它们（提示词是对的，表是短的）。
     *
     * ⇒ 现在表补齐了，且加了**编译期** `static_assert`
     *   （表长 == SensorId::TOUCH_DOWN + 1），以后再加枚举项忘了补名字，
     *   **构建直接失败**，不会等 AI 在用户面前失败。 */
    {
      char err[300] = {0};
      SandboxVM::Program p;
      for (const char* s : {"touch_x", "touch_y", "touch_down"}) {
        char js[200];
        snprintf(js, sizeof(js),
                 "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\",\"code\":["
                 "{\"op\":\"sensor\",\"id\":\"%s\"},{\"op\":\"out\"}]}", s);
        const bool ok = sandbox_vm.compile(js, strlen(js), p, err, sizeof(err));
        check(ok, std::string("sensor 认识 ").append(s).append("（此前被拒）").c_str());
      }
      /* 而**胡乱的名字**仍要被拒，且报错要说出可用清单 —— 不然排障无从下手 */
      const char* bad =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\",\"code\":["
        "{\"op\":\"sensor\",\"id\":\"touchpad\"},{\"op\":\"out\"}]}";
      check(!sandbox_vm.compile(bad, strlen(bad), p, err, sizeof(err)),
            "**不存在的传感器名仍被拒**（补齐不是放宽）");
      check(strstr(err, "touchpad") != nullptr,
            "**报错带上了收到的名字**（而不是只说'未知传感器'）");
      /* 🔴 **报错必须能装进 160 字节**（`build_payload::Result::error` 的容量）。
       *
       * 我第一版在报错里把 15 个可用传感器名**全列出来**，超过 200 字节 ⇒
       * 被 `snprintf` 截断。而截断发生在 `Result.error` 上，所以**下游的
       * 纠偏提示拿到的是一段残句**（"可用：temperature/…/gyr"），
       * 恰好把 `touch_x`/`touch_y`（用户真正需要的两个名字）切掉了。
       * AI 拿到的是一句没说完的话 ⇒ 只能瞎猜。
       *
       * ⇒ 这条断言钉住"长度"这个**以前没人量的性质**：
       *    有意义的断言不只是"提到了什么"，还包括"说完没有"。 */
      const size_t errlen = strlen(err);
      printf("       [info] 报错长度 %zu（错误缓冲 160）\n", errlen);
      check(errlen > 0 && errlen < 160,
            "**报错没被截断**（< 160，下游纠偏提示能拿到完整句子）");
      check(strstr(err, "id:") != nullptr,
            "**报错指出了正确的键名 id:**（模型照着改就行）");
    }

    /* ② 🔴 v0.10.47：**标签位置必须按"字节码下标"算，不能按"DSL 条目"算**。
     *
     * 这是一个**编译器的真 bug**，被真模型写的触控板程序踩到：
     * 收标签那一遍对每条 DSL 只 `idx++`，可第二遍里一条 DSL 可能发射
     * **多条**字节码（`sensor` 2 条、`hid_key` 3 条、`led_flash` 4 条）。
     * ⇒ 标签位置整体前移 ⇒ **跳转落到错误的指令上**。
     * 实测偏 4 条：所有指向 `tick` 的跳转都落到 `le` 上，运行期拿空栈做比较。
     *
     * 这个用例**直接钉偏移本身**，不依赖"跑起来看着对不对"：
     *   `label E` 的下一条是 `loadc 1`，那条 `jmp E` 的 `i + b` 必须正好等于它。
     * 只要有人在两条之间插入一条会展开的指令而忘了同步标签位置，这里就红。 */
    {
      const char* src =
          "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"lbl\",\"code\":["
          "{\"op\":\"label\",\"id\":\"L\"},"
          "{\"op\":\"sensor\",\"id\":\"touch_down\"},"   /* 发射 2 条 */
          "{\"op\":\"drop\"},"
          "{\"op\":\"loadc\",\"n\":1},"
          "{\"op\":\"jmp\",\"target\":\"E\"},"
          "{\"op\":\"loadc\",\"n\":2},"
          "{\"op\":\"label\",\"id\":\"E\"},"
          "{\"op\":\"halt\"}]}";
      SandboxVM::Program p;
      char err[300] = {0};
      const bool ok = sandbox_vm.compile(src, strlen(src), p, err, sizeof(err));
      if (!ok) printf("       [info] 编译报错：%s\n", err);
      check(ok, "**标签前面有展开指令时仍能编译**");
      if (ok) {
        /* 找那条 jmp，核对它跳到的位置正好是 `halt`（= label E 之后那条）。
         * ⚠️ 这条程序**必须写成前向跳**：我第一版把 `label E` 放在 `jmp E` **之前**，
         * 那是**回跳**（循环）且循环体净 +1（`loadc 1` 压了不弹）——
         * v0.10.52 的循环栈检查**正确**地拒了它。
         * 那是**测试程序写错了**，不是产品错了：本用例验的是"标签按字节码下标定位"。 */
        int jmp_at = -1, halt_at = -1, loadc_at = -1;
        for (int i = 0; i < p.code_len; ++i) {
          const SandboxVM::Op o = (SandboxVM::Op)p.code[i].op;
          if (o == SandboxVM::OP_JMP)  jmp_at = i;
          if (o == SandboxVM::OP_HALT) halt_at = i;
          if (o == SandboxVM::OP_LOADC && loadc_at < 0) loadc_at = i;
        }
        check(jmp_at >= 0, "jmp 已发射");
        check(halt_at >= 0, "halt 已发射");
        if (jmp_at >= 0 && halt_at >= 0) {
          const int tgt = jmp_at + (int)p.code[jmp_at].b;
          printf("       [info] jmp@%d -> %d，halt 在 %d，首个 loadc 在 %d\n",
                 jmp_at, tgt, halt_at, loadc_at);
          check(tgt == halt_at,
                "**jmp 落在 label E 之后的那条指令上**（标签按字节码下标定位）");
          check(tgt != loadc_at,
                "**没有落到 label 之前**（否则就是 DSL 下标那个老 bug）");
        }
        /* sensor 展开后共 7 条：LOADC SENSOR DROP LOADC JMP LOADC HALT */
        printf("       [info] code_len=%d（期望 7：sensor 展开 2 条 + 其余 5 条）\n",
               (int)p.code_len);
        check(p.code_len == 7,
              "**sensor 发射 2 条**（前提：展开指令存在，否则本用例失去意义）");
      }
    }

    /* ③ 🔴 v0.10.49：**"未知 X" 类报错必须带三样东西**：
     *      ① 收到的值（模型才知道自己写了什么）；
     *      ② 可用清单（它照着改就行）；
     *      ③ （能区分时）这件事在语义上是什么。
     *
     * 实测（自出三题）：模型写了不存在的表情，固件只回四个字"未知表情" ——
     * 它拿到这句话只能瞎猜，而**我们明明知道它写的是什么**。
     * 这是本项目反复记的"报错信息不给信息"的形状，且同一次里出现了三处
     * （page / face / show_meme 的 tag）⇒ 一起钉住。 */
    {
      SandboxVM::Program p;
      char err[300] = {0};

      const char* bad_page =
          "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\",\"code\":["
          "{\"op\":\"page\",\"id\":\"nowhere\"},{\"op\":\"halt\"}]}";
      check(!sandbox_vm.compile(bad_page, strlen(bad_page), p, err, sizeof(err)),
            "未知 page 被拒");
      check(strstr(err, "nowhere") != nullptr,
            "**page 报错带上了收到的名字**（不是只有'未知页面'四个字）");
      check(strstr(err, "home/watch") != nullptr,
            "**page 报错列出了可用清单**");

      const char* bad_face =
          "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\",\"code\":["
          "{\"op\":\"face\",\"id\":\"smug\"},{\"op\":\"halt\"}]}";
      check(!sandbox_vm.compile(bad_face, strlen(bad_face), p, err, sizeof(err)),
            "未知 face 被拒");
      check(strstr(err, "smug") != nullptr, "**face 报错带上了收到的名字**");
      check(strstr(err, "happy/sad") != nullptr, "**face 报错列出了可用清单**");
      check(strstr(err, "情绪") != nullptr,
            "**face 报错说明了它表示情绪**（不是'画脸'）");

      const char* bad_tag =
          "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\",\"code\":["
          "{\"op\":\"show_meme\",\"mood\":\"excited\",\"tag\":\"sparkly\"},"
          "{\"op\":\"halt\"}]}";
      check(!sandbox_vm.compile(bad_tag, strlen(bad_tag), p, err, sizeof(err)),
            "未知 meme tag 被拒");
      check(strstr(err, "sparkly") != nullptr, "**tag 报错带上了收到的名字**");
      check(strstr(err, "cute") != nullptr,
            "**tag 报错列出了可用清单**（而不是'见提示词'—— 模型看不到提示词那一行）");
    }

    /* ④ 🔴 v0.10.52：**循环体的净栈效果必须为 0**。
     *
     * 这是"番茄钟爆破"查出来的根因：模型写的循环每圈多压一个值，
     * 编译器原来把"回跳时栈深不同"标成"未知"就放过去了 ⇒
     * 程序**跑几百圈才 `stack_overflow`**。
     * 那种错最阴：前几十圈完全正常，越跑越像对的。
     *
     * 现在编译期就拒，并且**说清是循环体的问题**（不是笼统的"栈溢出"）。 */
    {
      SandboxVM::Program p;
      char err[300] = {0};

      /* 循环体净 +1：`loadc` 压了不弹 */
      const char* grow =
          "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\",\"code\":["
          "{\"op\":\"label\",\"id\":\"L\"},"
          "{\"op\":\"loadc\",\"n\":7},"
          "{\"op\":\"jmp\",\"target\":\"L\"}]}";
      check(!sandbox_vm.compile(grow, strlen(grow), p, err, sizeof(err)),
            "**循环体每圈多压一个值 -> 编译期拒绝**（不是跑几百圈后才崩）");
      check(strstr(err, "循环体") != nullptr,
            "**报错点名是循环体的问题**（不是笼统的'栈溢出'）");
      check(strlen(err) < 160, "**报错没被截断**（< 160）");
      printf("       [info] 循环栈报错（%zu 字节）：%s\n", strlen(err), err);

      /* 循环体净 0：压了又弹 —— 必须过 */
      const char* balanced =
          "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\",\"code\":["
          "{\"op\":\"label\",\"id\":\"L\"},"
          "{\"op\":\"loadc\",\"n\":7},{\"op\":\"drop\"},"
          "{\"op\":\"wait\",\"ms\":16},"
          "{\"op\":\"jmp\",\"target\":\"L\"}]}";
      check(sandbox_vm.compile(balanced, strlen(balanced), p, err, sizeof(err)),
            "**平衡的循环 -> 通过**（别把正常程序拒掉）");

      /* 一次性程序（无回跳）+ 净 +1：不构成"每圈增长"，必须过 */
      const char* once =
          "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\",\"code\":["
          "{\"op\":\"loadc\",\"n\":7},{\"op\":\"out\"},{\"op\":\"halt\"}]}";
      check(sandbox_vm.compile(once, strlen(once), p, err, sizeof(err)),
            "**没有循环时栈不要求平衡**（out 会消费掉）");
    }


    /* ② `hid_move` 的 dx/dy **来自栈**，不看指令里的 dx/dy 字段。
     *
     * 真模型写 `{"op":"hid_move","dx":0,"dy":0}` 但**没有压栈**
     * ⇒ 栈下溢崩溃。而"触控板转鼠标"必然要把算出来的位移交给它，
     * 所以这条必须在提示词里说死（已改提示词），行为本身不变。 */
    {
     /* 用栈版本必须能跑，并把**真实的位移**送到 HAL */
      TestHal h;
      char err[300] = {0};
      SandboxVM::Program p;
      const char* good =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"m\",\"code\":["
        "{\"op\":\"loadc\",\"n\":7},{\"op\":\"loadc\",\"n\":-3},{\"op\":\"hid_move\"}]}";
      check(sandbox_vm.compile(good, strlen(good), p, err, sizeof(err)),
            "**先压 dx 再压 dy 就能编译**（hid_move 是栈式指令）");
      int32_t in[1] = {0};
      SandboxVM::RunResult r = sandbox_vm.run(p, h, in, 0, nullptr);
      check(r.ok, "并且能跑通");
      check(h.last_dx == 7 && h.last_dy == -3,
            "**HAL 收到的是压进去的那两个值**（不是指令里的 dx/dy 字段）");
    }

    /* ③ 读**从没写过的内存槽** —— 本轮最有价值的一条。
     *
     * 真模型把"上一帧坐标"存在 k:2/k:3，却忘了在循环之前初始化。
     * 原来会**静默读到 0**：编译通过、程序照跑，只是第一帧算出一个巨大的
     * 假位移，表现为"鼠标猛地一跳"。现象与原因相距极远。
     *
     * ⇒ 现在走 `FAULT_MEM_UNINIT` 并记住槽号，上层能写成
     *   "你读了 k:2 但从没写过它" 回灌给模型 —— 模型下一轮自己就补上了
     *   （**实测它确实补上了**：第 2 次就交了带 5 个槽初始化的正确版本）。 */
    {
      TestHal h;
      char err[300] = {0};
      SandboxVM::Program p;
      const char* bad =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"u\",\"code\":["
        "{\"op\":\"mem_rd\",\"key\":2},{\"op\":\"out\"}]}";
      check(sandbox_vm.compile(bad, strlen(bad), p, err, sizeof(err)),
            "**编译期不管内存初始化**（那是运行期事实，不是语法错）");
      int32_t in[1] = {0};
      SandboxVM::RunResult r = sandbox_vm.run(p, h, in, 0, nullptr);
      check(!r.ok && r.fault == SandboxVM::FAULT_MEM_UNINIT,
            "**读未写过的槽 ⇒ FAULT_MEM_UNINIT**（不再静默返回 0）");
      check(strcmp(SandboxVM::fault_name(r.fault), "mem_uninitialized") == 0,
            "故障名可读");
      /* 正例：先写后读必须正常 —— 否则上面那条可能只是"把所有 mem_rd 都拒了"。
       * ⚠️ `mem_wr` / `mem_rd` 是**命名参数**（`key:` / `value:`），不是栈式。
       *    我第一版把它当成栈式写了 `loadc 2 / loadc 42 / mem_wr`，
       *    而编译器根本不看栈上那两个值 —— 它按 `key:0 value:0` 编成
       *    "往槽 0 写 0"，于是读槽 2 读到的是 0 ⇒ 断言失败，**实现是对的**。
       *    （同一类错我在本轮踩了两次：把"命名参数"和"栈式"搞反。）
       *    顺带确认运行期弹栈顺序：`OP_MEM_WR` 先弹 **value** 再弹 **key**，
       *    而发射顺序是 `LOADC key` → `LOADC value` ⇒ 栈是 [key, value] —— 一致。 */
      const char* good =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"u\",\"code\":["
        "{\"op\":\"mem_wr\",\"key\":2,\"value\":42},"
        "{\"op\":\"mem_rd\",\"key\":2},{\"op\":\"out\"}]}";
      check(sandbox_vm.compile(good, strlen(good), p, err, sizeof(err)) &&
            sandbox_vm.run(p, h, in, 0, nullptr).ok,
            "**先 mem_wr 再 mem_rd 正常跑**（证明上一条不是一刀切）");
      check(sandbox_vm.run(p, h, in, 0, nullptr).result == 42,
            "并且读到的是写进去的值");
      (void)err;
    }
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
