/**
 * @file test_network_ai.cpp
 * @brief 云端 AI 的**请求组装**与**响应解析**（T65）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这一套必须存在
 * ══════════════════════════════════════════════════════════════════════════
 * `network_ai.cpp` 是 **AI 自编程那条链的入口**：设备上每一份规则 / DSL 程序，
 * 第一步都是这里把 user 话 + system 提示词拼成 `chat/completions` 请求体，
 * 最后一步是把响应正文取回来交给 `build_payload::validate()`。
 *
 * 而它此前**一条宿主断言都没有** —— 206 行的产品代码，零验证。
 * 这一类文件在本项目里的记账是："文件存在、能编译、但没有东西验证它"。
 *
 * 承重的四条（都是"错了也能跑"的那种）：
 *
 * ① **`response_format` 必须按参数加**。规则/DSL 请求走 `json_object`，
 *    而**纠偏重试**（`build_turns_body(force_json=true)`）尤其必须带 ——
 *    重试的**全部意义**就是"上次你回的不是 JSON，这次请回 JSON"。
 *    少了它，重试等于原样再问一遍，而**看不到任何失败**：只会一直重试。
 *
 * ② **人格基线不可被绕过**。`tone_`（实时情绪）要拼进 system，
 *    但它只能**追加**在 PERSONA / SYSTEM_* 之后，不能取代它们。
 *    写错的话，宠物的"人格"会被一句情绪语气**整段顶掉**，
 *    而模型仍然会正常回答 —— 表现为"AI 突然不像它自己了"，不像 bug。
 *
 * ③ **`build_rule_body` / `build_dsl_body` 必须用各自的 system 提示词**。
 *    两个混用的话：要规则却给了 DSL 语法说明 ⇒ 模型回一段 DSL ⇒
 *    被入口校验拒掉。整条造功能链路失败，而错误指向"模型不听话"。
 *
 * ④ **解析失败必须返回 false，不能返回残留文本**。`parse_chat_reply` 是
 *    "响应 → 正文"的唯一出口；它若把上一次的内容留下，
 *    调用方会拿**上一轮的回复**去做校验并安装 —— 数据对不上而无人知晓。
 *
 * ⚠️ 本套件**不测**真正的网络（那要 PICO 网关 + 真机），
 *    也不测 API key 的拉取（走 HSPI，需要一个总线替身）。
 */
#include <cstdio>
#include <cstring>
#include <string>

/* 顺序是必须的：先让宿主平台头定义 `millis`，产品的 `cpet_compat.h` 才会
 * 因为 `#ifndef millis` 而不再改写它。理由与 T62 同（见 host_prelude.h）。 */
#include "cpet_host_platform.h"

extern "C" {
#include "hspi_master.h"
}

#include <ArduinoJson.h>
#include "ai_prompts.h"        /* 断言"用的是哪一份提示词"时必须能拿到原文 */
#include "network_ai.h"
#include "utf8_safe.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* ── 产品需要的两个符号 ────────────────────────────────────────────────
 *
 * `Serial`：`cpet_compat.h` 声明 `extern CpetSerial Serial;`。
 *   本模块其实**不用**它，但链接要有定义。
 *   ⚠️ 本套件必须用 `-DCPET_NO_HOST_SERIAL=1` 编译，理由是一个已实测的坑：
 *      `cpet_host_platform.h` 声明的是 `extern CpetHostSerial Serial;` ——
 *      **同名不同类型**。两个头同时可见就是 conflicting declaration。
 *      所以关掉宿主的那个，在这里用**产品的类型**定义（与 T62 同一做法）。
 *
 * `hspi_transact`：只在 `sync_api_key()` 里被调用。
 *   本套件让它**可控**：可以设成成功、返回非法 JSON、或失败，
 *   于是"key 拿不到时会怎样"也能断言 —— 那正是真机上最常见的状态。 */
CpetSerial Serial;

/* 总线替身的可编程行为。 */
static esp_err_t g_hspi_rc = ESP_FAIL;
static const char* g_hspi_json = "";
static int g_hspi_calls = 0;

