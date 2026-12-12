/**
 * @file trend_manifest.cpp
 * @brief 热梗清单的解析与逐条校验。安全性质见头文件。
 */
#include "trend_manifest.h"
#include "url_policy.h"
#include "meme_library.h"
#include <string.h>
#include <stdio.h>

const char* trend_status_name(trend_status_t s) {
  switch (s) {
    case TREND_OK:            return "ok";
    case TREND_ERR_NULL:      return "null";
    case TREND_ERR_EMPTY:     return "empty";
    case TREND_ERR_NOT_JSON:  return "not_json";
    case TREND_ERR_NO_ITEMS:  return "no_items";
    case TREND_ERR_BAD_ITEM:  return "bad_item";
    case TREND_ERR_TOO_MANY:  return "too_many";
  }
  return "?";
}

static void rec(trend_manifest_t* m, const char* path, trend_reject_reason_t why) {
  ++m->rejects_seen;
  if (m->rejects_recorded >= (int)(sizeof(m->rejects) / sizeof(m->rejects[0]))) return;
  trend_reject_t* r = &m->rejects[m->rejects_recorded++];
  /* ⚠️ 截断**如实反映**（与 `ai_selftest` 的 finish() 同一约定）。
   *    丢弃原因里带着被丢的路径，是给人排查用的；静默砍掉尾部会让人
   *    照着一条**不存在的路径**去找，反而更难查。 */
  const int need = snprintf(r->path, sizeof(r->path), "%s", path ? path : "");
  if (need >= (int)sizeof(r->path)) {
    const size_t keep = sizeof(r->path) - 4u;
    r->path[keep]     = ' ';
    r->path[keep + 1] = '.';
    r->path[keep + 2] = '.';
    r->path[keep + 3] = '\0';
  }
  r->reason = (uint8_t)why;
}

/** 索引里是否有这条路径，且它是**可下载**的（`builtin == 0`）。
 *
 * 🔴 这里同时回答两个问题，因为它们是同一个判断的两面：
 *    · 路径不存在 -> 写下去就是**永远显示不出来的垃圾**（v0.8.67 记过）；
 *    · 路径存在但是内置 -> **覆盖不可逆**，用户在没网时再也拿不回原图。 */
static int index_says_downloadable(const char* path, int* found) {
  *found = 0;
  const int n = meme_library_count();
  for (int i = 0; i < n; ++i) {
    const meme_entry_t* e = meme_library_at(i);
    if (!e || !e->file) continue;
    if (strcmp(e->file, path) != 0) continue;
    *found = 1;
    return (e->builtin == 0) ? 1 : 0;
  }
  return 0;
}

/** 从 `pos` 起读一个 JSON 字符串（`pos` 必须指向开引号）。失败返回 0。 */
static int read_str(const char* s, size_t len, size_t* pos, char* out, size_t cap) {
  size_t i = *pos;
  if (i >= len || s[i] != '"') return 0;
  ++i;
  size_t o = 0;
  while (i < len) {
    const char c = s[i];
    if (c == '"') { *pos = i + 1; out[o] = 0; return 1; }
    if (c == '\\') {
      ++i;
      if (i >= len) return 0;
      /* 只做最基本的反转义：清单里的路径与 URL 不该有转义，
       * 但 URL 里出现 `\/` 是合法的（有些生成器会加），所以支持它。 */
      char e = s[i];
      if (e == 'n') e = '\n';
      else if (e == 't') e = '\t';
      /* `\"` `\\` `\/` 都是"原样收该字符" */
      if (o + 1 < cap) out[o++] = e;
      ++i;
      continue;
    }
    if (o + 1 < cap) out[o++] = c;
    ++i;
  }
  return 0;                                  /* 未闭合 */
}

