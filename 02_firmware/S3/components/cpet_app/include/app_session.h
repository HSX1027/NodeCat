#ifndef APP_SESSION_H
#define APP_SESSION_H

/**
 * @file app_session.h
 * @brief 每应用独立对话会话 (多轮迭代优化的上下文), 持久化到 LittleFS。
 *
 * 一个 app = 一个会话文件 /sessions/<app_id>.json:
 *   {"app_id":"...", "system_type":"bt|dsl|rule", "turns":[{"role":"user|assistant","content":"..."}]}
 * 流程: CREATE(新会话) -> REFINE(追加 user -> 多轮请求 -> 追加 assistant) 循环迭代。
 */

#include <ArduinoJson.h>
#include <stddef.h>

class AppSessionStore {
public:
  static constexpr int MAX_TURNS = 32;

  /* 🔴 v0.8.87：**会话个数上限**。
   *
   * 背景（v0.8.86 补测试时实测）：`create()` 此前**没有任何个数上限** ——
   * 连续建 **64** 个全部成功，每个占一个文件。反复 `CREATE` 不同 id
   * 会**慢慢吃掉 flash**，而**没有任何一处会提醒**。
   * ⚠️ `MAX_TURNS` 只管**每个会话内部**的轮次，**不管会话个数**。
   *
   * ⚠️ 为什么是**拒绝**而不是"丢最旧的"：
   *    · `File` 在宿主与设备两侧**都没有暴露修改时间**（本工程无 `getLastWrite`）
   *      ⇒ 无法判定"哪个最旧"；
   *    · 靠 `list()` 的顺序决定也不行 —— `list()` 的返回顺序取决于目录遍历，
   *      **没有顺序保证**；
   *    · 而**悄悄丢掉用户的会话**比"建不上并说清楚"更糟（丢的是别人的上下文，
   *      用户不会知道发生什么）。
   * ⇒ 取"拒绝 + 告知怎么腾地方"，并在 `save()` 里把**一个可用 id** 带回去
   *   （否则用户不知道 `RMAPP` 后面该写什么）。
   *
   * 32 与 `MAX_TURNS` 同值只是巧合，不是耦合。
   * 每个会话一个 JSON 小文件，32 个的量级对 flash 是安全的。 */
  static constexpr int MAX_SESSIONS = 32;

  static constexpr const char* DIR = "/sessions";

  bool begin();                                    /* LittleFS 挂载 + 建目录 */

  /**
   * @brief 新建会话。
   *
   * @param out_reason 失败原因（可为 nullptr）；表满时会写出**一个可用的 id**，
   *                   便于用户 `RMAPP <id>` 腾地方
   * @param reason_cap `out_reason` 容量
   *
   * ⚠️ 与 `create(id, type)` 的区别只有"说不说原因"。保留两参重载是为了
   *    不改动既有调用点。 */
  bool create(const char* app_id, const char* system_type,
              char* out_reason, size_t reason_cap);
  bool create(const char* app_id, const char* system_type);

  bool append(const char* app_id, const char* role, const char* content);
  bool get(const char* app_id, JsonDocument& out); /* 完整会话 */
  bool list(JsonDocument& out);
  bool remove(const char* app_id);
  bool exists(const char* app_id);
  int count();

  /**
   * @brief 表满时用来告诉用户"删哪一个"：返回**任意一个已存在会话**的 id。
   *
   * @return true = 找到了（并写进 `out`）；false = 一个都没有
   *
   * ⚠️ 是"任意一个"而不是"最旧的"：见 `MAX_SESSIONS` 的说明 ——
   *    本工程无法判定新旧。名字不叫 `oldest_id()` 就是为了**不撒谎**。
   */
  bool any_id(char* out, size_t cap);

private:
  bool load(const char* app_id, JsonDocument& doc);
  bool save(const JsonDocument& doc);
};

extern AppSessionStore app_sessions;

#endif /* APP_SESSION_H */