extern "C" esp_err_t hspi_transact(uint8_t cmd, uint16_t param,
                                   const uint8_t* payload, size_t payload_len,
                                   hspi_cmd_header_t* out_hdr,
                                   uint8_t* out_payload, size_t out_cap,
                                   size_t* out_len) {
  (void)cmd; (void)param; (void)payload; (void)payload_len; (void)out_hdr;
  ++g_hspi_calls;
  if (g_hspi_rc != ESP_OK) { if (out_len) *out_len = 0; return g_hspi_rc; }
  const size_t n = strlen(g_hspi_json);
  if (n + 1 > out_cap) { if (out_len) *out_len = 0; return ESP_FAIL; }
  memcpy(out_payload, g_hspi_json, n);
  if (out_len) *out_len = n;
  return ESP_OK;
}

/* ── 小工具 ──────────────────────────────────────────────────────────── */
static JsonDocument from_json(const String& s) {
  JsonDocument d;
  deserializeJson(d, s);
  return d;
}
/* 数 system 消息有几条、内容是什么（判断"人格有没有被顶掉"的关键）。 */
static int count_role(const JsonDocument& d, const char* role) {
  int n = 0;
  for (JsonVariantConst m : d["messages"].as<JsonArrayConst>()) {
    if (strcmp(m["role"] | "", role) == 0) ++n;
  }
  return n;
}
static String system_content(const JsonDocument& d) {
  for (JsonVariantConst m : d["messages"].as<JsonArrayConst>()) {
    if (strcmp(m["role"] | "", "system") == 0) return String((const char*)(m["content"] | ""));
  }
  return String();
}
static String user_content(const JsonDocument& d) {
  for (JsonVariantConst m : d["messages"].as<JsonArrayConst>()) {
    if (strcmp(m["role"] | "", "user") == 0) return String((const char*)(m["content"] | ""));
  }
  return String();
}

