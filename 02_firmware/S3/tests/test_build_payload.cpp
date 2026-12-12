/**
 * @file test_build_payload.cpp
 * @brief build_payload 宿主机单元测试 —— **AI 产出物进入沙盒的唯一入口**。
 *
 * 为什么这个套件重要：设备侧"AI 自编程"的可靠性上限不在沙盒（沙盒是结构保证的），
 * 而在**一次网络往返的返回值**上。这一段原来没有任何独立测试，于是三个失败模式
 * 都只能靠真机 + 真 API key 才能发现：
 *   · `{"unsupported":true}` 被当成"坏程序" ⇒ 用户无法区分"AI 拒绝"与"网络断"
 *   · 程序被拒时模型收不到原因 ⇒ 下一轮同样地错第二次
 *   · 模型前后带散文/双对象 ⇒ 提取切错 ⇒ 本该成功的程序被判失败
 *
 * 全部用例都是**确定性纯逻辑**，不需要网络、不需要硬件、不需要 API key。
 *
 * 素材放在 tests/data/ai_payloads/：那些文件是"模型真实可能吐出来的东西"的样本，
 * 而不是理想化输入。带 asset 的用例在素材缺失时**明示跳过**（规则六），
 * 不静默消失。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#endif
#include "build_payload.h"

using namespace build_payload;

static int g_pass = 0, g_fail = 0, g_skip = 0;

static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}
static void skip(const char* what) { ++g_skip; printf("  SKIP %s\n", what); }

/* ---------------- 素材目录（从自身位置推导，不依赖 CWD） ---------------- */
static bool file_exists(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  return f.good();
}

static std::string pick_dir(int argc, char** argv) {
  if (argc > 1 && argv[1] && argv[1][0]) return argv[1];
#ifdef _WIN32
  char exe[MAX_PATH] = {0};
  if (GetModuleFileNameA(NULL, exe, MAX_PATH) > 0) {
    std::string p(exe);
    size_t cut = p.find_last_of("\\/");
    if (cut != std::string::npos) {
      std::string build = p.substr(0, cut);
      size_t cut2 = build.find_last_of("\\/");
      if (cut2 != std::string::npos) {
        std::string cand = build.substr(0, cut2) + "\\tests\\data\\ai_payloads";
        if (file_exists(cand + "\\dsl_ok.json")) return cand;
      }
    }
  }
#endif
  return "tests/data/ai_payloads";
}

static std::string read_file(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f.good()) return std::string();
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

/* ============================================================================
 * 1. JSON 提取：这是最容易出错、也最少被检查的一段
 * ========================================================================== */
static void test_extract() {
  printf("\n[1] JSON 提取（花括号配对 / 字符串字面量 / 散文包裹）\n");
  char buf[2048];

  check(extract_json_object("{\"a\":1}", buf, sizeof(buf)) && strcmp(buf, "{\"a\":1}") == 0,
        "裸对象");

  /* 前后有散文 */
  check(extract_json_object("好的，这是程序：{\"a\":1} 完毕", buf, sizeof(buf)) &&
        strcmp(buf, "{\"a\":1}") == 0,
        "前后散文被剥掉");

  /* ⚠️ 关键回归：散文里含裸花括号，后面才是真对象。
   * 旧实现（第一个 { 到最后一个 }）在这里会切出 "} 下面是真正的 {\"a\":1}" 这类
   * 非法片段 ⇒ 本该成功的程序被判失败。 */
  check(extract_json_object("说明 {不是对象} 真正的：{\"a\":1}", buf, sizeof(buf)) &&
        strcmp(buf, "{\"a\":1}") == 0,
        "散文里的花括号不参与配对（旧实现会切错）");

  /* 字符串字面量里的花括号与转义 */
  check(extract_json_object("{\"s\":\"a{b}c\",\"n\":{\"m\":1}}", buf, sizeof(buf)) &&
        strcmp(buf, "{\"s\":\"a{b}c\",\"n\":{\"m\":1}}") == 0,
        "字符串里的花括号不算深度");

  /* 转义引号不能让解析提前收尾 */
  check(extract_json_object("{\"s\":\"say \\\"hi\\\" {x}\"}", buf, sizeof(buf)) &&
        strstr(buf, "say") != nullptr,
        "转义引号被正确处理");

  /* 两个对象：取第一个，且必须完整 */
  check(extract_json_object("{\"a\":1}{\"b\":2}", buf, sizeof(buf)) &&
        strcmp(buf, "{\"a\":1}") == 0,
        "两个对象取第一个（旧实现会切出非法的大对象）");

  /* 括号不配对 -> 失败关闭 */
  check(!extract_json_object("{\"a\":1", buf, sizeof(buf)), "缺右括号 -> 拒绝");
  check(!extract_json_object("没有 JSON 的纯文本", buf, sizeof(buf)), "无对象 -> 拒绝");
  check(!extract_json_object("", buf, sizeof(buf)), "空串 -> 拒绝");
  check(!extract_json_object(nullptr, buf, sizeof(buf)), "空指针 -> 拒绝");

  /* 容量不足必须失败，**不得截断**（截断会造出一个看起来合法的半截程序） */
  char tiny[8];
  check(!extract_json_object("{\"aaaa\":\"bbbbbbbb\"}", tiny, sizeof(tiny)),
        "容量不足 -> 失败而不是截断");
}

