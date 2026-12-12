/**
 * @file network_ai.cpp
 * @brief DeepSeek 接入: 请求组装 + 响应解析。
 * 与 仿真测试环境/ai_real_api.py 语义一致 (persona/rule/dsl 三个提示词)。
 */
#include "network_ai.h"
#include "pin_map.h"         /* v0.10.29: 板级引脚地图 —— AI 的只读硬件知识 */
#include "ai_prompts.h"       /* MIG(ML-0262): 提示词移到零依赖头文件，便于宿主核对 */
#include "hspi_master.h"      /* MIG(ML-0172): sync_api_key 经 HSPI 拉取凭据 */
#include "hspi_protocol.h"
#include "utf8_safe.h"
#include <ArduinoJson.h>
#include <memory>
#include <new>
#include <cstdlib>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

namespace {
struct AiPsramJsonAllocator final : ArduinoJson::Allocator {
  void* allocate(size_t size) override {
#ifdef ESP_PLATFORM
    void* p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_malloc(size, MALLOC_CAP_8BIT);
#else
    return std::malloc(size);
#endif
  }
  void deallocate(void* ptr) override {
#ifdef ESP_PLATFORM
    heap_caps_free(ptr);
#else
    std::free(ptr);
#endif
  }
  void* reallocate(void* ptr, size_t new_size) override {
#ifdef ESP_PLATFORM
    void* p = heap_caps_realloc(ptr, new_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_realloc(ptr, new_size, MALLOC_CAP_8BIT);
#else
    return std::realloc(ptr, new_size);
#endif
  }
  static AiPsramJsonAllocator* instance() {
    static AiPsramJsonAllocator alloc;
    return &alloc;
  }
};
}  // namespace

static String sanitize_utf8_text(const char* src) {
  String out;
  if (!src || !src[0]) return out;
  const size_t slen = strlen(src);
  out.reserve(slen);
  const unsigned char* p = (const unsigned char*)src;
  while (*p != '\0') {
    const unsigned char c = *p;
    if (c < 0x80u) {
      if (c >= 0x20u && c != 0x7Fu) {
        out += (char)c;
      } else if (c == '\t' || c == '\n' || c == '\r') {
        out += (char)c;
      }
      ++p;
      continue;
    }
    const size_t clen = cpet_utf8_seq_len(p);
    if (clen == 0u) {
      ++p;
      continue;
    }
    for (size_t k = 0u; k < clen; ++k) {
      out += (char)p[k];
    }
    p += clen;
  }
  return out;
}

CloudAIEngine ai_engine;

/* ============================================================================
 * 提示词基线（人格 + 三个 system prompt）
 *
 * MIG(ML-0262)：**常量本体已搬到 `include/ai_prompts.h`**，此处只做引用。
 * 搬家的原因不是整理，而是**提示词必须可被宿主测试核对**：
 * 它此前犯过两类错，两类都能编译、都能跑、谁都不会发现 ——
 *   · 说了不存在的能力（范例里的 `wait 15; jmp 循环` 是个无出口循环，
 *     而 WAIT 并不消耗时间 ⇒ 预算耗尽 ⇒ 被判崩溃 + 回滚 + 拉黑）；
 *   · 有的能力没说（`download` / `mem_wr` / `mem_rd` 早已实现且有测试）。
 * 放在零依赖头文件里之后，`tests/test_build_payload.cpp` 可以直接包含它，
 * 把提示词里出现的每个指令名拿去跟 `SandboxVM` 的 opcode 表核对。
 * ========================================================================== */
using ai_prompts::PERSONA;
using ai_prompts::SYSTEM_RULE;
using ai_prompts::SYSTEM_DSL;
using ai_prompts::SYSTEM_BT;
using ai_prompts::SYSTEM_CHAT;       /* MIG(ML-0306) */
using ai_prompts::SYSTEM_CHAT_JSON;  /* v0.17.0: 结构化对话信封 */
using ai_prompts::SYSTEM_FIRST_MEET; /* v0.17.0: 首次相识向导 */
using ai_prompts::SYSTEM_DAYDREAM;   /* v0.17.0: 白日梦反刍 */

void CloudAIEngine::begin() {
  /* MIG(ML-0172): 原 TODO 是"从 NVS 读取 api_key_"。实际方案改为
   * **从 PICO 网关拉取** —— key 是用户在配网门户（PICO 的 SoftAP 页面）填写的，
   * 存在 PICO 的 NVS；S3 侧不持有持久副本（降低泄露面）。
   * 真正的拉取在 sync_api_key()：它需要 HSPI 已初始化，故不在 begin() 里做。 */
}

bool CloudAIEngine::sync_api_key() {
  hspi_cmd_header_t hdr;
  static uint8_t rx[512];
  size_t rn = 0;
  /* 复用 HSPI_CMD_READ_RADAR(0x11) 作为凭据拉取（雷达未实现前，见协议注释） */
  if (hspi_transact(HSPI_CMD_READ_RADAR, 0, nullptr, 0,
                    &hdr, rx, sizeof(rx), &rn) != ESP_OK) {
    return false;
  }
  if (rn == 0) return false;

  JsonDocument d;
  if (deserializeJson(d, (const char*)rx, rn)) return false;

  const char* k = d["apikey"] | "";
  const bool has = (d["has"] | 0) != 0;
  if (!has || !k || !k[0]) return false;

  api_key_ = k;
  return true;
}

/* C 入口（供 main.c 调用）：把 PICO 侧凭据同步到全局 ai_engine。
 * main.c 是 C 文件，故必须有 C 链接。 */
extern "C" bool cpet_sync_llm_key(void) {
  return ai_engine.sync_api_key();
}

/* MIG(ML-0264)：按需取 key —— A4 的修法。
 *
 * 为什么必须有它：key 只存在 PICO 的 NVS 里（S3 不留持久副本，降低泄露面），
 * 而原来只有开机时拉一次。用户在**配网门户**（设备第一次联网的地方）填完 key，
 * 此刻 S3 早已过了开机那一次拉取 ⇒ 必然落在"重启生效"那一支。
 * "到手即用"（G7）因此是**结构上**做不到，不是没做。
 *
 * 设计要点：
 *   · **惰性**：有 key 就直接返回，不做任何总线往返；
 *   · **冷却**：没 key 时也只在冷却窗口外才真去拉。否则每个造功能请求都会
 *     多付一次注定失败的 HSPI 往返 —— 而失败路径本来就已经很慢了；
 *   · **force**：供 REPL 的 KEYSYNC 用，让用户能主动"我现在填好了，去取"。
 */
bool CloudAIEngine::ensure_api_key(bool force) {
  if (api_key_.length() > 0 && !force) return true;

  const uint32_t now = millis();
  if (!force && last_key_try_ms_ != 0 &&
      (uint32_t)(now - last_key_try_ms_) < KEY_RETRY_COOLDOWN_MS) {
    return api_key_.length() > 0;      /* 冷却中：不白跑一趟 */
  }
  last_key_try_ms_ = now ? now : 1;    /* 用 1 避免与"从未试过"的 0 混淆 */

  /* sync_api_key() 成功时才覆盖 api_key_ ⇒ 失败保持原值（可能是上次取到的）。 */
  sync_api_key();
  return api_key_.length() > 0;
}

/* C 入口（供 REPL/其它 C 调用方使用）。 */
extern "C" bool cpet_ensure_llm_key(int force) {
  return ai_engine.ensure_api_key(force != 0);
}

/* ── v0.10.29：把**板级引脚地图**并入系统提示 ──────────────────────────────
 *
 * 🔴 为什么需要：实测（v0.10.29）`ai_prompts.h` 对 `GPIO`/`引脚`/`pin`/`I2C`/`SPI`/
 *    `I2S`/`总线` **零命中** —— AI 知道能读哪 15 路传感器、知道动作白名单，
 *    **却不知道这些能力接在哪里**。于是它无法理解
 *    "为什么录音与播放互斥""为什么 USB 充电与 USB 设备互斥"这类**物理事实**
 *    （根因在总线与电源域，而 AI 看不到那一层），也无法判断某个想法是否可实施。
 *
 * ⚠️ **只在 DSL / 规则两类提示里加**（`with_hardware=true`），**聊天不加** ——
 *    聊天用不到引脚，多带 2.9 KB 是纯粹的开销。
 *
 * ⚠️ **这是只读知识，不是能力**：`pin_map.h` 不提供任何"配置引脚"的入口，
 *    也没有对应的 DSL 动词。给 AI 地图，不给它改地形的权限 —— 理由见 `pin_map.h`。
 *
 * ⚠️ 缓冲区是**堆上的 `String`**，不是栈数组：表长约 2.9 KB，
 *    放栈上在嵌入式里是隐患；`reserve` 后由 String 自己管生命周期。 */
/* 引脚地图统一走堆分配：表长约 2.9 KB，避免占用任务栈（原 6 KB 栈数组导致单帧 6176 B）。 */
static void append_pin_map(String& sys) {
  const size_t need = pin_map_prompt_len();
  if (need == 0) return;                    /* 表空 ⇒ 什么也不加，不写半截 */

  /* ⚠️ 必须校验 wrote == need：
   *    渲染函数在缓冲不足时会返回"本来需要多少"，若我们没认出这个信号，
   *    就会把**半张表**塞进提示词 —— 那比没有地图更糟（AI 会以为这就是全部）。*/
  std::unique_ptr<char[]> buf(new (std::nothrow) char[need + 1]);
  if (!buf) return;                         /* 分配失败 ⇒ 不加，也不塞半张 */
  const size_t wrote = pin_map_render_for_prompt(buf.get(), need + 1);
  if (wrote != need) return;                /* 不一致 ⇒ 不加，也不塞半张 */
  sys += "\n[本机硬件引脚地图 —— 只读，不可配置]\n";
  sys += buf.get();
  sys += "[地图结束。你能改的是动作与规则，不能改引脚。]\n";
}

static void build_body(const char* sys_prompt, const String& user_msg,
                       bool json_mode, String& out, bool with_hardware = false,
                       const char* model_override = nullptr) {
  JsonDocument doc(AiPsramJsonAllocator::instance());
  doc["model"] = (model_override && model_override[0]) ? model_override : ai_engine.model();
  JsonArray msgs = doc["messages"].to<JsonArray>();
  JsonObject sys = msgs.add<JsonObject>();
  sys["role"] = "system";
  if (with_hardware) {
    String s = sanitize_utf8_text(sys_prompt);
    append_pin_map(s);
    sys["content"] = sanitize_utf8_text(s.c_str());
  } else {
    sys["content"] = sanitize_utf8_text(sys_prompt);
  }
  JsonObject usr = msgs.add<JsonObject>();
  usr["role"] = "user";
  usr["content"] = sanitize_utf8_text(user_msg.c_str());
  doc["max_tokens"] = 800;
  if (json_mode) doc["response_format"]["type"] = "json_object";
  serializeJson(doc, out);
}

void CloudAIEngine::build_chat_body(const String& user_msg, String& out) {
  /* 人格基线 + 情绪语气 (情绪直接控制语气) */
  String persona = PERSONA;
  if (tone_.length() > 0) {
    persona += " 你此刻的实时情绪状态：" + tone_;
  }
  build_body(persona.c_str(), user_msg, false, out);
}
const char* CloudAIEngine::resolve_model(const char* system_type) const {
  if (model_overridden_ && model_ && model_[0]) return model_;
  if (system_type && (strcmp(system_type, "dsl") == 0 ||
                      strcmp(system_type, "rule") == 0 ||
                      strcmp(system_type, "bt") == 0)) {
    return (build_model_ && build_model_[0]) ? build_model_ : "deepseek-chat";
  }
  return (model_ && model_[0]) ? model_ : "deepseek-chat";
}

void CloudAIEngine::build_rule_body(const String& user_msg, String& out) {
  build_body(SYSTEM_RULE, user_msg, true, out, /*with_hardware=*/true, resolve_model("rule"));
}
void CloudAIEngine::build_dsl_body(const String& user_msg, String& out) {
  build_body(SYSTEM_DSL, user_msg, true, out, /*with_hardware=*/true, resolve_model("dsl"));
}

void CloudAIEngine::build_bt_body(const String& user_msg, String& out) {
  build_body(SYSTEM_BT, user_msg, true, out, false, resolve_model("bt"));
}

const char* CloudAIEngine::system_prompt(const char* type) const {
  if (type && strcmp(type, "rule") == 0)       return SYSTEM_RULE;
  if (type && strcmp(type, "bt") == 0)         return SYSTEM_BT;
  if (type && strcmp(type, "chat") == 0)       return SYSTEM_CHAT;
  if (type && strcmp(type, "chat_json") == 0)  return SYSTEM_CHAT_JSON;
  if (type && strcmp(type, "first_meet") == 0) return SYSTEM_FIRST_MEET;
  if (type && strcmp(type, "daydream") == 0)   return SYSTEM_DAYDREAM;
  return SYSTEM_DSL;
}

void CloudAIEngine::build_multi_body(const char* system_type, const JsonArrayConst& turns, String& out) {
  JsonDocument doc(AiPsramJsonAllocator::instance());
  doc["model"] = resolve_model(system_type);
  JsonArray msgs = doc["messages"].to<JsonArray>();
  JsonObject sys = msgs.add<JsonObject>();
  sys["role"] = "system";
  String sys_prompt = sanitize_utf8_text(system_prompt(system_type));
  if (tone_.length() > 0) {
    sys_prompt += " 你此刻的实时情绪状态：";
    sys_prompt += sanitize_utf8_text(tone_.c_str());
  }
  sys["content"] = sys_prompt;
  for (JsonVariantConst t : turns) {
    JsonObject m = msgs.add<JsonObject>();
    m["role"] = sanitize_utf8_text(t["role"] | "user");
    m["content"] = sanitize_utf8_text(t["content"] | "");
  }
  doc["max_tokens"] = 1024;
  doc["response_format"]["type"] = "json_object";
  serializeJson(doc, out);
}

/* MIG(ML-0261)：按调用方组装好的 messages 组请求。
 *
 * 与 build_multi_body 的**唯一**区别是 system 提示词由调用方提供的 messages
 * 之外单独拼（保持"人格基线不可编辑"），并且允许把最后一条 user 内容替换成
 * 带纠偏提示的版本。不在这里做"追加一轮"的原因：纠偏提示属于传输层修复，
 * 不该被写进用户可见的持久会话。 */
void CloudAIEngine::build_turns_body(const char* system_type,
                                     const JsonArrayConst& messages,
                                     bool force_json, String& out) {
  JsonDocument doc(AiPsramJsonAllocator::instance());
  doc["model"] = resolve_model(system_type);
  JsonArray msgs = doc["messages"].to<JsonArray>();
  JsonObject sys = msgs.add<JsonObject>();
  sys["role"] = "system";
  String sys_prompt = sanitize_utf8_text(system_prompt(system_type));
  if (tone_.length() > 0) {
    sys_prompt += " 你此刻的实时情绪状态：";
    sys_prompt += sanitize_utf8_text(tone_.c_str());
  }
  sys["content"] = sys_prompt;

  /* 调用方传来的已经是"角色 + 内容"的完整轮次（不含 system）。 */
  for (JsonVariantConst t : messages) {
    JsonObject m = msgs.add<JsonObject>();
    m["role"] = sanitize_utf8_text(t["role"] | "user");
    m["content"] = sanitize_utf8_text(t["content"] | "");
  }
  doc["max_tokens"] = 1024;
  if (force_json) doc["response_format"]["type"] = "json_object";
  serializeJson(doc, out);
}

/* MIG(ML-0283)：`extract_json()` 已删除 —— 零调用者，且实现粗糙
 * （"第一个 { 到最后一个 }"）。真正在用的截取在
 * `build_payload::extract_json_object()`（按深度配对 + 逐候选解析验证）。
 * 理由见 network_ai.h 里留下的说明。 */

bool CloudAIEngine::parse_chat_reply(const char* resp, String& out_reply) {
  JsonDocument doc(AiPsramJsonAllocator::instance());
  if (deserializeJson(doc, resp)) return false;
  const char* c = doc["choices"][0]["message"]["content"] | (const char*)nullptr;
  if (!c) return false;
  out_reply = c;
  return true;
}
