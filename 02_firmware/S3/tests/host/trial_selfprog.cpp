/**
 * @file trial_selfprog.cpp
 * @brief **AI 自编程闭环 · 高保真试用器（PC 侧）** —— 跑的是固件真实代码。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 它凭什么叫"保真"（这是本文件存在的全部理由）
 * ══════════════════════════════════════════════════════════════════════════
 * 它**不是**仿真层那套 Python 副本。它直接链接固件里那四个真源：
 *
 *   `build_payload.cpp`  入口校验：rule / dsl / unsupported 三态判定、
 *                        花括号深度配对取 JSON、纠偏提示
 *   `sandbox_vm.cpp`     **58 个 opcode** 的字节码编译器 + 执行器（含 fault 码）
 *   `program_store.cpp`  安装 / 版本环 / 原子换装 / 崩溃回滚
 *   `io_engine.cpp`      规则引擎（触发器 → 动作 → 钳位）
 *
 * ⇒ **凡是这里判"拒绝"的，真机一定拒绝**；凡是这里跑出的结果，真机是同一份
 *    指令语义（`hal_stub` 只替掉了"动作落到哪个物理器件"）。
 *
 * ⚠️ 保真的边界，必须说清：
 *   · 动作的**执行者**是 `TrialTraceHal`（记录器），不是真器件 ⇒
 *     它能证明"AI 的 `led_set` 真的到了 HAL"，**不能**证明"灯真的亮了"。
 *   · 没有屏幕/触摸/传感器/电源：真实器件行为只能等真机。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么用 JSON 输出而不是漂亮的中文
 * ══════════════════════════════════════════════════════════════════════════
 * 调用方是 Python 编排器（它负责调 DeepSeek、做纠偏重试、把结果渲染给人看）。
 * 结构化的输出让"判定"与"呈现"分开：**判定在 C++（真源），呈现随便改**。
 * 若把中文直接印在这里，编排器就只能靠正则去猜结论 —— 那就是在给真源加一层
 * 会漂的翻译。
 *
 * 用法:  trial_selfprog <response_body_file> [--json]
 *   入参文件里放**完整的 DeepSeek 响应体**（{"choices":[{"message":...}]}）。
 *   刻意从"HTTP 响应体"这个真实入口开始，而不是直接喂 DSL ——
 *   否则就跳过了"取正文"这一步，而那一步正是 T20 §1 第一件事要钉住的。
 */
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>

#include "program_store.h"
#include "sandbox_vm.h"
#include "build_payload.h"
#include "ai_prompts.h"
#include "cpet_fs_host.h"

/* ── 宿主机垫层需要的全局符号（与 T20 用同一套）──────────────────────────── */
static uint32_t g_now_ms = 1000;
extern "C" uint32_t millis(void) { return g_now_ms; }
CpetHostSerial Serial;

/* ══════════════════════════════════════════════════════════════════════════
 * 记录型 HAL：把 AI 程序发出的**每一个动作**按顺序记下来
 * ══════════════════════════════════════════════════════════════════════════
 * 这是"效果可观察"的落点。没有它，程序跑成功了也只是一句"ok"，
 * 而用户想知道的是"我的宠物到底做了什么"。
 *
 * ⚠️ 这里如实反映两条已确认的硬件事实，不假装它们不存在：
 *   · `beep(freq, ms)` 在本机上 **只震动**（没有喇叭/蜂鸣器）——
 *     所以它记成 "vibrate"，而不是 "beep"，免得看的人以为听到了声音。
 *   · 震动只有**开/关**，没有强度。 */
struct TraceHal : public HardwareHal {
  std::vector<std::string> acts;

  void push(const std::string& s) { acts.push_back(s); }
  static std::string num(long v) { char b[32]; snprintf(b, sizeof(b), "%ld", v); return b; }
  static std::string rgb(uint32_t c) {
    char b[32];
    snprintf(b, sizeof(b), "#%02X%02X%02X", (unsigned)((c >> 16) & 0xFF),
             (unsigned)((c >> 8) & 0xFF), (unsigned)(c & 0xFF));
    return b;
  }