int main() {
  printf("========================================\n");
  printf("  T65 云端 AI 请求组装 / 响应解析\n");
  printf("========================================\n");

  /* ---- 1. 请求体的基本骨架 ---- */
  printf("\n[1] 请求体骨架\n");
  {
    String body;
    ai_engine.set_tone("");
    ai_engine.build_chat_body("你好", body);
    JsonDocument d = from_json(body);

    check(strcmp(d["model"] | "", ai_engine.model()) == 0,
          "**model 用的是引擎自己的（不是写死的串）**");
    check(count_role(d, "system") == 1, "**恰好一条 system**");
    check(count_role(d, "user") == 1, "恰好一条 user");
    check(user_content(d) == "你好", "**user 内容原样送达**");
    check((d["max_tokens"] | 0) > 0, "max_tokens 已设置");
    check(d["messages"].as<JsonArrayConst>().size() == 2, "messages 只有 system+user 两条");
    check(!d["response_format"].is<JsonObjectConst>(),
          "**聊天不带 response_format**（要的是自然语言，不是 JSON）");
  }

  /* ---- 2. 承重③：三种 system 提示词必须各就各位 ---- */
  printf("\n[2] 三种请求各用各的 system 提示词（承重）\n");
  {
    String rb, db, bb, cb;
    ai_engine.set_tone("");
    ai_engine.build_rule_body("做个温度提醒", rb);
    ai_engine.build_dsl_body("做个时钟", db);
    ai_engine.build_bt_body("做个鼠标", bb);
    ai_engine.build_chat_body("在吗", cb);

    const String sr = system_content(from_json(rb));
    const String sd = system_content(from_json(db));
    const String sb = system_content(from_json(bb));
    const String sc = system_content(from_json(cb));

    /* ── v0.10.29：rule / dsl 的 system 现在是 **BASE + 引脚地图** ──────────────
     *
     * 🔴 这两条断言**原本是等号比较**（`sr == SYSTEM_RULE`），加入引脚地图后**变红**。
     *    而变红是**对的**：`network_ai.cpp` 的 `build_body(..., with_hardware=true)`
     *    会在 rule/dsl 两类提示后面**追加板级引脚地图**（约 3.9 KB），
     *    好让模型知道"我要用的能力接在哪里"。
     *
     * ⇒ 断言随之改成**更强的**：
     *    ① 仍然用**正确的基础提示词**（前缀必须是它，不能换成别的）；
     *    ② **只有** rule/dsl 带地图 —— bt 与 chat **不带**（用不到，白花 token）。
     *    等号检查只查"整串等于某常量"，查不出"给错的类型也附上了地图"。 */
    check(String(sr).startsWith(String(ai_prompts::SYSTEM_RULE)),
          "**rule 请求的基础提示词仍是 SYSTEM_RULE**（前缀）");
    check(String(sd).startsWith(String(ai_prompts::SYSTEM_DSL)),
          "**dsl 请求的基础提示词仍是 SYSTEM_DSL**（前缀）");
    check(sr.length() > String(ai_prompts::SYSTEM_RULE).length(),
          "**rule 请求附上了引脚地图**（比基础提示词长）");
    check(sd.length() > String(ai_prompts::SYSTEM_DSL).length(),
          "**dsl 请求附上了引脚地图**（比基础提示词长）");
    check(sr.indexOf("硬件引脚地图") >= 0, "**rule 的系统提示里有引脚地图标题**");
    check(sd.indexOf("硬件引脚地图") >= 0, "**dsl 的系统提示里有引脚地图标题**");
    check(sb == String(ai_prompts::SYSTEM_BT),
          "**bt 请求【不带】引脚地图**（原样等于 SYSTEM_BT）");
    check(sc == String(ai_prompts::PERSONA),
          "**chat 请求【不带】引脚地图**（原样等于 PERSONA）");
    check(sb.indexOf("硬件引脚地图") < 0, "**bt 里确实没有地图**（显式查一遍，不只靠等号）");
    check(sc.indexOf("硬件引脚地图") < 0, "**chat 里确实没有地图**");
    /* 地图里必须带上"不知道就会做错判断"的那条硬约束 */
    check(sd.indexOf("IO_MUX") >= 0,
          "**dsl 的地图里含 IO_MUX 约束**（GPIO47/48 属 SPI0/1 组）");
    check(sc == String(ai_prompts::PERSONA),     "**chat 用 PERSONA 人格基线**");

    /* 混用是"模型不听话"的假象来源，所以两两必须不同 */
    check(sr != sd && sd != sb && sr != sb,
          "**三种 system 互不相同**（混用会让模型回错类型）");
    check(sr != sc && sd != sc && sb != sc,
          "**chat 的 system 与三种造功能都不同**");
  }

  /* ---- 3. 承重①：response_format 按参数加 ---- */
  printf("\n[3] response_format 与 force_json（承重）\n");
  {
    String rb, db, bb;
    ai_engine.build_rule_body("x", rb);
    ai_engine.build_dsl_body("x", db);
    ai_engine.build_bt_body("x", bb);
    check(strcmp(from_json(rb)["response_format"]["type"] | "", "json_object") == 0,
          "**rule -> json_object**");
    check(strcmp(from_json(db)["response_format"]["type"] | "", "json_object") == 0,
          "**dsl -> json_object**");
    check(strcmp(from_json(bb)["response_format"]["type"] | "", "json_object") == 0,
          "**bt -> json_object**");

    /* build_turns_body：force_json 是纠偏重试的**全部意义**所在 */
    String src = R"([{"role":"user","content":"做个时钟"}])";
    JsonDocument msgs;
    deserializeJson(msgs, src);
    JsonArrayConst arr = msgs.as<JsonArrayConst>();

    String on, off;
    ai_engine.build_turns_body("dsl", arr, true, on);
    ai_engine.build_turns_body("dsl", arr, false, off);
    check(strcmp(from_json(on)["response_format"]["type"] | "", "json_object") == 0,
          "**force_json=true -> json_object（重试必须带）**");
    check(!from_json(off)["response_format"].is<JsonObjectConst>(),
          "**force_json=false -> 不带**（普通多轮不强制）");
    check(user_content(from_json(on)) == "做个时钟", "turns 的 user 内容保真");
  }

  /* ---- 4. 承重②：情绪语气只能【追加】，不能顶掉人格 ---- */
  printf("\n[4] 情绪语气注入（承重）\n");
  {
    ai_engine.set_tone("");
    String before;
    ai_engine.build_chat_body("x", before);
    const String base = system_content(from_json(before));

    ai_engine.set_tone("有点累，语气懒散");
    String after;
    ai_engine.build_chat_body("x", after);
    const String withTone = system_content(from_json(after));

    check(withTone.length() > base.length(), "**注入语气后 system 变长**");
    check(withTone.startsWith(base),
          "**人格基线仍是前缀（被追加，不是被替换）**");
    check(withTone.find("有点累，语气懒散") != String::npos,
          "**语气文本确实在里面**");

    /* 多轮与统一入口也要注入 —— 漏一处就会"有时像它自己，有时不像" */
    JsonDocument msgs;
    deserializeJson(msgs, R"([{"role":"user","content":"hi"}])");
    String multi, turns;
    ai_engine.build_multi_body("dsl", msgs.as<JsonArrayConst>(), multi);
    ai_engine.build_turns_body("dsl", msgs.as<JsonArrayConst>(), true, turns);
    check(system_content(from_json(multi)).find("有点累") != String::npos,
          "**build_multi_body 也注入语气**");
    check(system_content(from_json(turns)).find("有点累") != String::npos,
          "**build_turns_body 也注入语气**");

    /* 空语气不应留下任何痕迹（否则会出现"你此刻的实时情绪状态："后面什么都没有） */
    ai_engine.set_tone("");
    String clean;
    ai_engine.build_chat_body("x", clean);
    check(system_content(from_json(clean)) == base, "**清空语气后回到基线原文**");
  }

  /* ---- 5. system_prompt(type) 的映射 ---- */
  printf("\n[5] system_prompt 映射\n");
  {
    check(strcmp(ai_engine.system_prompt("rule"),       ai_prompts::SYSTEM_RULE)       == 0, "rule -> SYSTEM_RULE");
    check(strcmp(ai_engine.system_prompt("bt"),         ai_prompts::SYSTEM_BT)         == 0, "bt -> SYSTEM_BT");
    check(strcmp(ai_engine.system_prompt("dsl"),        ai_prompts::SYSTEM_DSL)        == 0, "dsl -> SYSTEM_DSL");
    check(strcmp(ai_engine.system_prompt("chat"),       ai_prompts::SYSTEM_CHAT)       == 0, "chat -> SYSTEM_CHAT");
    check(strcmp(ai_engine.system_prompt("chat_json"),  ai_prompts::SYSTEM_CHAT_JSON)  == 0, "chat_json -> SYSTEM_CHAT_JSON");
    check(strcmp(ai_engine.system_prompt("first_meet"), ai_prompts::SYSTEM_FIRST_MEET) == 0, "first_meet -> SYSTEM_FIRST_MEET");
    check(strcmp(ai_engine.system_prompt("daydream"),   ai_prompts::SYSTEM_DAYDREAM)   == 0, "daydream -> SYSTEM_DAYDREAM");
    /* 未知类型必须**安全回退**到 DSL，而不是返回 nullptr（那会崩在 serialize） */
    check(ai_engine.system_prompt("nonsense") != nullptr, "未知类型不返回 nullptr");
    check(strcmp(ai_engine.system_prompt("nonsense"), ai_prompts::SYSTEM_DSL) == 0,
          "**未知类型回退到 DSL**");
    check(ai_engine.system_prompt(nullptr) != nullptr, "nullptr 类型安全（回退 DSL）");
  }

  /* ---- 6. 承重④：响应解析必须失败关闭 ---- */
  printf("\n[6] 响应解析（承重）\n");
  {
    String out = "残留内容——必须被清掉";
    const char* ok = R"({"choices":[{"message":{"role":"assistant","content":"你好呀"}}]})";
    check(ai_engine.parse_chat_reply(ok, out) && out == "你好呀", "正常响应能取到正文");

    /* 每一种坏输入都必须返回 false，且**不得**留下上一次的文本 */
    out = "残留内容";
    check(!ai_engine.parse_chat_reply("not json at all", out), "非 JSON -> false");
    check(out == "残留内容", "**失败时不动 out（调用方自己决定怎么处理）**");

    out = "残留内容";
    check(!ai_engine.parse_chat_reply("{}", out), "空对象 -> false");
    check(out == "残留内容", "空对象失败时不动 out");

    check(!ai_engine.parse_chat_reply(R"({"choices":[]})", out), "**choices 为空数组 -> false**");
    check(!ai_engine.parse_chat_reply(R"({"choices":[{}]})", out), "**choices[0] 无 message -> false**");
    check(!ai_engine.parse_chat_reply(R"({"choices":[{"message":{}}]})", out),
          "**message 无 content -> false**（不能当成空串成功）");
    check(!ai_engine.parse_chat_reply("", out), "空串 -> false");
    check(!ai_engine.parse_chat_reply(nullptr, out), "**nullptr -> false（不崩）**");

    /* 正文里含换行 / 引号 / 中文 / JSON 片段，都必须原样取出 */
    out = "";
    const char* tricky =
      R"({"choices":[{"message":{"content":"第一行\n第二行 \"引号\" {\"a\":1} 中文✓"}}]})";
    check(ai_engine.parse_chat_reply(tricky, out), "含转义与 JSON 片段的正文能解析");
    check(out.find("第一行") != String::npos && out.find("中文✓") != String::npos,
          "**正文内容保真**");
    check(out.find("\"a\":1") != String::npos,
          "**正文里的 JSON 片段没有被吃掉**（它还要交给 validate 去截取）");

    /* 空正文：解析成功但内容为空 —— 这是**合法**的，必须与"失败"区分开 */
    out = "残留";
    check(ai_engine.parse_chat_reply(R"({"choices":[{"message":{"content":""}}]})", out),
          "空正文 -> **成功**（不是失败）");
    check(out == "", "空正文把 out 清成空串（而不是留着残留）");
  }

  /* ---- 7. API key 与冷却 ---- */
  printf("\n[7] API key 按需拉取\n");
  {
    ai_engine.set_api_key("");
    check(!ai_engine.has_api_key(), "清空后 has_api_key() == false");

    /* 成功：PICO 返回 has=1 且有 key */
    g_hspi_rc = ESP_OK;
    g_hspi_json = R"({"has":1,"apikey":"sk-test-123"})";
    g_hspi_calls = 0;
    check(ai_engine.sync_api_key(), "**sync_api_key 成功后返回 true**");
    check(ai_engine.has_api_key() && strcmp(ai_engine.api_key(), "sk-test-123") == 0,
          "**key 被正确取回**");
    check(g_hspi_calls == 1, "**恰好一次总线往返**");

    /* 惰性：有 key 时 ensure 不做任何往返 */
    g_hspi_calls = 0;
    check(ai_engine.ensure_api_key(false), "已有 key -> ensure 返回 true");
    check(g_hspi_calls == 0, "**惰性：有 key 时不发总线请求**");

    /* has=0：PICO 说没填 key */
    ai_engine.set_api_key("");
    g_hspi_json = R"({"has":0,"apikey":""})";
    check(!ai_engine.sync_api_key(), "**has=0 -> false**");
    check(!ai_engine.has_api_key(), "has=0 时不留下 key");

    /* 有 has 但 key 为空串：同样必须算失败（否则会拿空 key 去请求） */
    g_hspi_json = R"({"has":1,"apikey":""})";
    check(!ai_engine.sync_api_key(), "**has=1 但 apikey 为空 -> false**");

    /* 坏 JSON 必须失败关闭 */
    g_hspi_json = "not json";
    check(!ai_engine.sync_api_key(), "坏 JSON -> false");

    /* 总线失败 */
    g_hspi_rc = ESP_FAIL;
    check(!ai_engine.sync_api_key(), "总线失败 -> false");

    /* 冷却：失败之后短时间内不再重试（否则每个请求都白跑一次总线） */
    ai_engine.set_api_key("");
    g_hspi_calls = 0;
    check(!ai_engine.ensure_api_key(false), "冷启动第一次 ensure -> false（且已尝试）");
    const int afterFirst = g_hspi_calls;
    check(afterFirst == 1, "**第一次确实尝试了**");
    check(!ai_engine.ensure_api_key(false), "冷却窗口内再一次 ensure -> false");
    check(g_hspi_calls == afterFirst, "**冷却窗口内不再发总线请求**");
    /* force 必须能无视冷却（REPL 的 KEYSYNC 靠它） */
    check(!ai_engine.ensure_api_key(true), "force 仍然失败（总线还是坏的）");
    check(g_hspi_calls > afterFirst, "**force 无视冷却，确实又跑了一趟**");

    /* 失败必须保持原值：上次取到的 key 不能因为这次失败被清掉 */
    ai_engine.set_api_key("sk-keep-me");
    g_hspi_rc = ESP_FAIL;
    ai_engine.sync_api_key();
    check(strcmp(ai_engine.api_key(), "sk-keep-me") == 0,
          "**同步失败时保留原有 key**（不被清空）");
    ai_engine.set_api_key("");
  }

  /* ---- 8. 🔴 与 Python 仿真侧的提示词漂移（**已核实，有意保留**）----
   *
   * WHY THIS SECTION EXISTS. The simulator keeps its OWN prompt in
   * `20_simulation/ai_runtime/pet/persona.py` (`PERSONA`, `CHAT_SKELETON`,
   * `build_chat_prompt`, `build_build_prompt`). Two independent copies of the
   * same "personality" means the simulator can pass while the device behaves
   * differently -- this project's recorded trap, "simulation is not evidence".
   *
   * I compared them rather than assuming. They DIVERGE, materially:
   *
   *   | aspect              | Python simulator          | firmware (this file) |
   *   |---------------------|---------------------------|----------------------|
   *   | pet has a NAME      | yes, "团团"                | NO name at all       |
   *   | character traits    | explicit trait list        | none                 |
   *   | structured state    | mood/style/warmth/energy/  | one pre-joined       |
   *   |                     | verbosity, five fields     | `tone_prompt()` line |
   *   | memory block        | injected per turn          | none                 |
   *   | sticker vocabulary  | table + per-turn hint      | none                 |
   *
   * These assertions PIN THE MEASURED FACTS so the divergence stays visible
   * instead of living in prose nobody rechecks. They are deliberately written as
   * "the firmware does NOT contain X" -- so that the day someone aligns the two,
   * the test goes red and forces a conscious decision rather than silent drift.
   *
   * ⚠️ They are NOT a claim that the firmware is wrong. Aligning them changes
   *    prompt semantics, and prompt semantics must not be changed without
   *    hardware verification. The divergence is recorded, not resolved.
   *
   * ⚠️ Also measured: the firmware references a pet name NOWHERE. A user asking
   *    the pet its name gets a model that has never been told one. */
  printf("\n[8] 与 Python 仿真侧的提示词漂移（已核实）\n");
  {
    const String persona(ai_prompts::PERSONA);

    /* (a) 仿真侧有名字、固件侧没有 —— 两条都断言，差异才看得见 */
    check(persona.find("团团") == String::npos,
          "**固件提示词里没有宠物名**（仿真侧叫「团团」，实测差异）");
    check(String(ai_prompts::SYSTEM_DSL).find("团团") == String::npos &&
          String(ai_prompts::SYSTEM_RULE).find("团团") == String::npos &&
          String(ai_prompts::SYSTEM_BT).find("团团") == String::npos,
          "四种提示词**全都不含**宠物名（不是漏了一处）");

    /* (b) 仿真侧注入的结构化状态块，固件侧一个都没有 */
    check(persona.find("亲昵度") == String::npos, "**固件无「亲昵度」**（仿真侧有）");
    check(persona.find("活力") == String::npos,   "**固件无「活力」**（仿真侧有）");
    check(persona.find("话痨度") == String::npos, "**固件无「话痨度」**（仿真侧有）");
    check(persona.find("语气风格") == String::npos, "**固件无「语气风格」**（仿真侧有）");
    check(persona.find("[STICKER:") == String::npos,
          "**固件提示词不含表情包词表**（仿真侧有 STICKER 语义表）");

    /* (c) 设备侧真正注入的那一句是什么 —— 把实际形态钉住 */
    ai_engine.set_tone("");
    String body;
    ai_engine.build_chat_body("x", body);
    const String base = system_content(from_json(body));
    ai_engine.set_tone("心情：平静；语气风格：平和；亲昵度 50%；活力 50%；话痨度 50%。");
    String body2;
    ai_engine.build_chat_body("x", body2);
    const String withTone = system_content(from_json(body2));

    check(withTone.find("你此刻的实时情绪状态：") != String::npos,
          "**设备侧注入的是「你此刻的实时情绪状态：<一句 tone_prompt>」**");
    check(withTone.find("亲昵度") != String::npos,
          "而 `tone_prompt()` 那一句**里面**确实带结构化维度（只是没被拆成字段）");

    /* (d) 这一句来自 life_system —— 它必须真的被接上。
     *     实测过：`set_tone()` 在产品代码里**调用者为零**，
     *     所以那三处 `if (tone_.length() > 0)` **一次都没执行过**。
     *     本套件能证明"注入了会长这样"，但**证明不了设备真的调了它** ——
     *     那是 `cpet_app_glue.cpp` 的调用点，靠下面这条注释与版本记录守住。 */
    check(withTone.length() > base.length(),
          "注入后确实变长（调用点存在时有可观察效果）");

    ai_engine.set_tone("");
  }

  /* ---- 9. 🔴 端点/模型是**编译期常量**：文档曾声称"可指向自建服务" ----
   *
   * 系统性扫描（`tests/_wip/audit_orphans.py`）发现三个 setter
   * **在产品代码里调用者为零**：`set_endpoint` / `set_model` / `set_api_key`
   * （`set_api_key` 只在测试里用过，生产走 `sync_api_key()` 直接写字段）。
   *
   * 而 `network_ai.h` 曾写着"endpoint 可被 `set_endpoint()` 改成自建服务地址
   * —— 这就是『不含云服务器、但支持云服务器扩展』的开关"。**那个开关不存在。**
   *
   * ⚠️ 关键判断：这**不是**该"补上接线"的缺口，因为这三个 setter
   *    同时也是**安全边界** —— S3 有完整的 `url_policy`，而 **PICO 侧对
   *    代理 URL 零校验**。正因没人能改 `endpoint_`，那个缺口**当前不可用**。
   *    若把改端点接到用户可达路径上就必须**同时**给 PICO 加校验。
   *
   * ⇒ 本节把这些**实测事实钉成断言**：谁哪天把 setter 接上了，
   *    或者把默认端点改了，这里会红并强迫一次有意识的决定。 */
  printf("\n[9] 端点/模型是编译期常量（安全边界，实测）\n");
  {
    check(strcmp(ai_engine.endpoint(), "https://api.deepseek.com/chat/completions") == 0,
          "**默认端点是 DeepSeek 官方地址**（未被任何配置路径改写）");
    check(strcmp(ai_engine.model(), "deepseek-chat") == 0, "默认模型是 deepseek-chat");

    /* setter 本身工作正常 —— 说明"没用"不是因为坏了，而是因为没人调。 */
    ai_engine.set_endpoint("https://self.hosted.example/v1/chat");
    check(strcmp(ai_engine.endpoint(), "https://self.hosted.example/v1/chat") == 0,
          "**set_endpoint 本身可用**（改得动，只是产品里没人调）");
    ai_engine.set_model("other-model");
    check(strcmp(ai_engine.model(), "other-model") == 0, "set_model 本身可用");

    /* 空串必须被忽略（否则会得到一个空 URL / 空模型） */
    ai_engine.set_endpoint("");
    ai_engine.set_model("");
    check(strcmp(ai_engine.endpoint(), "https://self.hosted.example/v1/chat") == 0,
          "**空串被忽略**（不把端点清成空）");
    check(strcmp(ai_engine.model(), "other-model") == 0, "空串被忽略（模型）");
    ai_engine.set_endpoint(nullptr);
    check(strcmp(ai_engine.endpoint(), "https://self.hosted.example/v1/chat") == 0,
          "**nullptr 被忽略**（不崩、不清空）");

    /* 复原，免得影响后续断言与真机默认值 */
    ai_engine.set_endpoint("https://api.deepseek.com/chat/completions");
    ai_engine.set_model("deepseek-chat");
    check(strcmp(ai_engine.endpoint(), "https://api.deepseek.com/chat/completions") == 0,
          "复原成功");

    /* ---- 9b. 自编程模型路由验证 (chat/dsl/rule 默认均为 deepseek-chat) ---- */
    String chat_b, dsl_b, rule_b, turns_dsl_b;
    ai_engine.build_chat_body("你好", chat_b);
    ai_engine.build_dsl_body("做个计时器", dsl_b);
    ai_engine.build_rule_body("按按键闪灯", rule_b);
    JsonDocument tdoc;
    JsonArray tarr = tdoc.to<JsonArray>();
    JsonObject tm = tarr.add<JsonObject>();
    tm["role"] = "user"; tm["content"] = "写一个程序";
    ai_engine.build_turns_body("dsl", tarr, true, turns_dsl_b);
    check(strcmp(from_json(chat_b)["model"] | "", "deepseek-chat") == 0,
          "日常对话默认路由 deepseek-chat");
    check(strcmp(from_json(dsl_b)["model"] | "", "deepseek-chat") == 0,
          "DSL 代码生成默认路由 deepseek-chat");
    check(strcmp(from_json(rule_b)["model"] | "", "deepseek-chat") == 0,
          "Rule 规则生成默认路由 deepseek-chat");
    check(strcmp(from_json(turns_dsl_b)["model"] | "", "deepseek-chat") == 0,
          "build_turns_body(\"dsl\") 默认路由 deepseek-chat");
  }

  /* ---- 10. 残缺 UTF-8 与非法控制字符过滤回归 ---- */
  printf("\n[10] 残缺 UTF-8 过滤回归\n");
  {
    auto all_valid_utf8 = [](const char* s) -> bool {
      const unsigned char* p = (const unsigned char*)s;
      while (*p) {
        if (*p < 0x80u) {
          if ((*p < 0x20u && *p != '\t' && *p != '\n' && *p != '\r') || *p == 0x7Fu) return false;
          ++p;
        } else {
          size_t clen = cpet_utf8_seq_len(p);
          if (clen == 0u) return false;
          p += clen;
        }
      }
      return true;
    };

    /* 含合法中文、4字节emoji、孤立续字节、半个汉字、过长编码、代理区、越界、控制字符 */
    const char dirty[] = "你好\x80\xBF猫\xE4\xB8\xC0\xAF\xE0\x80\xAF\xED\xA0\x80\xF4\x90\x80\x80\x01\x7F\xF0\x9F\x90\xB1\xE4\xB8";
    String chat_body;
    ai_engine.set_tone("开心\xE4\xB8");
    ai_engine.build_chat_body(dirty, chat_body);
    JsonDocument dc = from_json(chat_body);
    String u = user_content(dc);
    String s = system_content(dc);
    check(all_valid_utf8(chat_body.c_str()), "**build_chat_body 整包 100% 合法 UTF-8**");
    check(u.find("你好猫") != String::npos && u.find("\xF0\x9F\x90\xB1") != String::npos,
          "**build_chat_body 保留合法中文与 4 字节 emoji**");
    check(s.find("开心") != String::npos && all_valid_utf8(s.c_str()),
          "**tone_ 残缺 UTF-8 也被清洗**");

    JsonDocument mdoc;
    JsonArray arr = mdoc.to<JsonArray>();
    JsonObject m = arr.add<JsonObject>();
    m["role"] = "user";
    m["content"] = dirty;
    String turns_body, multi_body;
    ai_engine.build_turns_body("chat_json", arr, false, turns_body);
    ai_engine.build_multi_body("dsl", arr, multi_body);
    check(all_valid_utf8(turns_body.c_str()) && user_content(from_json(turns_body)).find("你好猫") != String::npos,
          "**build_turns_body 清洗残缺 UTF-8 并保留合法字符**");
    check(all_valid_utf8(multi_body.c_str()) && user_content(from_json(multi_body)).find("你好猫") != String::npos,
          "**build_multi_body 清洗残缺 UTF-8 并保留合法字符**");

    char trunc_buf[8];
    const char* cn = "一二三四五";
    size_t w = cpet_utf8_sanitize_copy(trunc_buf, sizeof(trunc_buf), cn, true);
    check(w == 6 && strcmp(trunc_buf, "一二") == 0 && all_valid_utf8(trunc_buf),
          "**cpet_utf8_sanitize_copy 截断绝不产生半个汉字**");
    ai_engine.set_tone("");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