/* ============================================================================
 * 2. 三态判定
 * ========================================================================== */
static void test_kinds() {
  printf("\n[2] 三态判定（unsupported / rule / dsl）\n");
  Result r;

  /* --- unsupported：合法终态，不是故障 --- */
  check(validate("{\"unsupported\":true}", "dsl", r), "unsupported 被受理（不是失败）");
  check(r.kind == Kind::UNSUPPORTED, "kind = unsupported");
  check(r.ok, "unsupported 不算失败");

  /* 带原因 */
  check(validate("{\"unsupported\":true,\"reason\":\"没有摄像头\"}", "dsl", r) &&
        r.kind == Kind::UNSUPPORTED && strstr(r.error, "摄像头") != nullptr,
        "unsupported 的原因被带出来给用户看");

  /* --- rule --- */
  const char* rule_ok =
      "{\"schema_version\":\"1.0.0\",\"name\":\"x\",\"rules\":[{\"id\":\"r1\","
      "\"when\":{\"type\":\"key_press\",\"key\":\"KEY1\",\"mode\":\"single\"},"
      "\"then\":[{\"do\":\"led_flash\",\"color\":[255,0,0],\"count\":3,\"period_ms\":150}]}]}";
  check(validate(rule_ok, "rule", r), "合法规则被受理");
  check(r.kind == Kind::RULE, "kind = rule");
  check(r.json[0] == '{', "规范化输出是 JSON 文本");

  /* --- DSL --- */
  const char* dsl_ok =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"c\",\"inputs\":{\"x\":4},"
      "\"code\":[{\"op\":\"load\",\"k\":\"x\"},{\"op\":\"out\"}]}";
  check(validate(dsl_ok, "dsl", r), "合法 DSL 被受理");
  check(r.kind == Kind::DSL, "kind = dsl");

  /* --- 类型由产出物自身标记判定，而不是由请求类型判定 ---
   * 模型被要求出规则却回了 DSL：必须给出"类型不对"的结论，而不是含糊的解析失败。 */
  check(validate(dsl_ok, "rule", r) && r.kind == Kind::DSL,
        "请求 rule 但回了 dsl -> 按产出物自身类型判定");
  check(validate(rule_ok, "dsl", r) && r.kind == Kind::RULE,
        "请求 dsl 但回了 rule -> 按产出物自身类型判定");
}

/* ============================================================================
 * 3. 拒绝必须带**可纠正的原因**（这是纠偏重试的全部价值所在）
 * ========================================================================== */