  void led_set(uint32_t c) override { push("led_set " + rgb(c)); }
  void led_flash(uint32_t c, uint16_t n, uint16_t p) override {
    push("led_flash " + rgb(c) + " x" + num(n) + " every " + num(p) + "ms");
  }
  void led_pulse(uint32_t c, uint16_t d) override {
    push("led_pulse " + rgb(c) + " " + num(d) + "ms");
  }
  /* ⚠️ 本机没有喇叭：`beep` 的实现就是震动（见 hardware_hal.h 的记账）。
   *    这里按**实际发生的事**记录。 */
  void beep(uint16_t f, uint16_t d) override {
    (void)f;   /* 频率被丢弃 —— 真机也是丢弃（震动没有音高） */
    push("vibrate " + num(d) + "ms  (无喇叭: beep 实为震动)");
  }
  void vibrate(uint16_t d) override { push("vibrate " + num(d) + "ms"); }
  void ui_page(UiPage p) override { push("ui_page " + num((long)p)); }
  void ui_face(Face f) override { push("ui_face " + num((long)f)); }
  void ui_text(const char* t) override { push(std::string("ui_text \"") + (t ? t : "") + "\""); }
  void ui_font_size(uint8_t s) override { push("ui_font_size " + num(s)); }
  void ui_screensaver(uint8_t m) override { push("ui_screensaver " + num(m)); }
  void a2dp_mute(bool on) override { push(std::string("a2dp_mute ") + (on ? "true" : "false")); }
  void a2dp_volume(uint8_t v) override { push("a2dp_volume " + num(v)); }
  void mp3_control(Mp3Cmd c) override { push("mp3_control " + num((long)c)); }
  void backlight(uint8_t l) override { push("backlight " + num(l)); }
  void timer_set(const char* n, uint32_t s) override {
    push(std::string("timer_set \"") + (n ? n : "") + "\" " + num(s) + "s");
  }
  void system_action(SystemAction a) override { push("system_action " + num((long)a)); }

  /* （`sensor_read` 在下面：它要能返回模拟的触摸坐标） */

  /* 🔴 **输入源**：AI 程序里 `input(key1)` / `input(touch)` 会调到
   * `input_read()`。设备上这个值来自真按键/触摸；PC 上没有，所以这里给它
   * 一组**可由命令行设定**的读数（`--input key1=1`）。
   *
   * 为什么必须能设 —— 实测：模型产出的第一个"正确"程序就是
   *     input(key1) -> jz end -> led_pulse(蓝) -> loadc 7 -> out
   * 若输入恒为 0，程序**走空分支**：结果仍是 7（看着像成功），
   * 而**动作轨迹是空的** —— "灯根本不亮"。
   * 那不是程序错，是**我的模拟器缺了输入**。
   * ⇒ 不补这一块，"验证自编程"就只验证了"算术能跑"，验证不了"能做事"。 */
  /* 🔴 **触摸序列**：`sensor(touch_x/touch_y/touch_down)` 读的是"当前触摸状态"。
   *
   * 为什么需要一整串而不是一个值：触控板转鼠标的程序**必须**靠
   * "这一帧的位置 − 上一帧的位置"算位移。只喂一个坐标的话，
   * 位移恒为 0 —— 程序看着跑通，**鼠标一动不动**。
   * 这与我给 `input_read` 加 `key1=1` 是同一个理由：
   * **模拟器缺了输入，"验证"就退化成"算术能跑"。**
   *
   * 坐标是**面板原始值 0~4095**（见 hardware_hal.h 的 SensorId 注释），
   * 不是 0~409 的面板像素 —— 这个区别会让"比例算错"看起来像"移动太慢"。 */
  int32_t key_vals[4] = {0, 0, 0, 0};
  int32_t touch_val = 0;
  int32_t touch_x = 0, touch_y = 0, touch_down = 0;

  /* 触摸样本序列：x:y:down。见下面 `--touch-script` 的说明。 */
  struct TouchSample { int32_t x, y, down; };
  std::vector<TouchSample> touch_script;

  int32_t input_read(InputSrc s) override {
    const int i = (int)s;
    if (i >= 0 && i < 4) return key_vals[i];
    if (s == InputSrc::TOUCH) return touch_val;
    return 0;
  }

  int32_t sensor_read(SensorId id) override {
    switch (id) {
      case SensorId::TOUCH_X:    return touch_x;
      case SensorId::TOUCH_Y:    return touch_y;
      case SensorId::TOUCH_DOWN: return touch_down;
      default: return 0;         /* 其它传感器在 PC 上没有真实来源，如实给 0 */
    }
  }

  void notify(uint32_t e) override { push("notify " + num(e)); }
  void hid_mouse_move(int16_t x, int16_t y) override {
    push("hid_mouse_move " + num(x) + "," + num(y));
  }
  void hid_mouse_click(uint8_t b) override { push("hid_mouse_click " + num(b)); }
  void hid_keyboard(uint8_t k, uint8_t p) override {
    push("hid_keyboard key=" + num(k) + (p ? " press" : " release"));
  }
};

