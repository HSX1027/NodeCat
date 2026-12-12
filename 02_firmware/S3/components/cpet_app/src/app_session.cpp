/**
 * @file app_session.cpp
 * @brief 每应用独立会话存储实现 (LittleFS JSON)。
 */
#include "app_session.h"
#include "esp_attr.h"
#include "cpet_fs_compat.h"
#include <string.h>
#include <stdio.h>
#include <ctype.h>

EXT_RAM_BSS_ATTR AppSessionStore app_sessions;   /* v0.9.1: see io_engine.cpp for the rationale */

static void session_path(char* out, size_t cap, const char* app_id) {
  snprintf(out, cap, "%s/%s.json", AppSessionStore::DIR, app_id);
}

static bool valid_id(const char* id) {
  if (!id || !id[0] || strlen(id) >= 24) return false;
  for (const char* p = id; *p; p++)
    if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-') return false;
  return true;
}

bool AppSessionStore::begin() {
  if (!LittleFS.begin(true)) return false;
  LittleFS.mkdir(DIR);
  return true;
}

bool AppSessionStore::load(const char* app_id, JsonDocument& doc) {
  char path[64];
  session_path(path, sizeof(path), app_id);
  File f = LittleFS.open(path, "r");
  if (!f) return false;
  DeserializationError e = deserializeJson(doc, f);
  f.close();
  return !e;
}

bool AppSessionStore::save(const JsonDocument& doc) {
  const char* app_id = doc["app_id"] | "";
  char path[64], tmp[72];
  session_path(path, sizeof(path), app_id);
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  File f = LittleFS.open(tmp, "w");
  if (!f) return false;
  serializeJson(doc, f);
  f.close();
  LittleFS.remove(path);
  return LittleFS.rename(tmp, path);
}

/* ── v0.8.87：会话个数上限 ────────────────────────────────────────────────
 *
 * ⚠️ 为什么要**拒绝**而不是"丢最旧的"：`File` 在本工程两侧都**没有暴露
 *    修改时间**，而 `list()` 的顺序取决于目录遍历、**无顺序保证** ⇒
 *    "哪个最旧"在本工程里**无法判定**。悄悄丢掉用户的一个会话
 *    （丢掉的是别人的上下文，用户不会知道）比"建不上并说清楚"更糟。
 *
 * ⚠️ 另一个理由：本函数在 `create()` 里被调用，而 `create()` 可能在
 *    `list()` 之前发生（比如开机后第一次 CREATE）⇒ 依赖 `list()`
 *    会引入一个"表满但 list 还没跑过"的隐式前置条件。
 *    `count()` 只看文件后缀，**没有这个前置条件**。 */
static const char* first_session_id(char* out, size_t cap) {
  out[0] = 0;
  File root = LittleFS.open(AppSessionStore::DIR, "r");
  if (!root) return nullptr;
  File f = root.openNextFile();
  while (f) {
    const char* nm = f.name();
    char pathbuf[96];
    snprintf(pathbuf, sizeof(pathbuf), "%s", nm ? nm : "");
    f.close();
    /* 形如 "/sessions/a.json" ⇒ 取出 "a" */
    String base(pathbuf);
    const String dir(AppSessionStore::DIR);
    if (base.startsWith(dir)) {
      base = base.substring(dir.length());
      if (base.startsWith("/")) base = base.substring(1);
    } else {
      int slash = base.indexOf('/');
      if (slash >= 0) base = base.substring((size_t)slash + 1);
    }
    if (base.endsWith(".json")) {
      const String id = base.substring(0, base.length() - 5);
      snprintf(out, cap, "%s", id.c_str());
      root.close();
      return out;
    }
    f = root.openNextFile();
  }
  root.close();
  return nullptr;
}

bool AppSessionStore::any_id(char* out, size_t cap) {
  if (!out || cap == 0) return false;
  return first_session_id(out, cap) != nullptr;
}

bool AppSessionStore::create(const char* app_id, const char* system_type,
                             char* out_reason, size_t reason_cap) {
  if (out_reason && reason_cap) out_reason[0] = 0;
  if (!valid_id(app_id)) {
    if (out_reason && reason_cap) {
      snprintf(out_reason, reason_cap, "id 非法（1~23 个 [A-Za-z0-9_-]）");
    }
    return false;
  }
  /* 🔴 v0.8.87：**先看表满没满**。
   * ⚠️ 只在"新建"时判：若该 id 已存在，是覆盖/续用，不该被上限挡住 ——
   *    否则用户会因为表满而**连自己的会话都进不去**。 */
  if (!exists(app_id) && count() >= MAX_SESSIONS) {
    if (out_reason && reason_cap) {
      char victim[32] = {0};
      if (first_session_id(victim, sizeof(victim))) {
        snprintf(out_reason, reason_cap,
                 "会话表已满（%d 个上限）。用一个已存在的 id 可继续；"
                 "要新建请先腾地方，例如 RMAPP %s",
                 MAX_SESSIONS, victim);
      } else {
        snprintf(out_reason, reason_cap,
                 "会话表已满（%d 个上限）", MAX_SESSIONS);
      }
    }
    return false;
  }
  JsonDocument doc;
  doc["app_id"] = app_id;
  doc["system_type"] = system_type ? system_type : "dsl";
  doc["turns"].to<JsonArray>();
  return save(doc);
}