static void test_errors_are_actionable() {
  printf("\n[3] 拒绝原因必须可纠正\n");
  Result r;

  check(!validate("", "dsl", r) && strstr(r.error, "空") != nullptr, "空回复 -> 说明是空");
  check(!validate("抱歉我不能这么做", "dsl", r) && strstr(r.error, "JSON") != nullptr,
        "纯文本 -> 指出没有 JSON");
  check(!validate("{\"format\":\"cpet-dsl\"}", "dsl", r) && strstr(r.error, "code") != nullptr,
        "缺 code -> 指出缺 code");
  check(!validate("{\"format\":\"cpet-dsl\",\"code\":[]}", "dsl", r) && strstr(r.error, "空") != nullptr,
        "空 code -> 指出空");
  check(!validate("{\"format\":\"wrong\",\"code\":[{\"op\":\"out\"}]}", "dsl", r) &&
        strstr(r.error, "cpet-dsl") != nullptr,
        "format 写错 -> 指出正确值");
  /* 🔴 v0.10.47：**"被截断"不许报成"格式不对"**。
   *
   * `extract_json_object` 是"逐个 `{` 试解析、取第一个能解析的对象"。
   * 外层对象被截断时，它会退而取到**内层碎片**（比如 `{"op":"loadc","n":1}`），
   * 于是走到 format 检查，报"缺少 format（收到 （空））" ——
   * 而真正要做的是让模型**精简输出**。
   * 实测（"播放视频"需求）：模型给了 20,864 字节、在 char 20863 处
   * `Unterminated string` 被切断，固件却说"缺少 format"。 */
  {
    /* 外层 `{` 之后是一串**能各自单独解析**的指令碎片，整体不闭合 */
    const char* truncated =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"big\",\"code\":["
        "{\"op\":\"loadc\",\"n\":1},{\"op\":\"loadc\",\"n\":1},{\"op\":\"loadc\",\"n\":1}";
    const bool ok = validate(truncated, "dsl", r);
    check(!ok, "截断的 JSON 被拒");
    check(strstr(r.error, "不完整") != nullptr,
          "**截断 -> 说\\\"不完整/被截断\\\"，不说\\\"缺少 format\\\"**");
    printf("       [info] 截断时的报错：%s\n", r.error);
  }
  /* 🔴 v0.10.50：**循环 + limits 两个上限都写 0 ⇒ 拒绝**。
   * 提示词劝了但模型第二次就退回 0/0，所以必须变成编译期约束。 */
  {
    /* 有回跳（loop 在前、jmp 在后）+ 0/0 ⇒ 必须拒 */
    const char* loop_zero =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\","
        "\"limits\":{\"max_elapsed_ms\":0,\"max_ticks\":0},\"code\":["
        "{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"wait\",\"ms\":16},"
        "{\"op\":\"jmp\",\"target\":\"L\"}]}";
    check(!validate(loop_zero, "dsl", r), "循环 + limits 0/0 -> 被拒");
    check(strstr(r.error, "永不停止") != nullptr, "**说清楚为什么**（永不停止）");
    check(strstr(r.error, "max_ticks") != nullptr,
          "**给出可照抄的替代写法**（不是只说'给个上限'）");
    /* 🔴 报错**不许被截断**：`Result::error` 只有 160 字节，
     * 而我第一版这段写得又长又详细，被切成 `{"max_elapsed_` ——
     * 截断比短更糟，它看起来像"说到一半断了"。 */
    printf("       [info] 0/0 被拒时的报错（%zu 字节）：%s\n", strlen(r.error), r.error);
    check(strlen(r.error) > 0 && strlen(r.error) < 160,
          "**报错没被截断**（< 160，下游纠偏提示能拿到完整句子）");

    /* 同一个循环 + 给了真实上限 ⇒ 必须过 */
    const char* loop_ok =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\","
        "\"limits\":{\"max_elapsed_ms\":600000,\"max_ticks\":0},\"code\":["
        "{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"wait\",\"ms\":16},"
        "{\"op\":\"jmp\",\"target\":\"L\"}]}";
    check(validate(loop_ok, "dsl", r), "循环 + 真实上限 -> 通过");

    /* 只写一个 0、另一个不写 ⇒ 另一个维度仍用**默认**（有限）⇒ 必须过。
     * 这条防的是"判据写宽了把正常程序拒掉"。 */
    const char* loop_half =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\","
        "\"limits\":{\"max_ticks\":0},\"code\":["
        "{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"wait\",\"ms\":16},"
        "{\"op\":\"jmp\",\"target\":\"L\"}]}";
    check(validate(loop_half, "dsl", r),
          "**只写一个 0 -> 通过**（另一维度仍是默认上限，程序会停）");

    /* 一次性程序写 0/0 ⇒ 必须过（它自己会 halt，不存在"赖着不走"） */
    const char* once_zero =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\","
        "\"limits\":{\"max_elapsed_ms\":0,\"max_ticks\":0},\"code\":["
        "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"},{\"op\":\"halt\"}]}";
    check(validate(once_zero, "dsl", r),
          "**没有循环时 0/0 -> 通过**（判据必须窄，别误伤）");
  }


  {
    const char* wrong = "{\"format\":\"wrong\",\"code\":[{\"op\":\"out\"}]}";
    check(!validate(wrong, "dsl", r) && strstr(r.error, "不完整") == nullptr,
          "**没有 cpet-dsl 标记时不许说\\\"不完整\\\"**（别把两类混成一句）");
  }
  check(!validate("{\"format\":\"cpet-dsl\",\"code\":[{\"op\":\"nonsense\"}]}", "dsl", r) &&
        strstr(r.error, "编译器") != nullptr,
        "未知指令 -> 指出编译器拒绝");
  check(!validate("{\"format\":\"cpet-dsl\",\"code\":[{\"op\":\"jmp\",\"target\":\"nope\"}]}", "dsl", r) &&
        strstr(r.error, "nope") != nullptr,
        "未知标签 -> 把标签名带回来（最有用的纠偏信息）");
  check(!validate("{\"schema_version\":\"2.0.0\",\"rules\":[]}", "rule", r) &&
        strstr(r.error, "schema_version") != nullptr,
        "schema_version 不对 -> 指出正确字段");
  check(!validate("{\"schema_version\":\"1.0.0\"}", "rule", r) &&
        strstr(r.error, "rules") != nullptr,
        "缺 rules -> 指出缺 rules");
  check(!validate("{\"schema_version\":\"1.0.0\",\"rules\":[{\"id\":\"x\","
                  "\"when\":{\"type\":\"key_press\",\"key\":\"KEY1\"},"
                  "\"then\":[{\"do\":\"evil\"}]}]}", "rule", r) &&
        strstr(r.error, "规则引擎") != nullptr,
        "越权动作 -> 规则引擎的拒绝理由被转达");

  /* 每条 error 都必须非空：空的 error 会让纠偏提示变成"上次输出不合法："，
   * 等于让模型重掷骰子。 */
  const char* bads[] = {"", "hello", "{}", "[]", "{\"format\":\"cpet-dsl\"}",
                        "{\"schema_version\":\"1.0.0\"}", "{\"a\":"};
  bool all_have_reason = true;
  for (size_t i = 0; i < sizeof(bads) / sizeof(bads[0]); ++i) {
    Result rr;
    if (!validate(bads[i], "dsl", rr) && rr.error[0] == 0) all_have_reason = false;
  }
  check(all_have_reason, "所有拒绝路径都给出非空原因");
}