/* ── JSON 输出：手写转义 ──────────────────────────────────────────────────
 * 不引 JSON 库的理由：要输出的东西是**已知形状**的一层对象，
 * 而引库会多一个依赖；真正需要小心的只有字符串转义，那正好是下面这个函数。
 * ⚠️ 控制字符必须转义成 \uXXXX —— 模型输出里出现裸控制字符是常见的，
 *    不转义会产出一个**自己也解析不了**的 JSON，而现象是"编排器说输出是坏的"，
 *    看起来像 C++ 侧崩了。 */
static std::string jesc(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
      case '"':  o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n";  break;
      case '\r': o += "\\r";  break;
      case '\t': o += "\\t";  break;
      case '\b': o += "\\b";  break;
      case '\f': o += "\\f";  break;
      default:
        if (c < 0x20) {
          char b[8];
          snprintf(b, sizeof(b), "\\u%04X", (unsigned)c);
          o += b;
        } else {
          o += (char)c;   /* UTF-8 直通（≥0x80 的字节原样输出） */
        }
    }
  }
  return o;
}

static std::string read_file(const char* path, bool* ok) {
  *ok = false;
  FILE* f = fopen(path, "rb");
  if (!f) return "";
  std::string s;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
  fclose(f);
  *ok = true;
  return s;
}

/* 模仿 `CloudAIEngine::parse_chat_reply` 的取正文（与 T20 用同一条路径）。
 * 真品依赖 ESP 头、上不了宿主机，所以这一步是等价复现；形状由 T20 的用例钉住。
 *
 * 🔴 v0.10.46 实测发现：DeepSeek 有时会把 `content` 回成**双层编码**的字符串——
 *    即 `content` 本身是一个"装着 JSON 的字符串字面量"：
 *        "content": "{\"format\":\"cpet-dsl\",...}"
 *    而 `doc["content"] | (const char*)nullptr` 取出来的是**带转义的文本**，
 *    交给 `validate()` 时它看到的是 `{\"format\"...` —— 于是报
 *    "缺少 format 标记"，看起来像模型没写对，其实是**我们没解码**。
 *
 *    这不是假想的：本轮就撞上了，而且它**只在带历史的对话里**出现
 *    （澄清阶段的上下文中模型倾向于把 JSON 当字符串再包一层）。
 *
 * ⇒ 两种形状都要能吃：`content` 是**对象**就直接序列化；
 *    是**字符串**就先反序列化再序列化。这样"被检查的"与"被安装的"仍是同一份。 */
static bool take_content(const char* body, std::string* out) {
  JsonDocument doc;
  if (deserializeJson(doc, body)) return false;
  JsonVariantConst cv = doc["choices"][0]["message"]["content"];
  if (cv.isNull()) return false;
  if (cv.is<const char*>()) {
    const char* c = cv.as<const char*>();
    if (!c) return false;
    /* 若这个字符串**本身**是一个 JSON 对象，就解一层 —— 见上面那段记账。
     * 判据：去掉前导空白后第一个字符是 '{'。 */
    const char* p = c;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
    if (*p == '{') {
      JsonDocument inner;
      if (!deserializeJson(inner, c)) {
        std::string norm;
        serializeJson(inner, norm);
        *out = norm;
        return true;
      }
    }
    *out = c;
    return true;
  }
  /* content 直接就是对象/数组（少见的服务端行为）—— 序列化它，保证
   * "取正文"这一步的输出总是**文本**，与真品一致。 */
  std::string norm;
  serializeJson(cv, norm);
  *out = norm;
  return true;
}

/* 解析 `--input key1=1` / `--input touch=1`。按键与触摸分别落在哪一路，
 * 由 `InputSrc` 枚举决定（KEY1..KEY4 = 0..3，TOUCH = 4）。 */
static void apply_input(TraceHal* hal, const char* spec) {
  /* 形如 key1=1 */
  const char* eq = strchr(spec, '=');
  if (!eq) return;
  std::string name(spec, (size_t)(eq - spec));
  const int32_t val = (int32_t)strtol(eq + 1, nullptr, 10);
  for (int i = 0; i < 4; ++i) {
    char k[8];
    snprintf(k, sizeof(k), "key%d", i + 1);
    if (name == k) { hal->key_vals[i] = val; return; }
  }
  if (name == "touch") hal->touch_val = val;
}

