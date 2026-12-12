/**
 * @file build_payload.cpp
 * @brief AI 产出物入口校验实现（纯逻辑）。
 */
#include "build_payload.h"
#include "utf8_safe.h"
#include <string.h>
#include <stdio.h>
/* v0.9.1: for EXT_RAM_BSS_ATTR (static object -> PSRAM). Expands to nothing
 * when PSRAM is disabled, so this stays portable. */
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define CPET_EXT_BSS EXT_RAM_BSS_ATTR
#else
#include "esp_attr.h"
#define CPET_EXT_BSS
#endif

namespace build_payload {

const char* kind_name(Kind k) {
  switch (k) {
    case Kind::UNSUPPORTED: return "unsupported";
    case Kind::RULE:        return "rule";
    case Kind::DSL:         return "dsl";
    default:                return "invalid";
  }
}

/* ============================================================================
 * JSON 提取：从每个候选 '{' 起**真正解析一次**，取第一个能解析成对象的位置
 *
 * 为什么不是"数花括号配对"：配对只保证括号平衡，不保证那是 JSON。实测反例
 * （已写成用例）：回复里先说 "说明 {不是对象} 真正的：{\"a\":1}"，配对法会
 * 把散文里的 `{不是对象}` 当成对象返回 —— 于是模型回复里**只要出现一次口语
 * 花括号，整个程序就被判失败**，而且失败原因指向一个模型根本没写过的片段。
 *
 * 解析法把"这是不是 JSON"交给 JSON 解析器本身回答，不需要维护"什么算键"的
 * 启发式。代价是最坏 O(n) 次解析尝试（n = 回复里 '{' 的个数，实测通常为 1）。
 * ========================================================================== */

/* 只读字符串流：ArduinoJson 的 Reader 只要求 read()/readBytes() 两个方法
 * （见 ArduinoJson/Deserialization/Reader.hpp 的 duck-typing 包装）。
 * 用流而不是 (指针,长度) 的原因是：**解析器会消费到第一个完整 JSON 值为止**，
 * p 的推进量就是我们要的切片长度，于是不必再猜"哪个 '}' 才是结尾"。 */
namespace {
class StrStream {
 public:
  explicit StrStream(const char* s) : p_(s) {}
  int read() { return *p_ ? (int)(unsigned char)(*p_++) : -1; }
  size_t readBytes(char* buf, size_t len) {
    size_t i = 0;
    while (i < len && *p_) buf[i++] = *p_++;
    return i;
  }
  const char* pos() const { return p_; }

 private:
  const char* p_;
};
}  // namespace

/* MIG(ML-0284)：前置声明 —— `extract_json_object` 现在要用它来在多个候选里择优，
 * 而它的定义在下面（剥包裹层那一节）。两处**必须用同一套判据**，所以只保留一个定义。 */
static bool looks_like_payload(JsonObjectConst o);
static bool has_payload_content(JsonObjectConst o);

bool extract_json_object(const char* text, char* out, size_t cap) {
  if (!text || !out || cap < 3) return false;
  out[0] = 0;

  /* MIG(ML-0284)：优先返回**真有内容**的那个对象，而不是"第一个能解析的"。
   * 详细背景见 `has_payload_content()` 的说明。 */
  const char* fallback = nullptr;
  size_t fallback_n = 0;

  for (const char* p = text; *p; ++p) {
    if (*p != '{') continue;

    StrStream stream(p);
    JsonDocument probe;
    DeserializationError e = deserializeJson(probe, stream);
    if (e) continue;                              /* 这个 '{' 不是 JSON 起点 */
    if (!probe.is<JsonObjectConst>()) continue;   /* 解析成功但不是对象 */

    size_t n = (size_t)(stream.pos() - p);
    if (n == 0) continue;
    /* 去掉尾部空白，让 json 字段是干净的 */
    while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\t' ||
                     p[n - 1] == '\r' || p[n - 1] == '\n')) n--;