/* ============================================================================
 * 4. 包裹层（对齐 Python _unwrap）
 * ========================================================================== */
static void test_unwrap() {
  printf("\n[4] 包裹层剥除（对齐 Python text._unwrap）\n");
  Result r;
  const char* wrapped_dsl =
      "{\"payload\":{\"format\":\"cpet-dsl\",\"code\":[{\"op\":\"out\"}]}}";
  {
    bool got = validate(wrapped_dsl, "dsl", r);
    check(got && r.kind == Kind::DSL, "{\"payload\":{...}} 被剥开");
  }

  const char* wrapped_rule =
      "{\"data\":{\"schema_version\":\"1.0.0\",\"rules\":[{\"id\":\"r\","
      "\"when\":{\"type\":\"key_press\",\"key\":\"KEY1\"},"
      "\"then\":[{\"do\":\"beep\",\"freq_hz\":880,\"duration_ms\":100}]}]}}";
  check(validate(wrapped_rule, "rule", r) && r.kind == Kind::RULE,
        "{\"data\":{...}} 被剥开");

  /* 包装层里是 unsupported 也算 */
  check(validate("{\"result\":{\"unsupported\":true}}", "dsl", r) && r.kind == Kind::UNSUPPORTED,
        "包裹层里的 unsupported 同样被识别");

  /* 不认识的包裹层不能瞎剥：应给出"缺 format"这种可纠正的原因，而不是崩溃 */
  check(!validate("{\"payload\":{\"foo\":1}}", "dsl", r) && r.error[0] != 0,
        "无法识别的包裹层 -> 明确拒绝");
}

/* ============================================================================
 * 5. 纠偏提示
 * ========================================================================== */
static void test_repair_hint() {
  printf("\n[5] 纠偏提示\n");
  Result r;
  validate("{\"format\":\"cpet-dsl\"}", "dsl", r);   /* 必然失败，带原因 */
  check(!r.ok, "（前提）构造一个失败结论");

  char hint[256] = {0};
  build_repair_hint(r, hint, sizeof(hint));
  check(hint[0] != 0, "失败结论能产出非空提示");
  check(strstr(hint, r.error) != nullptr, "提示里包含具体原因（不是空泛的'重试'）");
  check(strstr(hint, "JSON") != nullptr, "提示里重申只输出 JSON");

  /* 成功的结论不该产生提示 */
  Result ok;
  validate("{\"format\":\"cpet-dsl\",\"code\":[{\"op\":\"out\"}]}", "dsl", ok);
  char h2[256] = {0};
  build_repair_hint(ok, h2, sizeof(h2));
  check(h2[0] == 0, "成功结论不产生提示（不打扰模型）");

  /* 追加到消息尾部：原文必须保留 */
  char msg[512] = "给我做个陀螺仪鼠标";
  append_repair_hint(r, msg, sizeof(msg));
  check(strncmp(msg, "给我做个陀螺仪鼠标", strlen("给我做个陀螺仪鼠标")) == 0,
        "追加提示不改动原始需求");
  check(strlen(msg) > strlen("给我做个陀螺仪鼠标"), "确实追加了内容");

  /* 容量不足时不越界、不破坏原串 */
  char tight[32] = "abc";
  append_repair_hint(r, tight, sizeof(tight));
  check(strncmp(tight, "abc", 3) == 0, "目标缓冲过小时原串不被破坏");

  /* 提示必须短：长提示会挤掉模型对原始需求的注意力 */
  check(strlen(hint) < 200, "提示足够短（<200 字节）");
}

