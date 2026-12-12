#ifndef NETWORK_AI_H
#define NETWORK_AI_H

/**
 * @file network_ai.h
 * @brief DeepSeek 云端 AI 接入 (请求组装 + 响应解析)。
 *
 * 传输经 PICO 网关的 HTTP 代理 (HSPI WRITE_NET_REQ/READ_NET_RESP) —— S3 无 WiFi。
 * 人格基线 (PERSONA) 为只读常量, 不提供任何编辑接口。
 * API key 存 S3 NVS, 不进源码 (此处仅占位)。
 */

#include "cpet_compat.h"
#include <ArduinoJson.h>

class CloudAIEngine {
public:
  void begin();

  /* 组装 chat/completions 请求体 (供代理 POST) */
  void build_chat_body(const String& user_msg, String& out);
  /* 自然语言 -> v1 规则 JSON 请求体 */
  void build_rule_body(const String& user_msg, String& out);
  /* 自然语言 -> v2 DSL 请求体 */
  void build_dsl_body(const String& user_msg, String& out);
  /* 自然语言 -> 蓝牙外设 DSL 请求体 (鼠标/键盘/体感) */
  void build_bt_body(const String& user_msg, String& out);

  /* 多轮: 按 system_type(rule/dsl/bt) + 历史 turns 组请求 (每应用独立对话) */
  void build_multi_body(const char* system_type, const JsonArrayConst& turns, String& out);
  /* MIG(ML-0261)：按**已组装好的** messages 数组组请求。
   * 与 build_multi_body 的区别：调用方可以替换/追加最后一条消息的内容
   * （纠偏重试就是这样把"上次错在哪"回灌给模型，而不污染持久会话）。
   * @param force_json true = 强制 response_format=json_object（重试时必须） */
  void build_turns_body(const char* system_type, const JsonArrayConst& messages,
                        bool force_json, String& out);
  const char* system_prompt(const char* type) const;

  /* 从 chat/completions 响应解析回复文本 */
  bool parse_chat_reply(const char* resp, String& out_reply);

  /* ⚠️ MIG(ML-0283)：`extract_json()` **已删除**（v0.8.19）。
   *
   * 它原来在这里，做的是"第一个 `{` 到最后一个 `}`"的朴素截取。
   * 但实测它的**调用者为零** —— 所有路径都是
   * `parse_chat_reply()` 取正文 → 交给 `build_payload::validate()`，
   * 而后者内部用的是 `build_payload::extract_json_object()`：
   * **按花括号深度配对 + 逐候选解析验证 + 跳过字符串内的括号**。
   *
   * 也就是说：真正在用的那个是对的，留在这里的这个是**粗糙且没人用**的。
   * 留着它只有坏处 —— 下一个人读到这里会以为"AI 的入口截取就是这么粗"，
   * 甚至可能去调它。**没人用的粗糙实现不是备选方案，是误导。**
   *
   * 需要"从一段文本里取出 JSON"时，用 `build_payload::extract_json_object()`。 */