/** 解析 `{...}`，调用 `cb` 取出 "path" 与 "url"。 */
static int parse_item(const char* s, size_t len, size_t start, size_t* next,
                      char* path, size_t pcap, char* url, size_t ucap) {
  size_t i = start;
  if (i >= len || s[i] != '{') return 0;
  ++i;
  path[0] = 0;
  url[0] = 0;

  for (;;) {
    while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' ||
                       s[i] == '\r' || s[i] == ',')) ++i;
    if (i >= len) return 0;
    if (s[i] == '}') { *next = i + 1; return 1; }
    if (s[i] != '"') return 0;

    char key[32];
    size_t kpos = i;
    if (!read_str(s, len, &kpos, key, sizeof(key))) return 0;
    i = kpos;
    while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    if (i >= len || s[i] != ':') return 0;
    ++i;
    while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;

    char val[TREND_MAX_URL + 1];
    size_t vpos = i;
    if (!read_str(s, len, &vpos, val, sizeof(val))) {
      /* 值不是字符串：**跳过它**而不是整条失败 ——
       * 清单里多一个我们不认识的字段不该让整个条目作废。 */
      while (i < len && s[i] != ',' && s[i] != '}') ++i;
      continue;
    }
    i = vpos;
    /* 🔴 值的长度是"从网络来的"，目的容量是"调用方给的" ——
     *    两者都可能超出对方，所以这里**必须显式判**，而不是把判断
     *    交给 `snprintf` 的静默截断。
     *
     * ⚠️ 这一段同时消掉一个真实的 `-Werror=format-truncation`：
     *    编译器看见 `val[]` 是 769 字节、而 `pcap` 是**运行期参数**，
     *    无法证明放得下，于是报警（"output may be truncated before the
     *    last format character"）。加了显式长度判断之后，
     *    "要么完整拷贝、要么不拷贝"就成了代码里看得见的事实。
     *
     * 语义：超长 ⇒ **不写**（保留调用方缓冲的原值），并让整条 flunk 掉 ——
     *    截一半的路径比没有路径更糟：它会被拿去在索引里查，
     *    查到的是**另一个**条目或者查不到，两种都不报错。 */
    if (strcmp(key, "path") == 0) {
      if (strlen(val) >= pcap) return 0;      /* 放不下：整条失败 */
      memcpy(path, val, strlen(val) + 1u);
    } else if (strcmp(key, "url") == 0) {
      if (strlen(val) >= ucap) return 0;
      memcpy(url, val, strlen(val) + 1u);
    }
    /* 其它字段忽略（前向兼容：上游可以加 `mood`/`expires` 而不影响我们）*/
  }
}

/** 顶层结构检查：括号配平 + 末字符是 `}`（与 `net_policy_config` 同一手法）。 */
/* 顶层结构检查：括号**按类型配对**，且末字符是 `}`。
 *
 * 🔴 我第一版用**一个** depth 计数，`{` 与 `[` 一起加、`}` 与 `]` 一起减 ——
 *    于是 `[1,2]` 与 `{"a":1]` 都"配平"，顶层是数组的清单被当成合法对象。
 *    这与本项目记过的另一类错同形：**把两种不同的东西折进一个计数量**，
 *    于是判据看着对、实际漏掉了类型。 */
static int structure_ok(const char* s, size_t len) {
  char stack[16];
  int sp = 0;
  int in_str = 0, esc = 0;
  int last = -1;
  for (size_t i = 0; i < len; ++i) {
    const char c = s[i];
    if (c != ' ' && c != '\t' && c != '\n' && c != '\r') last = (int)i;
    if (in_str) {
      if (esc) { esc = 0; continue; }
      if (c == '\\') { esc = 1; continue; }
      if (c == '"') in_str = 0;
      continue;
    }
    if (c == '"') { in_str = 1; continue; }
    if (c == '{' || c == '[') {
      if (sp >= (int)sizeof(stack)) return 0;      /* 嵌套过深：拒绝而不是溢出 */
      stack[sp++] = c;
      continue;
    }
    if (c == '}' || c == ']') {
      if (sp == 0) return 0;
      const char open = stack[--sp];
      if ((c == '}') != (open == '{')) return 0;   /* **类型必须配对** */
    }
  }
  if (in_str || sp != 0) return 0;
  if (last < 0 || s[last] != '}') return 0;
  return 1;
}

/** 找到 `"items"` 之后的 `[`，返回其下标；没有返回 0。 */
/* 找到 `"items"` 之后的 `[`，返回其下标（0 表示没有）。
 *
 * `*saw_key` 用来区分两种"没有数组"：
 *   · **没有 items 键**          -> NO_ITEMS（清单格式不对）
 *   · **有 items 但不是数组**    -> BAD_ITEM（键在但类型错，是另一类错）
 * 两者让用户改的东西不同，所以必须分开报。 */
static size_t find_items_array(const char* s, size_t len, int* saw_key) {
  *saw_key = 0;
  static const char kKey[] = "\"items\"";
  for (size_t i = 0; i + sizeof(kKey) <= len; ++i) {
    if (strncmp(s + i, kKey, sizeof(kKey) - 1) != 0) continue;
    size_t j = i + sizeof(kKey) - 1;
    while (j < len && (s[j] == ' ' || s[j] == '\t' || s[j] == '\n' || s[j] == '\r')) ++j;
    if (j >= len || s[j] != ':') continue;
    ++j;
    while (j < len && (s[j] == ' ' || s[j] == '\t' || s[j] == '\n' || s[j] == '\r')) ++j;
    *saw_key = 1;
    return (j < len && s[j] == '[') ? j : 0;
  }
  return 0;
}