bool AppSessionStore::create(const char* app_id, const char* system_type) {
  return create(app_id, system_type, nullptr, 0);
}

bool AppSessionStore::append(const char* app_id, const char* role, const char* content) {
  JsonDocument doc;
  if (!load(app_id, doc)) return false;
  JsonArray turns = doc["turns"].as<JsonArray>();
  if (turns.size() >= MAX_TURNS) turns.remove(0);   /* 超长时丢最旧, 保上下文新鲜 */
  JsonObject t = turns.add<JsonObject>();
  t["role"] = role ? role : "user";
  t["content"] = content ? content : "";
  return save(doc);
}

bool AppSessionStore::get(const char* app_id, JsonDocument& out) {
  out.clear();
  return load(app_id, out);
}

bool AppSessionStore::list(JsonDocument& out) {
  out.clear();
  JsonArray arr = out["apps"].to<JsonArray>();
  File root = LittleFS.open(DIR, "r");
  if (!root) return false;
  File f = root.openNextFile();
  while (f) {
    String name = f.name();
    f.close();
    if (name.endsWith(".json")) {
      /* 🔴 v0.8.87：**先把路径的目录部分去掉**。
       *
       * 原来直接 `name.substring(0, len - 5)` 当 app_id 用，也就是
       * 把 `name()` 当成了**目录内的文件基名**。而 Arduino/LittleFS
       * 的 `File::name()` 返回的是**路径**（如 `/sessions/a.json`）⇒
       * 它拿 `"/sessions/a"` 去 `load()`，而 `load()` 会再拼一次
       * `/sessions/...` ⇒ **永远读不到** ⇒
       * **`list()` 恒返回空表，而 `count()` 正常**（它只数后缀）。
       *
       * ⚠️ 这个缺陷此前**没有任何测试能发现**：
       *    `app_session.cpp` 在宿主上编不过（宿主 shim 缺 `openNextFile`），
       *    所以整个模块零宿主用例。补上 shim 之后 T57 立刻报红：
       *    `count=3` 而 `list` 列出 0 个。
       *
       * ⇒ 修法：取最后一个 '/' 之后的**基名**，再去掉 ".json"。 */
      /* ⚠️ 本工程的 `String` **没有 `lastIndexOf`**（只有单参 `indexOf`），
       *    所以这里按**已知目录前缀**剥掉，而不是从右往左找 '/'。
       *    `name()` 给的形如 `"/sessions/a.json"`，`DIR` 是 `"/sessions"`。 */
      String base = name;
      const String dir(DIR);
      if (base.startsWith(dir)) {
        base = base.substring(dir.length());
        if (base.startsWith("/")) base = base.substring(1);
      } else {
        /* 不在预期目录下：退回"取 '/' 之后"的兜底，避免整条丢掉。 */
        int slash = base.indexOf('/');
        if (slash >= 0) base = base.substring((size_t)slash + 1);
      }
      if (!base.endsWith(".json")) { f = root.openNextFile(); continue; }
      JsonDocument d;
      if (load(base.substring(0, base.length() - 5).c_str(), d)) {
        JsonObject a = arr.add<JsonObject>();
        a["app_id"] = d["app_id"] | "";
        a["system_type"] = d["system_type"] | "dsl";
        a["turns"] = d["turns"].as<JsonArray>().size();
      }
    }
    f = root.openNextFile();
  }
  root.close();
  return true;
}

bool AppSessionStore::remove(const char* app_id) {
  char path[64];
  session_path(path, sizeof(path), app_id);
  return LittleFS.remove(path);
}

bool AppSessionStore::exists(const char* app_id) {
  char path[64];
  session_path(path, sizeof(path), app_id);
  return LittleFS.exists(path);
}

int AppSessionStore::count() {
  int n = 0;
  File root = LittleFS.open(DIR, "r");
  if (!root) return 0;
  File f = root.openNextFile();
  while (f) {
    String name = f.name();
    f.close();
    if (name.endsWith(".json")) n++;
    f = root.openNextFile();
  }
  root.close();
  return n;
}