  /* 供代理层读取的端点配置。
   *
   * 🔴 v0.9.7 更正：原文写着"endpoint 可被 set_endpoint() 改成**自建服务地址** ——
   *    这就是『不含云服务器、但支持云服务器扩展』的开关"。**实测这个开关不存在。**
   *
   * 扫描全产品源码（含 PICO、配置热重载、串口 REPL）的结果：
   *   · `set_endpoint` 与 `set_model` 的**调用者为零** —— 连测试都没调过；
   *   · 没有任何配置路径（`card_config` / 配网门户 / REPL）能到达它们；
   *   · 唯一打印它们的地方是 REPL 的 `[Key]` 那一行（**只读**）。
   * ⇒ 端点与模型是**编译期常量**。用户**无法**把设备指向自建服务，
   *    文档里的"支持云服务器扩展"是一个**未接线的承诺**。
   *
   * ⚠️ 但**不要急着"把它接上"** —— 这两个 setter 同时是**安全边界**：
   *    S3 侧有完整的 `url_policy`（仅 HTTPS、禁 userinfo/IP 字面量/内网名、
   *    主机精确匹配），而 **PICO 侧对代理 URL 零校验**（见 v0.9.5 记账）。
   *    正因没人能改 `endpoint_`，这个缺口**当前不可利用**。
   *    若把"改端点"接到任何用户可达路径上，就必须**同时**给 PICO 加校验，
   *    否则就是亲手打开一个 SSRF。
   *
   * ⇒ 结论：这不是"漏了接线"，而是**要么补文档、要么补一条受限的配置路径
   *    （并且先补 PICO 校验）**。后者属于改语义，真机验证之后再定。 */
  const char* endpoint() const { return endpoint_; }
  const char* model() const { return model_; }
  const char* build_model() const { return build_model_; }
  const char* api_key() const { return api_key_.c_str(); }
  /* ⚠️ `set_api_key` 同样是**零产品调用者** —— 生产代码走 `sync_api_key()`
   *    直接写字段。它目前只被 T65 用来构造测试前置状态。 */
  void set_api_key(const char* k) { api_key_ = k ? k : ""; }
  void set_endpoint(const char* e) { if (e && e[0]) endpoint_ = e; }
  void set_model(const char* m) {
    if (m && m[0]) {
      model_ = m;
      model_overridden_ = (strcmp(m, "deepseek-chat") != 0);
    }
  }
  void set_build_model(const char* m) { if (m && m[0]) build_model_ = m; }
  const char* resolve_model(const char* system_type) const;

  /* MIG(ML-0172): 从 PICO 网关拉取 LLM API key 并注入 api_key_。
   * key 由用户在配网门户网页填写，存于 **PICO 的 NVS**；本方法只读拉取，
   * 失败时保持原值（调用方可稍后重试，例如配网完成后）。
   * @return true = 成功取到非空 key */
  bool sync_api_key();

  /* MIG(ML-0264)：**按需**取 key（A4 的修法）。
   *
   * 原来只有 main.c 开机时调一次 sync_api_key()，失败就打印"重启生效"。
   * 于是"到手即用"这条目标被卡住：用户在配网门户填完 key，**必须重启**才能
   * 用 AI 对话 —— 而配网门户恰恰是**设备第一次联网**的地方，也就是说
   * 第一次配置完几乎必然落在"要重启"这一支上。
   *
   * 本方法把"取 key"变成**惰性的、可重入的**：只在手上没有 key 时才去拉，
   * 拉到了就缓存，失败则记住"刚试过"以免每次请求都白跑一趟 HSPI。
   *
   * @param force true = 无视冷却强制再拉一次（供 REPL 的 KEYSYNC 用）
   * @return true = **本次调用之后**手上有可用 key */
  bool ensure_api_key(bool force = false);

  /** 是否已持有可用 key。 */
  bool has_api_key() const { return api_key_.length() > 0; }

  /* 情绪语气注入: 由 life_system 每个周期更新, 拼进 PERSONA/多轮 system 提示词 */
  void set_tone(const String& tone) { tone_ = tone; }

private:
  String api_key_;          /* 运行时注入（用户经配网门户填写，存 PICO NVS） */
  String tone_;             /* 情绪语气提示词 (由 LifeSystem::tone_prompt 提供) */
  /* MIG(ML-0264)：上次"尝试拉取"的时间戳与冷却窗口。
   * 为什么需要冷却：ensure_api_key 会在每次造功能请求前被调用，而 HSPI 往返
   * 是要花时间的。没有 key 时若每次都去拉，等于每个请求都多付一次总线往返，
   * 而且注定失败。冷却窗口内直接返回"没有"，让上层走正常的失败路径。 */
  uint32_t last_key_try_ms_ = 0;
  static constexpr uint32_t KEY_RETRY_COOLDOWN_MS = 5000;
  const char* endpoint_ = "https://api.deepseek.com/chat/completions";
  const char* model_ = "deepseek-chat";
  const char* build_model_ = "deepseek-chat";
  bool model_overridden_ = false;
};

extern CloudAIEngine ai_engine;

#endif /* NETWORK_AI_H */