trend_status_t trend_manifest_parse(const char* json, size_t len,
                                    const char* const* allow, int allow_count,
                                    trend_manifest_t* out) {
  if (!out) return TREND_ERR_NULL;
  memset(out, 0, sizeof(*out));
  if (!json) return TREND_ERR_NULL;
  if (len == 0) return TREND_ERR_EMPTY;
  if (!structure_ok(json, len)) return TREND_ERR_NOT_JSON;

  /* 顶层必须是对象 */
  {
    size_t i = 0;
    while (i < len && (json[i] == ' ' || json[i] == '\t' ||
                       json[i] == '\n' || json[i] == '\r')) ++i;
    if (i >= len || json[i] != '{') return TREND_ERR_NOT_JSON;
  }

  int saw_key = 0;
  const size_t arr = find_items_array(json, len, &saw_key);
  if (arr == 0) return saw_key ? TREND_ERR_BAD_ITEM : TREND_ERR_NO_ITEMS;

  size_t i = arr + 1;
  for (;;) {
    while (i < len && (json[i] == ' ' || json[i] == '\t' ||
                       json[i] == '\n' || json[i] == '\r' || json[i] == ',')) ++i;
    if (i >= len) return TREND_ERR_NOT_JSON;      /* 结构检查已保证配平，这里理论上不可达 */
    if (json[i] == ']') break;
    if (json[i] != '{') return TREND_ERR_BAD_ITEM;

    if (out->count >= TREND_MAX_ITEMS) return TREND_ERR_TOO_MANY;

    /* ⚠️ 与 `TREND_MAX_PATH` 同源：由 `parse_item` 直接填进来，
     *    所以这里的容量就是"路径能有多长"的**实际上限**。
     *    写小了会在 `parse_item` 里被静默截断（见 `read_str` 的 `o + 1 < cap`）。 */
    char path[TREND_MAX_PATH] = {0};
    char url[TREND_MAX_URL + 1] = {0};
    size_t next = i;
    if (!parse_item(json, len, i, &next, path, sizeof(path), url, sizeof(url))) {
      return TREND_ERR_BAD_ITEM;
    }
    i = next;

    /* ---- 逐条校验（顺序即优先级：越靠前的问题越"根本"）---- */

    if (!path[0] || !url[0]) { rec(out, path, TREND_REJECT_NO_PATH); continue; }

    /* 同一路径出现两次：**后一条不覆盖前一条**。
     * 让上游决定顺序意味着"最后写的那条生效"，那是个隐蔽的控制点；
     * 这里选择**保留先出现的**，并把重复的报出来。 */
    int dup = 0;
    for (int k = 0; k < out->count; ++k) {
      if (strcmp(out->items[k].path, path) == 0) { dup = 1; break; }
    }
    if (dup) { rec(out, path, TREND_REJECT_DUP); continue; }

    /* 🔴 索引必须认得它，且必须是**可下载**的那种 */
    int found = 0;
    const int downloadable = index_says_downloadable(path, &found);
    if (!found) { rec(out, path, TREND_REJECT_UNKNOWN_PATH); continue; }
    if (!downloadable) { rec(out, path, TREND_REJECT_BUILTIN); continue; }

    /* 🔴 URL 就地过策略。清单**来自网络**，所以它自己也不可信 ——
     *    这一层挡在"数据进入系统之前"，与下载时的校验是**纵深**关系。 */
    {
      char host[URL_POLICY_MAX_HOST + 1];
      if (url_policy_check(url, allow, allow_count, host, sizeof(host)) != URL_OK) {
        rec(out, path, TREND_REJECT_URL);
        continue;
      }
    }

    snprintf(out->items[out->count].path, sizeof(out->items[out->count].path), "%s", path);
    snprintf(out->items[out->count].url, sizeof(out->items[out->count].url), "%s", url);
    ++out->count;
  }

  return TREND_OK;
}

const char* trend_manifest_lookup(const trend_manifest_t* m, const char* path) {
  if (!m || !path) return nullptr;
  for (int i = 0; i < m->count; ++i) {
    if (strcmp(m->items[i].path, path) == 0) return m->items[i].url;
  }
  return nullptr;
}