/* ============================================================================
 * 6. 素材文件（模型真实输出的样本）
 * ========================================================================== */
static void test_assets(const std::string& dir) {
  printf("\n[6] 真实回复样本素材\n");
  struct Case { const char* file; const char* type; Kind want; bool ok; };
  const Case cases[] = {
    { "dsl_ok.json",            "dsl",  Kind::DSL,         true  },
    { "rule_ok.json",           "rule", Kind::RULE,        true  },
    { "unsupported.json",       "dsl",  Kind::UNSUPPORTED, true  },
    { "dsl_wrapped_prose.txt",  "dsl",  Kind::DSL,         true  },
    { "dsl_bad_opcode.json",    "dsl",  Kind::INVALID,     false },
    { "rule_bad_action.json",   "rule", Kind::INVALID,     false },
  };

  bool any = false;
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    std::string p = dir + "/" + cases[i].file;
    if (!file_exists(p)) continue;
    any = true;
    std::string body = read_file(p);
    Result r;
    bool got = validate(body.c_str(), cases[i].type, r);
    bool kind_ok = (r.kind == cases[i].want);
    if (cases[i].ok) {
      check(got && kind_ok, cases[i].file);
    } else {
      check(!got && kind_ok && r.error[0] != 0, cases[i].file);
    }
  }
  if (!any) skip("素材目录为空（tests/data/ai_payloads）");
}

/* ============================================================================
 * 7. 提示词 ⇄ 沙盒 契约核对
 *
 * 这是本套件里**唯一直接检查提示词字面内容**的一组，理由是提示词犯过的两类错
 * 都编译得过、都跑得起来：
 *   · 说了不存在的能力：BT 提示词的陀螺仪范例是 `... wait 15; jmp 循环`，
 *     而 WAIT 并不消耗时间 ⇒ 预算耗尽 ⇒ 被判故障 + 回滚 + 拉黑。
 *   · 有的能力没说：`download` / `mem_wr` / `mem_rd` 早已实现且有测试，
 *     提示词全文却没有它们 ⇒ 用户要"自己下首歌"只会得到 unsupported。
 *
 * 两类错都只能靠"把提示词里的名字拿来跟沙盒真值比对"发现，所以做成用例。
 * ========================================================================== */
#include "ai_prompts.h"

/* 从提示词里抽出一段"斜杠分隔的指令名清单"。
 * 例如 "load(k)/loadc(n)/dup/drop" -> load, loadc, dup, drop（去掉括号与参数）。 */
static void collect_op_names(const char* text, std::vector<std::string>& out) {
  if (!text) return;
  const std::string s(text);
  size_t i = 0;
  while (i < s.size()) {
    /* 一个候选名：从小写字母开始，后面是 [a-z_] */
    if (s[i] >= 'a' && s[i] <= 'z') {
      size_t j = i;
      while (j < s.size() && ((s[j] >= 'a' && s[j] <= 'z') || s[j] == '_')) ++j;
      std::string name = s.substr(i, j - i);
      /* 只收"名字后面紧跟 ( 或 / 或 结尾"的，避免把散文里的英文单词收进来 */
      bool followed = (j >= s.size()) || s[j] == '(' || s[j] == '/';
      if (followed) out.push_back(name);
      i = j;
    } else {
      ++i;
    }
  }
}