    if (has_payload_content(probe.as<JsonObjectConst>())) {
      if (n >= cap) return false;   /* 放不下：失败关闭，绝不截断 */
      memcpy(out, p, n);
      out[n] = 0;
      return true;
    }
    /* 记录**第一个能解析的对象**作为兜底（**不看它像不像 payload**）。
     *
     * 为什么兜底要这么宽：本函数是通用的"从文本里取一个 JSON 对象"，
     * 既有用例里就有 `{"a":1}` 这种与 payload 无关的输入
     * （见 test_build_payload.cpp 的提取测试）—— 那些用例是**对的**。
     * 本次真正要改的只是**取哪一个**：
     *   · 只有空壳（`{"format":"cpet-dsl"}` 没有 code）时 ⇒ 仍旧交给校验，
     *     让它报"code 缺失"这种具体错误，而不是"没找到 JSON"这种含糊错误；
     *   · 空壳后面跟着真程序时 ⇒ **取真程序**（这才是 ML-0284 的修复点）。 */
    if (!fallback) { fallback = p; fallback_n = n; }
    /* 继续往后找**有内容**的候选 */
  }

  if (fallback) {
    if (fallback_n >= cap) return false;
    memcpy(out, fallback, fallback_n);
    out[fallback_n] = 0;
    return true;
  }
  return false;   /* 没有可解析的 JSON 对象 */
}

/* ============================================================================
 * 包裹层剥除（对齐 Python pet/llm_real.py::_unwrap）
 * ========================================================================== */
static bool looks_like_payload(JsonObjectConst o) {
  return !o["unsupported"].isNull() || !o["schema_version"].isNull() ||
         !o["format"].isNull() || !o["code"].isNull();
}

/** MIG(ML-0284)：**带内容**的 payload —— 用于在多个候选对象里挑一个。
 *
 * 与 `looks_like_payload()` 的区别是有意的：
 *   · `looks_like_payload()` 是"**这是不是 payload 的形状**"，用于剥包裹层时判断
 *     "外层是不是已经是本体"，宁可宽一点（`format` 出现就算）。
 *   · 本函数是"**这个 payload 里有没有真东西**"，用于**多候选择优**。
 *
 * 为什么必须分开：模型常见行为是**先复述一遍格式再给程序**，例如
 *     `格式如下：{"format":"cpet-dsl"}\n我的程序：{"format":"cpet-dsl",...,"code":[...]}`
 * 两个候选都满足 `looks_like_payload()`（都有 `format`），于是"第一个能解析的"
 * 恰好选中了前面那个**空壳** ⇒ 校验报"code 缺失" ⇒ 明明给了正确程序却要走一次
 * 纠偏重试。用户看到的是"AI 有时要多问一次才行"。
 *
 * 所以择优时要求**有实质内容**：`code` / `rules` 是非空数组，或 `unsupported` 为真。 */
static bool has_payload_content(JsonObjectConst o) {
  if (o.isNull()) return false;
  if (o["unsupported"].is<bool>() && o["unsupported"].as<bool>()) return true;
  JsonArrayConst code = o["code"].as<JsonArrayConst>();
  if (!code.isNull() && code.size() > 0) return true;
  JsonArrayConst rules = o["rules"].as<JsonArrayConst>();
  if (!rules.isNull() && rules.size() > 0) return true;
  return false;
}

/* 把已知的包裹键剥掉，返回真正的 payload 视图。不递归，深度 1 足够：
 * 观测到的包裹都是单层（payload/data/result/output/program/rule/app）。 */
static JsonObjectConst unwrap(JsonDocument& doc) {
  JsonObjectConst root = doc.as<JsonObjectConst>();
  if (root.isNull() || looks_like_payload(root)) return root;

  static const char* const KEYS[] = {"payload", "data", "result", "output",
                                     "program", "rule", "app"};
  for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); ++i) {
    JsonObjectConst inner = root[KEYS[i]].as<JsonObjectConst>();
    if (!inner.isNull() && looks_like_payload(inner)) return inner;
  }
  return root;
}

/* ============================================================================
 * 校验
 * ========================================================================== */
/* set_err：单参数版本。故意**不**接受调用方传入的格式串占位符之外的参数，
 * 避免"格式串与实参不匹配"这类只有部分平台会崩的错误（本项目已在
 * run_host_tests.ps1 里被同类问题咬过一次）。需要带数值的原因请在调用点
 * 自己 snprintf。 */
static void set_err(Result& r, const char* fmt, const char* a = nullptr) {
  if (a) snprintf(r.error, sizeof(r.error), fmt, a);
  else   snprintf(r.error, sizeof(r.error), "%s", fmt);
  utf8_trim_incomplete_tail(r.error);
}

