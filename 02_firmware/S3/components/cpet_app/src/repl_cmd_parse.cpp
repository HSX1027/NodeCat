/**
 * @file repl_cmd_parse.cpp
 * @brief REPL 多段命令的纯解析。缺陷背景见头文件。
 */
#include "repl_cmd_parse.h"
#include <string.h>

const char* repl_cmd_status_name(repl_cmd_status_t s) {
  switch (s) {
    case REPL_CMD_OK:                 return "ok";
    case REPL_CMD_ERR_NO_ID:          return "missing app id";
    case REPL_CMD_ERR_BAD_ID:         return "app id must be 1..23 chars of [A-Za-z0-9_-]";
    case REPL_CMD_ERR_BAD_TYPE:       return "type must be one of rule|dsl|bt";
    case REPL_CMD_ERR_EMPTY_MESSAGE:  return "requirement text must not be empty";
  }
  return "?";
}

/* ⚠️ 与 `AppSessionStore::create()` 的规则**逐条一致**（非空、< 24、[A-Za-z0-9_-]）。
 *    重复实现是为了让本文件能宿主测试；T56 有一条断言把两者并排比对。 */
int repl_cmd_id_ok(const char* id, size_t len) {
  if (!id || len == 0 || len >= 24) return 0;
  for (size_t i = 0; i < len; ++i) {
    const char c = id[i];
    const int alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    if (!alnum && c != '_' && c != '-') return 0;
  }
  return 1;
}

/** 类型白名单。与 `network_ai.cpp::system_prompt()` 认的那三种一致。 */
static int type_ok(const char* t, size_t len) {
  if (!t || len == 0) return 0;
  if (len == 4 && memcmp(t, "rule", 4) == 0) return 1;
  if (len == 3 && memcmp(t, "dsl", 3) == 0) return 1;
  if (len == 2 && memcmp(t, "bt", 2) == 0) return 1;
  return 0;
}

/** 跳过空格；返回新的下标。 */
static size_t skip_spaces(const char* s, size_t i) {
  while (s[i] == ' ') ++i;
  return i;
}

/** 从 `i` 起找下一个空格，返回它的下标（没有则返回串长）。 */
static size_t find_space(const char* s, size_t i) {
  while (s[i] && s[i] != ' ') ++i;
  return i;
}

repl_cmd_status_t repl_cmd_parse(const char* tail, repl_cmd_parts_t* out) {
  if (out) memset(out, 0, sizeof(*out));
  if (!tail) return REPL_CMD_ERR_NO_ID;

  size_t i = skip_spaces(tail, 0);
  if (!tail[i]) return REPL_CMD_ERR_NO_ID;

  /* ① id */
  const size_t id_begin = i;
  i = find_space(tail, i);
  const size_t id_len = i - id_begin;
  if (!repl_cmd_id_ok(tail + id_begin, id_len)) return REPL_CMD_ERR_BAD_ID;

  /* ② 类型。⚠️ 这里**不默认**成 dsl —— 见头文件里那个静默换类型的缺陷。 */
  i = skip_spaces(tail, i);
  if (!tail[i]) return REPL_CMD_ERR_BAD_TYPE;      /* 只有 id，没有类型 */
  const size_t ty_begin = i;
  i = find_space(tail, i);
  const size_t ty_len = i - ty_begin;
  if (!type_ok(tail + ty_begin, ty_len)) return REPL_CMD_ERR_BAD_TYPE;

  /* ③ 需求文本。空的话 `ai_turn_build` 会发一条空请求，所以要挡住。 */
  i = skip_spaces(tail, i);
  if (!tail[i]) return REPL_CMD_ERR_EMPTY_MESSAGE;
  const size_t msg_begin = i;
  const size_t msg_len = strlen(tail) - msg_begin;

  if (out) {
    out->app_id      = tail + id_begin;  out->app_id_len  = id_len;
    out->type        = tail + ty_begin;  out->type_len    = ty_len;
    out->message     = tail + msg_begin; out->message_len = msg_len;
  }
  return REPL_CMD_OK;
}

/* ── REFINE：两段（id + 需求），**不收类型**（类型从会话读）──────────────
 * ⚠️ 与 `CREATE` 分开是因为形状不同，硬套会让用户的第一个需求词
 *    被当成类型，然后报 BAD_TYPE —— 症状像"格式错"，实为用错解析器。 */
repl_cmd_status_t repl_cmd_parse_refine(const char* tail, repl_cmd_parts_t* out) {
  if (out) memset(out, 0, sizeof(*out));
  if (!tail) return REPL_CMD_ERR_NO_ID;

  size_t i = skip_spaces(tail, 0);
  if (!tail[i]) return REPL_CMD_ERR_NO_ID;

  const size_t id_begin = i;
  i = find_space(tail, i);
  const size_t id_len = i - id_begin;
  if (!repl_cmd_id_ok(tail + id_begin, id_len)) return REPL_CMD_ERR_BAD_ID;

  i = skip_spaces(tail, i);
  if (!tail[i]) return REPL_CMD_ERR_EMPTY_MESSAGE;
  const size_t msg_begin = i;
  const size_t msg_len = strlen(tail) - msg_begin;

  if (out) {
    out->app_id      = tail + id_begin;  out->app_id_len  = id_len;
    out->type        = nullptr;          out->type_len    = 0;   /* 从会话取 */
    out->message     = tail + msg_begin; out->message_len = msg_len;
  }
  return REPL_CMD_OK;
}