int main(int argc, char** argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: trial_selfprog <response_body_file> [--input key1=1]..."
                    " [--touch-script x:y:down,x:y:down,...]\n");
    return 2;
  }
  /* 口令式输入允许出现多次：AI 程序可以同时看多个输入源。 */
  TraceHal hal;
  bool dump = false;
  for (int i = 2; i < argc; ++i) {
    if (strcmp(argv[i], "--dump") == 0) {
      dump = true;   /* 把编译后的字节码也输出，排栈类故障用 */
    } else if (strcmp(argv[i], "--input") == 0 && i + 1 < argc) {
      apply_input(&hal, argv[++i]);
    } else if (strcmp(argv[i], "--touch-script") == 0 && i + 1 < argc) {
      /* `x:y:down,x:y:down,...` —— 触摸样本序列（坐标是面板原始值 0~4095）。
       * 用来测"触控板转鼠标"这类**靠帧间位移**的程序。 */
      std::string spec(argv[++i]);
      size_t pos = 0;
      while (pos <= spec.size()) {
        const size_t comma = spec.find(',', pos);
        const std::string one = spec.substr(
            pos, (comma == std::string::npos ? spec.size() : comma) - pos);
        if (!one.empty()) {
          TraceHal::TouchSample s = {0, 0, 0};
          if (sscanf(one.c_str(), "%d:%d:%d", &s.x, &s.y, &s.down) >= 2) {
            hal.touch_script.push_back(s);
          }
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
      }
    }
  }

  bool file_ok = false;
  const std::string body = read_file(argv[1], &file_ok);
  if (!file_ok) {
    fprintf(stderr, "cannot read %s\n", argv[1]);
    return 2;
  }

  std::string content;
  const bool got = take_content(body.c_str(), &content);

  std::string out = "{\n";
  auto kv_s = [&](const char* k, const std::string& v, bool last = false) {
    out += "  \""; out += k; out += "\": \""; out += jesc(v); out += "\"";
    out += last ? "\n" : ",\n";
  };
  auto kv_b = [&](const char* k, bool v, bool last = false) {
    out += "  \""; out += k; out += "\": "; out += (v ? "true" : "false");
    out += last ? "\n" : ",\n";
  };
  auto kv_i = [&](const char* k, long v, bool last = false) {
    char b[32]; snprintf(b, sizeof(b), "%ld", v);
    out += "  \""; out += k; out += "\": "; out += b;
    out += last ? "\n" : ",\n";
  };

  kv_b("content_parsed", got);
  kv_s("content", content);

  if (!got) {
    kv_s("stage", "no-content");
    kv_b("accepted", false);
    kv_s("message", "从响应体里取不到 choices[0].message.content（网络错误页/空响应）", true);
    out += "}\n";
    fputs(out.c_str(), stdout);
    return 0;
  }

  /* ── 入口校验（固件真源）────────────────────────────────────────────── */
  build_payload::Result vr;
  const bool vok = build_payload::validate(content.c_str(), "auto", vr);

  kv_s("stage", vok ? "validated" : "rejected");
  kv_s("kind", build_payload::kind_name(vr.kind));
  kv_b("accepted", vok);
  kv_b("repaired", vr.repaired);
  kv_i("attempt", vr.attempt);
  kv_s("error", vr.error);
  /* 纠偏提示：这是"失败时该回灌给模型什么"的真源。
   * 编排器靠它做重试，而不是自己编一句话。 */
  if (!vok) {
    char hint[512] = {0};
    build_payload::build_repair_hint(vr, hint, sizeof(hint));
    kv_s("repair_hint", hint);
  }

  /* UNSUPPORTED 是**合法终态**，不是故障（见 build_payload.h）：
   * 模型说"这超出我的能力范围"时，不该被当成错误。 */
  if (vr.kind == build_payload::Kind::UNSUPPORTED) {
    kv_s("message", "模型声明该需求超出能力范围（合法终态，不是故障）");
  }

  if (!vok || vr.kind != build_payload::Kind::DSL) {
    /* 只有 DSL 走装载+执行；RULE 走 io_engine（本轮不在此驱动，
     * 因为规则引擎需要"事件"才动，而事件来自真机按键/触摸）。 */
    if (vok && vr.kind == build_payload::Kind::RULE) {
      kv_s("dir", vr.json);
      kv_s("message", "校验通过（规则 JSON）；规则引擎需真机事件驱动，见 io_engine");
    }
    kv_b("executed", false, true);
    out += "}\n";
    fputs(out.c_str(), stdout);
    return 0;
  }

  const std::string norm(vr.json);
  kv_s("dir", norm);

  /* ── 安装（固件真源）────────────────────────────────────────────────── */
  cpet_fs_host::fs_reset();      /* 每次试用都从空盘开始，结果可复现 */
  program_store.abort_run();
  char perr[200] = {0};
  const char* app_id = "trial";
  const bool installed = program_store.install(app_id, norm.c_str(), norm.size(),
                                              perr, sizeof(perr));
  kv_b("installed", installed);
  kv_s("install_error", perr);
  if (!installed) {
    kv_b("executed", false, true);
    out += "}\n";
    fputs(out.c_str(), stdout);
    return 0;
  }

  /* ── 装载字节码（把 AI 程序的结构如实报出来）───────────────────────── */
  SandboxVM::Program prog;
  char cerr[200] = {0};
  const bool compiled = sandbox_vm.compile(norm.c_str(), norm.size(), prog, cerr, sizeof(cerr));
  kv_b("compiled", compiled);
  kv_s("compile_error", cerr);
  if (compiled) {
    kv_s("program_name", prog.name);
    kv_i("code_len", prog.code_len);
    kv_i("string_count", prog.string_count);
    kv_i("input_count", prog.input_count);
  }

  /* `--dump`：把**编译后的字节码**逐条列出来。
   *
   * 为什么需要它：排一个"栈溢出/栈下溢"时，只看到 `FAULT_STACK_O` 是没用的 ——
   * 要知道**是哪条指令**在循环里越攒越多。实测模型的程序在 347 条指令后
   * 栈溢出，靠踩行号才找到"某条指令少弹了一个"。
   * ⚠️ 它只影响输出，不影响执行 —— 关掉时行为完全一样。 */
  if (dump) {
    out += "  \"code\": [";
    for (int i = 0; i < prog.code_len; ++i) {
      char b[160];
      snprintf(b, sizeof(b), "%s\n    {\"i\":%d,\"op\":\"%s\",\"a\":%d,\"b\":%d}",
               (i ? "," : ""), i, SandboxVM::op_name((SandboxVM::Op)prog.code[i].op),
               (int)prog.code[i].a, (int)prog.code[i].b);
      out += b;
    }
    out += prog.code_len ? "\n  ],\n" : "],\n";
  }

  /* ── 执行（走 program_store 的真实生命周期：含配额、崩溃分类）────────── */
  /* `hal` 在 main 开头就建好了（`--input` 要往里填读数）—— 这里不能重建，
   * 否则命令行给的输入会被一份全新的全零 HAL 覆盖掉。 */
  /* 🔴 配额要按**要喂多少帧**来定，不能用默认值。
   *
   * 默认是 `max_elapsed_ms = 1 小时`（模拟时间）。触控板程序每帧 `wait 16~20ms`，
   * 于是 5 个样本 × 3 片 ≈ 不到 300ms，远不到默认上限 —— 但**指令数**会先撞墙：
   * `SLICE_INSNS_DEFAULT = 400`，5 样本 × 3 片 = 6000 条指令，
   * 而一个 50 条的循环跑 100 圈就是 5000 条 ⇒ 被判 `FAULT_BUDGET`（"死循环"）。
   *
   * 实测：模型写的程序**本身完全正确**（`hid_move` 前算好了 Δx/Δy 并除以 8），
   * 却因为我的配额给太小而被判 `budget` 崩溃 —— 一个**正确的程序**在我的
   * 试用器里"崩了"。那是试用器的错，不是模型的错。
   * ⇒ 按"样本数 × 每样本片数"给足配额。 */
  ProgramStore::Limits lim;
  if (!hal.touch_script.empty()) {
    /* ⚠️ 程序**自己声明过** `limits` 时要用它的 —— 否则我们会把
     * "模型声明它可以跑 500 片" 变成"我们只给 20 片就判它超预算"。
     * 实测：模型给触控板程序写了 `{"limits":{"max_ticks":500}}`，
     * 而我的 harness 只喂了 5 样本 × 4 片 = 20 片 ⇒ 被判 `budget` 崩溃，
     * **而程序本身是对的**。那是试用器的错。
     * ⇒ 用 install 时取到的该 app 配额（`limits_of()`）。 */
    lim = program_store.limits_of(app_id);
    if (lim.max_ticks == 0) lim.max_ticks = 5000;      /* 0 = 不限制；给个安全上限 */
    if (lim.max_elapsed_ms == 0) lim.max_elapsed_ms = 3600000u;
  }
  const bool launched = program_store.launch(app_id, hal, nullptr,
                                             hal.touch_script.empty() ? nullptr : &lim);

  kv_b("launched", launched);
  bool running = launched;
  int guard = 0;

  /* ══════════════════════════════════════════════════════════════════════
   * 有触摸序列时：**一步一步喂**，而不是一口气跑完
   * ══════════════════════════════════════════════════════════════════════
   * 理由：触控板转鼠标的程序是**常驻循环**，它每一帧读一次当前触摸，
   * 和上一帧比较算位移。要么：
   *   · 一口气跑完 ⇒ 触摸值全程不变 ⇒ 位移恒 0 ⇒ 鼠标不动，
   *     而程序"跑通了" —— 这正是最难发现的那种"看着对其实没做"；
   *   · 或者 **每喂一个触摸样本就跑一小片**，让程序真的经历"手指在动"。
   * 这里走后者：每个样本 tick 一片（`SLICE_INSNS_DEFAULT` 条指令），
   * 就是设备主循环的节奏。 */
  /* 🔴 判"常驻"必须看**控制流**，不能看"有没有给触摸脚本"。
   *
   * 实测（本轮自己出的"番茄钟"需求）：模型写了一个 25/5 循环的常驻程序，
   * 因为没有触摸脚本，就走了静态重放的"跑到停"分支 —— 而常驻程序永远不停
   * ⇒ 撞 `INSN_BUDGET` ⇒ 报 `FAULT_BUDGET` ⇒ 上层看到 `stop=crashed`，
   * **一个行为正确的番茄钟被报成崩溃**（轨迹里明明有 `ui_text "休息"`、
   * `vibrate 200ms`）。
   *
   * ⇒ 扫一遍字节码：只要存在**回跳**（目标 ≤ 自身），它就是循环/常驻，
   *    绝不做"跑到停"的静态重放。
   *
   * ⚠️ 前提：跳转偏移已由编译器回填成真实相对偏移（v0.10.47 的标签修复）。
   *    那之前这里算出来的目标是错的，这个判据也会跟着错。 */
  bool has_back_edge = false;
  for (int i = 0; i < prog.code_len; ++i) {
    const SandboxVM::Op bo = (SandboxVM::Op)prog.code[i].op;
    if (bo != SandboxVM::OP_JMP && bo != SandboxVM::OP_JZ &&
        bo != SandboxVM::OP_JNZ) continue;
    const int tgt = i + (int)prog.code[i].b;
    if (tgt <= i) { has_back_edge = true; break; }
  }

  const bool scripted = !hal.touch_script.empty();

  /* 常驻但**没有**触摸脚本时，也要给它若干片真跑 —— 否则既看不到动作轨迹，
   * 又会被"跑到停"判成预算耗尽。 */
  if (!scripted && has_back_edge) {
    const int IDLE_SLICES = 200;
    for (int k = 0; k < IDLE_SLICES && running; ++k) {
      g_now_ms += 16;
      running = program_store.tick(hal);
      ++guard;
    }
    if (running) { program_store.abort_run(); kv_b("stopped_by_us", true); }
  }

  if (scripted) {
    /* 🔴 每个样本要给**够多**的 tick，不能"一样本一 tick"。
     *
     * 实测（本轮踩到的）：触控板程序写成 `wait 16` 的循环，而
     * `program_store.tick()` 一次只推进**一片**（默认 400 条指令）、
     * 且 `wait 16` 会把模拟时钟推 16ms。
     * 我第一版对每个触摸样本只调 1 次 tick ⇒ 5 个样本只有 5 片 ⇒
     * 程序里的"每帧算一次位移"根本来不及跑第二次 ⇒ 轨迹全是
     * `hid_mouse_move 0,0`（**第一帧的基准帧**），鼠标在真机上不会动。
     *
     * 设备上主循环是 100ms 一次 housekeeping、触摸 20ms 一次，
     * 而程序自己 wait 16ms ⇒ 一帧大概要 1~2 片。
     * 这里给每个样本 `SLICES_PER_SAMPLE` 片，让"16ms 一帧"真的能跑起来。 */
    const int SLICES_PER_SAMPLE = 4;
    for (size_t i = 0; i < hal.touch_script.size() && running; ++i) {
      {
        const TraceHal::TouchSample& s = hal.touch_script[i];
        hal.touch_x = s.x; hal.touch_y = s.y; hal.touch_down = s.down;
      }
      for (int k = 0; k < SLICES_PER_SAMPLE && running; ++k) {
        g_now_ms += 16;                     /* 一帧 ≈ 60 Hz */
        running = program_store.tick(hal);
        ++guard;
      }
    }
    /* 样本喂完了而程序还在循环 ⇒ 它是**常驻**程序（预期如此）。
     * 🔴 但不能就此 abort —— `program_store` 自己会按**程序声明的配额**
     * （`limits.max_ticks`）停下来，那才是"它想跑多久"的答案。
     * 我第一版在这里直接 abort，于是"程序声明可跑 500 片"变成
     * "我们只给了 20 片" ⇒ 上层只能看到 `aborted`，看不出它会跑多久。
     * ⇒ 让它自己跑到结束（配额用完 = 正常结束），只留一个硬上限防死循环。 */
    int extra = 0;
    while (running && extra++ < 4000) {
      g_now_ms += 16;
      running = program_store.tick(hal);
      ++guard;
    }
    if (running) {
      /* 真的还没停（配额设成"不限"）⇒ 模拟用户按停止。 */
      program_store.abort_run();
      kv_b("stopped_by_us", true);
    }
  } else {
    while (running && guard++ < 200000) {
      g_now_ms += 1;               /* 时间由"设备"推进 —— 程序里的 wait 才有意义 */
      running = program_store.tick(hal);
    }
  }
  kv_i("ticks", guard);
  kv_i("elapsed_ms", (long)program_store.last_elapsed_ms());
  kv_s("stop_reason", ProgramStore::stop_reason_name(program_store.last_stop_reason()));
  if (scripted) kv_i("touch_samples", (long)hal.touch_script.size());

  /* 再用 run() 走一遍拿**返回值与 fault 码**：
   * `tick()` 路径只给"结束原因"，而用户会问"它算出几"。
   *
   * 🔴 但**常驻程序不能这样再跑一遍** —— 这一条是我实测踩出来的：
   *    触控板程序是无限循环（`jmp` 回开头），静态 `run()` 会一路跑到
   *    配额/故障为止；而且此时 HAL 的触摸状态停在**最后一个样本**
   *    （手指已抬起，`touch_down=0`），程序走的是**另一条分支**。
   *    于是报出来的 fault 来自"和我刚验证的那次执行**不同的**路径" ——
   *    我第一版就把它印成了 `stack_underflow`，看起来像"这个程序崩了"，
   *    而真正发生的事是：**拖动那段跑得好好的，是我这次重放把它弄崩的**。
   *
   * ⇒ 判定以**脚本化那一次**为准。静态重放只对**非常驻**程序做。 */
  SandboxVM::RunResult rr;
  rr.ok = false;
  rr.fault = SandboxVM::FAULT_OK;
  /* 🔴 判"常驻"不能只看 `ABORTED`。
   *
   * 实测：一个**正确**的触控板程序被我判成 `budget` 崩溃了三次 ——
   * 因为它在**静态重放**（`sandbox_vm.run()`）里是无限循环，
   * 跑到指令预算上限就被判 `FAULT_BUDGET`。而那次重放**本来就不该做**：
   *   · 它跑的是"最后一个触摸样本"（手指已抬起）那条分支；
   *   · 而且它没有任何"用户停止"的动作，必然跑满预算。
   * ⇒ 只要**脚本化执行没结束**（程序还在循环、是我们主动 abort 的），
   *    或者静态重放报的是 `FAULT_BUDGET`（说明它根本不会自己停），
   *    就按**常驻程序**处理：不把重放的 fault 当成"程序坏了"。
   *
   * 这条错误的代价很具体：**一个正确的程序被我的试用器判成崩溃**，
   * 于是纠偏提示回灌了三次"你崩了"，模型把对的改成错的。 */
  /* 常驻 = 有触摸脚本（已按设备节奏喂过）**或** 控制流里有回跳（循环）。
   * 两者都不适合再做"跑到停"的静态重放 —— 那种重放对它们只会给出
   * `FAULT_BUDGET`，把正确程序报成崩溃。 */
  const bool resident = scripted || has_back_edge;
  if (!resident) {
    int32_t inputs[4] = {0, 0, 0, 0};
    rr = sandbox_vm.run(prog, hal, inputs, 0, nullptr);
    kv_b("run_ok", rr.ok);
    kv_i("result", (long)rr.result);
    /* ⚠️ 三个字段必须分开报，否则看的人会得出错结论（我第一版就印出了
     *    "fault=none（正常结束=False）"这种自相矛盾的一行）：
     *      `fault_code_name`  "none" 是 `FAULT_OK` 的**代号**，不是"出了个叫 none 的故障"；
     *      `faulted`          = 真的发生了故障（fault != FAULT_OK）；
     *      `fault_is_normal_end` = 故障是否属于"程序没错、是现在不能用"
     *                          （资源被别人占着等）。**FAULT_OK 对它返回 false 是对的** ——
     *                          "没故障"本来就不是"故障的一种正常结束"。 */
    kv_s("fault_code_name", SandboxVM::fault_name(rr.fault));
    kv_i("fault_code", (long)rr.fault);
    kv_b("faulted", rr.fault != SandboxVM::FAULT_OK);
    kv_b("fault_is_normal_end", SandboxVM::fault_is_normal_end(rr.fault));
    kv_i("vm_insns", (long)rr.insns);
    kv_i("vm_elapsed_ms", (long)rr.elapsed_ms);
  } else {
    /* 常驻程序：不重放，而是把"它是常驻的"这件事**如实报出来**。 */
    kv_b("resident", true);
    /* ⚠️ `resident` 只说明"没做重放"，**不说明跑对了**。
     * 我第一版只报这一句 ⇒ 一个**崩了的**常驻程序与一个被我们 abort 的
     * 正常常驻程序**在输出上长得一模一样**，上层只能靠猜
     * （实测：`crashed` 与 `aborted` 都只印"常驻程序"）。
     * ⇒ 把**脚本化那一次**的结束原因与故障码如实报出来。 */
    kv_s("scripted_stop", ProgramStore::stop_reason_name(program_store.last_stop_reason()));
    kv_s("scripted_fault", SandboxVM::fault_name(program_store.last_fault()));
    kv_b("scripted_faulted", program_store.last_fault() != SandboxVM::FAULT_OK);
    kv_s("run_ok_note",
         "常驻程序（无限循环）：不做静态重放 —— 重放会跑到配额/故障，"
         "且此时触摸已抬起、走的是另一条分支，报出来的 fault 与刚才验证的执行无关");
  }

  /* 🔴 v0.10.45：把**运行期故障**也变成给模型的纠偏提示。
   *
   * 为什么这一步是必须的：模型写的程序常常"编译通过、运行崩"。
   * 之前这种情形只报一句 `故障=mem_uninitialized`，**AI 看不到** ——
   * 于是它下一轮只会把同一份程序再交一遍（实测 3 次完全一样）。
   * 现在把故障码 + **出问题的内存槽**写成人话回灌：
   * "你读了 k:2，但从没写过它 —— 在循环之前先给它一个初值"。
   * 模型拿到这句就能自己改对，而不是重掷骰子。 */
  {
    const uint8_t lf = program_store.last_fault();
    const int16_t slot = program_store.last_fault_slot();
    if (lf != SandboxVM::FAULT_OK && !SandboxVM::fault_is_normal_end(lf)) {
      char hint[420] = {0};
      if (lf == SandboxVM::FAULT_MEM_UNINIT && slot >= 0) {
        snprintf(hint, sizeof(hint),
                 "（上次程序**编译通过但运行崩了**：读了内存槽 k:%d，却从没往它写过 —— "
                 "`load` 一个没 `store` 过的槽会立刻报错。"
                 "在循环**开始之前**先给这个槽一个初值（loadc 0 + store k:%d），"
                 "并且检查所有 load 之前是否都有对应的 store。）", (int)slot, (int)slot);
      } else {
        snprintf(hint, sizeof(hint),
                 "（上次程序**编译通过但运行崩了**：%s。"
                 "常见原因：栈上取到空、内存槽没先写、或循环里读到了未初始化的值。）",
                 SandboxVM::fault_name(lf));
      }
      kv_s("repair_hint", hint);
    }
  }

  /* ── 动作轨迹：用户真正想看的"它做了什么" ────────────────────────────
   * ⚠️ 两次运行（tick 路径 + run 路径）都会调 HAL ⇒ 轨迹里有重复。
   *    如实打出来并**说明**，而不是去重装成"发生了一次" ——
   *    去重会让"程序真的发了两次指令"这种 bug 看不出来。 */
  out += "  \"trace\": [";
  for (size_t i = 0; i < hal.acts.size(); ++i) {
    out += "\n    \""; out += jesc(hal.acts[i]); out += "\"";
    if (i + 1 < hal.acts.size()) out += ",";
  }
  out += hal.acts.empty() ? "],\n" : "\n  ],\n";
  kv_i("trace_count", (long)hal.acts.size());
  kv_s("trace_note",
       "每次执行（program_store.tick 生命周期，或非常驻程序的 sandbox_vm.run）都经过 HAL，"
       "故轨迹可能含重复项");
  kv_b("executed", true, true);
  out += "}\n";
  fputs(out.c_str(), stdout);
  return 0;
}