bool validate(const char* content, const char* system_type, Result& out) {
  return validate_mode(content, system_type, 1u, out);
}

bool validate_mode(const char* content, const char* system_type,
                   uint8_t ai_perm_mode, Result& out) {
  /* 🔴 v0.10.47：**不能写 `out = Result();`**。
   *    那会先构造一个 `Result` **临时对象**再赋值 —— 而 `Result` 现在约 8.4 KB
   *    （json 缓冲 2048→8192）⇒ 每调一次就在栈上凭空多出 8.4 KB，
   *    于是"把缓冲放大"这个改动会以**爆栈**的形式失败，且症状与校验器无关。
   *    改成逐字段复位：只有 12 字节，且语义完全一样。 */
  out.kind = Kind::INVALID;
  out.ok = false;
  out.attempt = 0;
  out.repaired = false;
  out.error[0] = 0;
  out.json[0] = 0;
  out.limits_max_elapsed_ms = 0;
  out.limits_max_ticks = 0;
  out.limits_declared = false;

  if (!content || !content[0]) {
    set_err(out, "AI 回复为空（网络失败或服务端返回空内容）");
    return false;
  }

  // 先定位 JSON 段并解析，再剥掉包裹层，然后把**剥完之后的载荷**重新序列化
  // 回 buf。这一步是必须的，且是实测发现的：
  //
  //   `{"payload":{"format":"cpet-dsl","code":[...]}}`
  //
  // 只剥视图（obj 指向内层）而把 buf 原样交给编译器，就会出现"类型检查看的是
  // 内层、编译器看的是外层"的分裂 —— 编译器报 `code 缺失`，而同一份结论里
  // format/code 明明都通过了。用户看到的是"AI 生成的程序格式没问题但装不上"。
  //
  // 重新序列化保证了**被检查的东西和被安装的东西是同一个**。顺带把包裹层
  // 规范化掉，装载层从此不必认识包裹层。
  //
  // 🔴 v0.10.47：**直接用调用方的 `out.json` 当缓冲**，不再在栈上开副本。
  //
  // 原来这里有 `char located[sizeof(out.json)]` 与下面那块
  // `char buf[sizeof(out.json)]` —— 两块**栈上**副本。容量从 2048 提到 8192
  // 之后它们就是两块 8 KB 栈对象；而 `validate()` 会被 `app_main` 那条链
  // 调到（`cpet_app_begin` → `ai_selftest_run` → 校验钩子），那条任务栈
  // 只有几 KB ⇒ **必然爆栈**，症状是"调用方莫名重启"，与"校验器"看不出关系。
  //
  // 这与本文件里 `IoRuleEngine probe` / `SandboxVM::Program probe` 改成
  // `static` 是同一个坑的**第三次**。
  //
  // 用调用方的缓冲有个前提：`obj` 不能指向它。ArduinoJson 的动态文档会把
  // 字符串**复制**进自己的池子，所以后面把 `obj` 序列化回 `out.json` 是安全的。
  if (!extract_json_object(content, out.json, sizeof(out.json))) {
    /* 🔴 "太长"与"没写 JSON"**必须分开报** —— 处置完全不同：
     *   · 太长 ⇒ 让模型精简 / 拆成多个程序（它能改）；
     *   · 没写 ⇒ 提示格式（它跑偏了）。
     * 原来两者共用一句"找不到完整的 JSON 对象"，于是真模型为真实需求
     * 交出的 3222~4042 字节**合法**程序，被说成了"没写 JSON"。 */
    const size_t clen = strlen(content);
    if (clen >= sizeof(out.json)) {
      /* ⚠️ `set_err` 只接受一个字符串参数（见它的注释：故意的）。
       * 这里要带两个数字，所以在调用点自己 snprintf。 */
      snprintf(out.error, sizeof(out.error),
               "程序太长：%lu 字节，上限 %lu（请精简，或拆成多个小程序）",
               (unsigned long)clen, (unsigned long)(sizeof(out.json) - 1));
      utf8_trim_incomplete_tail(out.error);
    } else {
      set_err(out, "回复里找不到完整的 JSON 对象（模型可能返回了纯文本或说明）");
    }
    return false;
  }

  JsonDocument doc;
  DeserializationError e = deserializeJson(doc, out.json);
  if (e) {
    /* 把 ArduinoJson 的原因带上：这是给模型纠偏用的最有信息量的一句话。 */
    set_err(out, "JSON 解析失败: %s", e.c_str());
    return false;
  }
  if (!doc.is<JsonObjectConst>()) {
    set_err(out, "顶层不是 JSON 对象");
    return false;
  }

  JsonObjectConst obj = unwrap(doc);

  /* MIG(ML-0286)：程序**自己声明**的运行配额（元数据，不进字节码）。
   *
   * 位置：载荷顶层 `limits.{max_elapsed_ms,max_ticks}`。
   * 为什么放顶层而不是 `code` 里：它是**程序的元数据**，不是指令；
   * 而且放顶层就不必动 `SandboxVM::Program` / blob 格式（老文件仍可读）。
   *
   * 🔴 `limits_declared` 用来区分"**声明了 0**（该维度不限制）"与"**没声明**"。
   *    若只看 0，用户/模型显式写的"不限制"会被当成"没写"而落回默认值 ——
   *    与 v0.8.20 按应用配额里踩过的是同一个坑（那次是 manifest 侧）。
   *    非法值（非整数）**不报错**，只是当作没声明 —— 配额是增强信息，
   *    不该因为它写错就让一个本来能跑的程序装不上。 */
  {
    JsonObjectConst lim = obj["limits"].as<JsonObjectConst>();
    if (!lim.isNull()) {
      if (lim["max_elapsed_ms"].is<int>()) {
        const int32_t v = lim["max_elapsed_ms"].as<int32_t>();
        out.limits_max_elapsed_ms = (v < 0) ? 0u : (uint32_t)v;
        out.limits_declared = true;
      }
      if (lim["max_ticks"].is<int>()) {
        const int32_t v = lim["max_ticks"].as<int32_t>();
        out.limits_max_ticks = (v < 0) ? 0u : (uint32_t)v;
        out.limits_declared = true;
      }
    }
  }

  /* 把剥完包裹层的载荷重新序列化（见上）。容量不足时失败关闭 —— 宁可报
   * "载荷过大"，也不能把截断的 JSON 送去编译。
   *
   * v0.10.47：同样**直接写进 `out.json`**，不留栈副本（理由见上面那段的记账）。
   * `obj` 指向的是 `doc` 自己的池子，不是 `out.json`，所以覆盖它是安全的。 */
  {
    size_t n = serializeJson(obj, out.json, sizeof(out.json));
    if (n == 0 || n >= sizeof(out.json)) {
      snprintf(out.error, sizeof(out.error),
               "载荷过大或序列化失败（%lu 字节，上限 %lu）",
               (unsigned long)n, (unsigned long)(sizeof(out.json) - 1));
      utf8_trim_incomplete_tail(out.error);
      return false;
    }
  }

  /* --- 一态：AI 明确声明超出能力范围 ---
   * 这是提示词里约定的**合法终态**：不是故障，不应记为失败，也**不该重试**
   * （重试只会让模型再拒绝一次，白烧一次网络往返）。 */
  if (obj["unsupported"].is<bool>() && obj["unsupported"].as<bool>()) {
    out.kind = Kind::UNSUPPORTED;
    out.ok = true;
    const char* why = obj["reason"] | (const char*)nullptr;
    if (!why) why = obj["error"] | (const char*)nullptr;
    if (why && why[0]) {
      cpet_utf8_safe_copy(out.error, sizeof(out.error), why);   /* 作为"原因"向上报告 */
    }
    return true;
  }

  const bool want_rule = (system_type && strcmp(system_type, "rule") == 0);
  const char* schema_version = obj["schema_version"] | "";
  const char* fmt = obj["format"] | "";

  /* --- 二态：规则 JSON ---
   * 判据用 schema_version 而非"system_type 说是 rule"：模型完全可能在被要求
   * 输出规则时回一段 DSL，反之亦然。用产出物**自身的类型标记**判定，
   * 才能给出"你回错了类型"这种可纠正的结论。 */
  if (schema_version[0] ||
      (!fmt[0] && want_rule && !obj["code"].is<JsonArrayConst>())) {
    if (strcmp(schema_version, CPET_RULE_SCHEMA_VERSION) != 0) {
      set_err(out, "规则 schema_version 必须是期望值（收到 \"%s\"）",
              schema_version[0] ? schema_version : "(空)");
      return false;
    }
    if (!obj["rules"].is<JsonArrayConst>()) {
      set_err(out, "规则缺少 rules 数组");
      return false;
    }
    if (obj["rules"].as<JsonArrayConst>().size() == 0) {
      set_err(out, "rules 数组为空（至少要有一条规则）");
      return false;
    }
    /* 真源校验：交给规则引擎自己装载一遍。这里用一个**独立的实例**，
     * 不碰全局 io_engine，避免"校验把线上规则覆盖掉"这种副作用。
     *
     * 🔴 v0.9.1 修：这一行原来是 `IoRuleEngine probe(probe_hal);` —— 一个
     *    **约 67 KB 的栈对象**（`RuleSet` 里 64 条规则 + 256 个动作）。
     *    默认任务栈只有几 KB ⇒ 走到这条分支就会**爆栈**，而且症状是
     *    "调用方莫名其妙崩溃/重启"，与"校验规则"这件事看不出任何关系。
     *    同文件下面 `SandboxVM::Program probe` 早就因为同一个理由改成了
     *    `static`（注释就在 L316），**这里漏了** —— 属于本项目记过的
     *    "同类修复只改了一处"的形状。
     *
     * ⚠️ 同时加 `EXT_RAM_BSS_ATTR`：它 67 KB 落在静态 DRAM 里，
     *    而 S3 的 dram0 本来就溢出（见 io_engine.cpp 的完整说明）。
     *    `probe_hal` 跟着一起搬，两者配对使用。 */
    char err[128] = {0};
    static EXT_RAM_BSS_ATTR NullHal probe_hal;
    static EXT_RAM_BSS_ATTR IoRuleEngine probe(probe_hal);
    if (!probe.load(out.json, strlen(out.json), err, sizeof(err))) {
      set_err(out, "规则引擎拒绝: %s", err);
      return false;
    }
    /* v0.10.47：不再有 `buf` 副本 —— 校验用的就是 `out.json` 本身，
     * 于是"被检查的"与"被安装的"天然是同一份，连拷贝都省了。 */
    out.kind = Kind::RULE;
    out.ok = true;
    return true;
  }

  /* --- 三态：DSL 程序 ---
   * ⚠️ kind 只在**全部校验通过之后**才写。这一点是有测试守住的行为：
   * 早先的写法在进入分支时就写 kind，于是"被编译器拒绝的程序"仍然带着
   * kind=dsl 返回 —— 调用方只要看 kind 就会把一份非法程序当成合法产物。 */
  if (strcmp(fmt, "cpet-dsl") != 0) {
    /* 🔴 v0.10.47：**"被截断"与"格式不对"必须分开报**。
     *
     * `extract_json_object` 的做法是"逐个 `{` 试着解析，取第一个能解析的对象"。
     * 于是当**外层对象被截断**时（模型输出超长被切断），它会退而取到
     * **内层的碎片** —— 例如 `{"op":"loadc","n":1}` —— 然后一路走到这里。
     * 报出来的就是"缺少 format 标记（收到 （空））"。
     *
     * 实测（自己出的"播放视频"需求）：模型给了 **20,864 字节**、
     * 在 char 20863 处 `Unterminated string` 被截断，而固件说"缺少 format"。
     * 看的人会去改格式，而真正要做的是**让模型精简输出**。
     *
     * ⇒ 内容里明明出现过 `cpet-dsl`，却取不到带 format 的对象
     *    ⇒ 那只能是"不完整"，不是"写错了格式"。 */
    if (strstr(content, "cpet-dsl") != nullptr) {
      snprintf(out.error, sizeof(out.error),
               "JSON 不完整：内容里有 cpet-dsl 标记，但取不到完整的对象"
               "（多半是输出被截断 —— 请精简程序，或拆成多个小程序）");
      utf8_trim_incomplete_tail(out.error);
    } else {
      set_err(out, "缺少 format:\"cpet-dsl\" 标记（收到 \"%s\"）", fmt[0] ? fmt : "(空)");
    }
    return false;
  }
  if (!obj["code"].is<JsonArrayConst>()) {
    set_err(out, "DSL 缺少 code 数组");
    return false;
  }
  if (obj["code"].as<JsonArrayConst>().size() == 0) {
    set_err(out, "code 数组为空");
    return false;
  }
  /* 真源校验：走真正的编译器。Program 必须是 static —— sizeof ≈ 9,408 B，
   * 远超任务栈（同 program_store.cpp / cpet_app_glue.cpp 的同类修复）。 */
  {
    static CPET_EXT_BSS SandboxVM::Program probe;
    char err[160] = {0};
    if (!sandbox_vm.compile_mode(out.json, strlen(out.json), probe, ai_perm_mode, err, sizeof(err))) {
      set_err(out, "沙盒编译器拒绝: %s", err);
      return false;
    }

    /* 🔴 v0.10.50：**常驻程序不许声明"永不停止"**（limits 两个上限都显式写 0）。
     *
     * 为什么必须在这里拒绝，而不是靠提示词劝：
     *   实测（真模型连跑三个复杂需求）三次全部写 `{"max_elapsed_ms":0,"max_ticks":0}`。
     *   提示词加了"必须给真实上限"之后：**第一次给了 10 小时（对），第二次又退回 0/0**。
     *   ⇒ 劝告只是提高概率，**不是约束**。而 0/0 在语义上合法，
     *     所以运行期不会有任何报错 —— 只会在真机上表现为"这个程序赖着不走"，
     *     用户没有出口、只能重启设备。
     *
     * 判据要**窄**，否则会误伤：
     *   · 必须**两个字段都显式写了 0**（只写一个 0、另一个用默认值 = 另一个维度仍有限制，
     *     程序其实会停，不算"永不停止"）；
     *   · 必须**真的有循环**（有回跳）。一次性程序写 0/0 无所谓 —— 它自己会走到 halt。
     *
     * 报错必须**能照着改**：给出两个具体的替代写法。 */
    {
      JsonObjectConst lim = obj["limits"].as<JsonObjectConst>();
      const bool both_zero_explicit =
          !lim.isNull() &&
          lim["max_elapsed_ms"].is<int>() &&
          lim["max_ticks"].is<int>() &&
          lim["max_elapsed_ms"].as<int32_t>() == 0 &&
          lim["max_ticks"].as<int32_t>() == 0;
      if (both_zero_explicit) {
        bool loops = false;
        for (int i = 0; i < probe.code_len; ++i) {
          const SandboxVM::Op o = (SandboxVM::Op)probe.code[i].op;
          if (o != SandboxVM::OP_JMP && o != SandboxVM::OP_JZ && o != SandboxVM::OP_JNZ) continue;
          if (i + (int)probe.code[i].b <= i) { loops = true; break; }   /* 回跳 */
        }
        if (loops) {
          /* ⚠️ **必须装进 160 字节**（`Result::error` 的容量）。
           * 我第一版写得又长又详细（"用户没法让它退出"+两个示例），
           * 结果被截断在 `{"max_elapsed_` —— 断言当场把它抓出来。
           * 报错被截断比报错短更糟：它看起来像"说了一半就断了"。
           * ⇒ 只留最要紧的三段：为什么、不行、怎么办（给一个能照抄的例子）。 */
          set_err(out,
                  "循环程序不能把两个上限都写 0（= 永不停止）。"
                  "请给真实上限，如 {\"max_ticks\":2000}");
          return false;
        }
      }
    }

    out.kind = Kind::DSL;
    out.ok = true;
    return true;
  }
}

/* ============================================================================
 * 纠偏提示
 * ========================================================================== */
void build_repair_hint(const Result& prev, char* out, size_t cap) {
  if (!out || cap == 0) return;
  out[0] = 0;
  if (prev.ok) return;

  /* 提示词必须**短且具体**：长提示词会挤掉模型对原始需求的注意力。
   * 只给：上一版错在哪 + 本次要求。 */
  snprintf(out, cap,
           "\n(上次输出不合法：%s。请不要重复这个错误，重新输出一份**完整合法**的 JSON；"
           "只输出 JSON，不要解释文字。)",
           prev.error[0] ? prev.error : "格式不合法");
  utf8_trim_incomplete_tail(out);
}

void append_repair_hint(const Result& prev, char* msg, size_t cap) {
  if (!msg || cap == 0 || prev.ok) return;
  char hint[256];
  build_repair_hint(prev, hint, sizeof(hint));
  if (!hint[0]) return;
  size_t used = strlen(msg);
  if (used + 1 >= cap) return;
  snprintf(msg + used, cap - used, "%s", hint);
  utf8_trim_incomplete_tail(msg);
}

}  /* namespace build_payload */