static void test_prompt_contract() {
  printf("\n[7] 提示词 ⇄ 沙盒 opcode 契约\n");
  using namespace ai_prompts;

  /* --- 7a. 提示词提到的指令名，沙盒必须认识 ---
   * 反向查表：把枚举里所有 opcode 的名字收成集合。 */
  std::vector<std::string> real;
  for (int op = 0; op <= (int)SandboxVM::OP_IO_LAST; ++op) {
    const char* n = SandboxVM::op_name((uint8_t)op);
    if (n && strcmp(n, "?") != 0) real.push_back(n);
  }
  check(real.size() >= 50, "沙盒 opcode 名表非空（>=50）");

  struct PromptCase { const char* label; const char* text; };
  const PromptCase prompts[] = {
    { "SYSTEM_DSL", SYSTEM_DSL },
    { "SYSTEM_BT",  SYSTEM_BT  },
    /* MIG(ML-0306)：**"chat" 以前根本没有自己的提示词**，
     * 于是对话请求收到的是 "生成 DSL 小程序，只输出 JSON" ——
     * 也就是说"宠物会聊天"这条能力从来没有真正配置过。
     * 这里把它纳入契约，让"提示词说谎/缺失"从只能靠人读变成可拦。 */
    { "SYSTEM_CHAT", SYSTEM_CHAT },
  };

  for (size_t c = 0; c < sizeof(prompts) / sizeof(prompts[0]); ++c) {
    std::vector<std::string> named;
    collect_op_names(prompts[c].text, named);

    /* 提示词里明确作为**指令**出现的名字（白名单式列举的那些）。
     * 判定方式：看它是否出现在 sandbox_vm.cpp 的 `op_name` 表里 —— 认识的
     * 就要求它确实是合法指令；不认识的可能是散文词（"schema"/"format" 等），
     * 不在这里逐词误报，改由 7b 针对**斜杠清单段落**做严格检查。 */
    (void)named;

    /* 关键断言：**能力可达性**。
     *
     * ⚠️ 这里从"硬编码 3 个名字"改成了**按 opcode 编号段推导**。
     *    原来的写法是：
     *        const char* must_mention[] = { "download", "mem_wr", "mem_rd" };
     *    它只覆盖 3 个名字，于是**新增一个 IO 动词而忘了写进提示词时，
     *    这条测试不会红** —— 而"AI 不知道有个动词可用"正是本项目反复犯的错：
     *      · v0.8.8 规则模式 15 个传感器只放出 6 个
     *      · v0.8.9 规则模式一个 HID 动作都没有
     *      · v0.8.10 long/double 模式必然是死的
     *    四次都是"能力在、AI 不知道"。硬编码清单抓不住第五次。
     *
     *    新判据有**结构依据**：沙盒 opcode 表里 `0x50` 起、到最后一个 IO 动词
     *    （当前是 `OP_VIBRATE`）为止的那一段，就是"触达硬件/外设的动词"，
     *    其余是算术/栈/控制流/时间。
     *    凡是 IO 段的动词，提示词**必须**提到 —— 例外只有 `mem_wr`/`mem_rd`
     *    （应用私有变量读写，属程序内部状态而非设备动作），以及 `out`
     *    （输出到日志，属调试）。
     *
     *    🔴 **上界必须用符号，不能写字面量。** v0.8.25 加 `OP_VIBRATE = 0x62`
     *    时这一段还是 `op <= 0x61` ⇒ 新动词**不在扫描范围内**，
     *    而"提示词必须提到每个 IO 动词"这条断言**照样通过** ——
     *    也就是说：加动词的人以为有测试兜着，其实**兜不住**。
     *    这和第 6 号教训"永远为真的自检比没有更糟"是同一个形状：
     *    它给了一种"已覆盖"的错觉。
     *    现在上界改成 `OP_VIBRATE`，并在下面断言"上界之后没有漏掉的动词"，
     *    这样**再加** IO 动词时，要么它落在 `0x50..OP_VIBRATE` 内被覆盖，
     *    要么触发那条断言。
     *
     *    只对 DSL 断言：BT 是一条**专门**的蓝牙外设通道，不必面面俱到
     *    （硬把 download 塞进去反而稀释主题）。 */
    if (strcmp(prompts[c].label, "SYSTEM_DSL") == 0) {
      const char* kInternalOk[] = { "mem_wr", "mem_rd", "out" };
      std::vector<std::string> missing;
      int io_seen = 0;      /* IO 段里**被要求写进提示词**的动词数 */
      int io_total = 0;     /* IO 段里所有有名字的 opcode 数（含豁免项） */
      const int kIoFirst = 0x50;
      const int kIoLast  = (int)SandboxVM::OP_IO_LAST;   /* ★ 段的边界符号，不是字面量 */
      for (int op = kIoFirst; op <= kIoLast; ++op) {
        const char* n = SandboxVM::op_name((uint8_t)op);
        if (!n || strcmp(n, "?") == 0) continue;
        ++io_total;
        bool internal = false;
        for (size_t i = 0; i < sizeof(kInternalOk) / sizeof(kInternalOk[0]); ++i)
          if (strcmp(n, kInternalOk[i]) == 0) internal = true;
        if (internal) continue;
        ++io_seen;
        if (strstr(prompts[c].text, n) == nullptr) missing.push_back(n);
      }
      /* ⚠️ 判据自检：这一段本来写的是 `io_seen >= 18`，而 `io_seen` 是**跳过
       * 豁免项之后**的计数（18 - 3 = 15）⇒ 自检永远失败，看起来像"提示词缺东西"。
       * 自检必须对着**它自己数出来的那个量**设阈值，否则它就是一个恒假的断言
       * （比没有断言更糟：它会把人引向错误的结论）。 */
      check(io_total == 27, "IO opcode 段（0x50~OP_IO_LAST）恰好 27 个有名字的动词（含 cv_text/cv_val/cv_color）");
      check(io_seen >= 22, "扣除 3 个豁免项后仍有 >=22 个动词被要求写入提示词");
      printf("       [info] IO 段 %d 个，其中要求提及 %d 个\n", io_total, io_seen);

      /* ★ 扫描上界之后**不得还有具名的 IO 动词**。
       *   这条是"上界忘了跟着涨"的守门人：新动词若排在 OP_VIBRATE 之后，
       *   它就落在扫描范围外，但这条会红 —— 而不是静默漏掉。 */
      {
        std::vector<std::string> beyond;
        for (int op = kIoLast + 1; op <= kIoLast + 24; ++op) {
          const char* n = SandboxVM::op_name((uint8_t)op);
          if (n && strcmp(n, "?") != 0) beyond.push_back(n);
        }
        for (size_t i = 0; i < beyond.size() && i < 8; ++i)
          printf("      [diag] 落在 IO 扫描上界之后的动词: %s\n", beyond[i].c_str());
        check(beyond.empty(),
              "IO 扫描上界（OP_IO_LAST）之后没有漏掉的动词（加了新的就红）");
      }

      if (!missing.empty()) {
        for (size_t i = 0; i < missing.size() && i < 8; ++i)
          printf("      [diag] %s 未提到 IO 动词: %s\n", prompts[c].label, missing[i].c_str());
      }
      check(missing.empty(),
            "DSL 提示词提到**每一个** IO 动词（新增动词忘了写就会红）");
    }
  }

  /* --- 7b. 提示词里的斜杠清单，每一项都必须是真 opcode ---
   * 段落边界用**下一个中文冒号小标题**（"应用私有变量:"）而不是句号：
   * 实测该段以 "out。" 结尾，句号会粘在最后一项上，于是 "out。" 被当成
   * "沙盒不认识的指令" 报假红 —— 测试自身的解析错误冒充成了产品缺陷。 */
  {
    const std::string dsl(SYSTEM_DSL);
    const char* kBegin = "栈式虚拟机指令: ";
    const char* kEnd   = "应用私有变量:";
    size_t a = dsl.find(kBegin);
    size_t b = (a == std::string::npos) ? std::string::npos : dsl.find(kEnd, a);
    check(a != std::string::npos && b != std::string::npos, "能定位 DSL 的指令清单段落");
    if (a != std::string::npos && b != std::string::npos) {
      std::string seg = dsl.substr(a + strlen(kBegin), b - a - strlen(kBegin));
      std::vector<std::string> items;
      size_t start = 0;
      while (start <= seg.size()) {
        size_t slash = seg.find('/', start);
        std::string tok = seg.substr(start, (slash == std::string::npos ? seg.size() : slash) - start);
        /* 去掉括号参数与空白 */
        size_t par = tok.find('(');
        if (par != std::string::npos) tok = tok.substr(0, par);
        while (!tok.empty() && (tok[0] == ' ' || tok[0] == '\t')) tok.erase(0, 1);
        /* 去掉尾部空白**以及任何非 [a-z0-9_] 的收尾字符**（中文句号/全角标点等）。
         * 通用化而不是逐个列标点：实测该段以 "out。" 结尾，只去空白的话
         * "out。" 会被当成"沙盒不认识的指令"—— 测试的解析 bug 冒充产品缺陷。 */
        while (!tok.empty()) {
          const char c = tok.back();
          const bool ident = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                             (c >= '0' && c <= '9') || c == '_';
          if (ident) break;
          tok.pop_back();
        }
        if (!tok.empty()) items.push_back(tok);
        if (slash == std::string::npos) break;
        start = slash + 1;
      }
      check(items.size() >= 25, "指令清单解析出 >=25 项");
      std::vector<std::string> bad;
      for (size_t i = 0; i < items.size(); ++i) {
        bool found = false;
        for (size_t k = 0; k < real.size(); ++k) if (real[k] == items[i]) { found = true; break; }
        if (!found) bad.push_back(items[i]);
      }
      if (!bad.empty()) {
        for (size_t i = 0; i < bad.size() && i < 5; ++i)
          printf("      [diag] 提示词列了沙盒不认识的指令: %s\n", bad[i].c_str());
      }
      check(bad.empty(), "DSL 提示词列的每个指令名都是真 opcode（不撒谎）");
    }
  }

  /* --- 7c. 提示词必须把"让出"这件事讲清楚 ---
   *
   * 这条断言的**方向在 v0.8.2 反转了**，而反转本身值得记录：
   * v0.7.1 时 WAIT 还是空操作，所以"带 wait 的无出口循环"必然被判崩溃 ——
   * 那时提示词必须**禁止**它，"禁止"是诚实的。
   * MIG(ML-0265) 让 WAIT 有了真实语义、长驻模式可用之后，同一条禁令就会
   * **把能力说小**：用户要"持续盯着陀螺仪"，模型却只能给一段跑完就停的程序。
   * 所以现在提示词要求的是"持续的事就写带 wait 的循环"，并**准确指出**
   * 什么会被判死：不含 wait 的紧循环。
   *
   * 教训：提示词里写"不能做 X"时，必须绑定**当时**的沙盒语义；
   * 语义一变，这句禁令就从"诚实"变成"撒谎"。 */
  check(strstr(SYSTEM_DSL, "紧循环") != nullptr, "DSL 提示词点明紧循环会被判死");
  check(strstr(SYSTEM_DSL, "让出") != nullptr, "DSL 提示词说明 wait 会「让出」控制权");
  check(strstr(SYSTEM_BT, "紧循环") != nullptr, "BT 提示词点明紧循环会被判死");
  check(strstr(SYSTEM_BT, "持续") != nullptr, "BT 提示词允许并鼓励持续运行的程序");

  /* 范例里必须有 wait：去掉它就从"可持续"变成"必被判死"。
   * 这条断言替代了 v0.7.1 的"必须有出口" —— 判据随语义更新，但**没有消失**。 */
  check(strstr(SYSTEM_BT, "wait") != nullptr, "BT 范例含 wait（否则会被判死循环）");

  /* --- 7d. 范例必须是**能编译的**真程序 ---
   * 最有力的一条：把提示词里的 gyro_mouse 范例抠出来，交给真编译器。
   * 提示词教的东西编译不过，是最难被发现的提示词缺陷。
   *
   * 🔴 v0.10.45：这里原来是 `find('{')` 到 `rfind('}')` —— **坏的**。
   *    BT 提示词在范例**后面**还有一个 `{"unsupported":true}`，
   *    于是抠出来的是"范例 + 说明文字 + 那段小对象"，不是一个合法 JSON。
   *    在栈深检查上线之前，这个截取只能"碰巧"通过；加上之后它立刻变红，
   *    而**红的是测试的解析，不是产品**。
   *    ⇒ 改用产品自己的 `extract_json_object()`（按花括号深度配对、跳过
   *      字符串内的括号）—— 让测试和产品用**同一个**提取器，
   *      这样"测试怎么理解提示词"不会再和生产不一致。 */
  {
    const std::string bt(SYSTEM_BT);
    char example[2048] = {0};
    if (extract_json_object(bt.c_str(), example, sizeof(example))) {
      Result r;
      bool ok = validate(example, "bt", r);
      if (!ok) printf("      [diag] 范例编译失败: %s\n", r.error);
      check(ok && r.kind == Kind::DSL, "BT 提示词里的范例程序能被真编译器接受");
    } else {
      skip("BT 提示词里没找到 JSON 范例");
    }
  }
}

int main(int argc, char** argv) {
  const std::string dir = pick_dir(argc, argv);
  printf("=== build_payload 单元测试（AI 产出入口）===\n");
  printf("素材目录: %s\n", dir.c_str());

  test_extract();
  test_kinds();
  test_errors_are_actionable();
  test_unwrap();
  test_repair_hint();
  test_assets(dir);
  test_prompt_contract();

  printf("\n========================================\n");
  if (g_skip > 0) printf("（跳过 %d 组：素材缺失）\n", g_skip);
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
