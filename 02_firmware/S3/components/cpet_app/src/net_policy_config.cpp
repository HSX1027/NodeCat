/**
 * @file net_policy_config.cpp
 * @brief 出站主机白名单的配置解析。取舍见头文件。
 */
#include "net_policy_config.h"
#include "url_policy.h"
#include <string.h>
#include <stdio.h>

const char* net_cfg_status_name(net_cfg_status_t s) {
  switch (s) {
    case NET_CFG_OK:           return "ok";
    case NET_CFG_ERR_NULL:     return "null";
    case NET_CFG_ERR_NOT_JSON: return "not_json";
    case NET_CFG_ERR_NOT_OBJECT: return "not_object";
    case NET_CFG_ERR_BAD_TYPE: return "bad_type";
    case NET_CFG_ERR_TOO_MANY: return "too_many";
    /* 🔴 单条主机的丢弃原因与"配置整体的问题"**共用同一个枚举**
     *    （两者共享 0 值，见头文件）。所以这个 switch 也必须覆盖它们 ——
     *    漏掉会被 `-Werror=switch` 抓住（这正是我想要的：
     *    加一个枚举值而忘了给它名字，构建就会红）。 */
    case NET_CFG_REJECT_SHAPE:    return "reject_shape";
    case NET_CFG_REJECT_DUP:      return "reject_dup";
    case NET_CFG_REJECT_EMPTY:    return "reject_empty";
    case NET_CFG_REJECT_INTERNAL: return "reject_internal";
  }
  return "?";
}

static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

net_cfg_reject_reason_t net_cfg_check_host(const char* host) {
  if (!host || !host[0]) return NET_CFG_REJECT_EMPTY;

  const size_t n = strlen(host);
  if (n > NET_POLICY_HOST_LEN) return NET_CFG_REJECT_SHAPE;

  /* 只允许可见 ASCII（域名规范如此） */
  for (size_t i = 0; i < n; ++i) {
    const unsigned char c = (unsigned char)host[i];
    if (c <= 0x20 || c >= 0x7F) return NET_CFG_REJECT_SHAPE;
  }

  /* 白名单里**不该**出现 IP 或内网名字：它们与"限定公网主机"的意图相反。
   * 复用 `url_policy` 的两个判据，保证"什么算 IP/内网"**只有一处定义**。 */
  if (host[0] == '[') return NET_CFG_REJECT_SHAPE;
  int all_digits_dots = 1;
  for (const char* p = host; *p; ++p) {
    if (*p != '.' && !(*p >= '0' && *p <= '9')) { all_digits_dots = 0; break; }
  }
  if (all_digits_dots) return NET_CFG_REJECT_SHAPE;      /* 纯数字与点 = IP 形态 */
  if (url_policy_host_is_internal(host)) return NET_CFG_REJECT_INTERNAL;

  /* 形状：标签非空、首尾非连字符、字符集合法、**至少两段**。
   * ⚠️ "至少两段"这条与 `url_policy` 一致但不共用实现 ——
   *    这里对白名单更严是刻意的：白名单是用户手写的，单标签几乎一定是打错。 */
  int label_len = 0, dots = 0;
  for (const char* p = host; *p; ++p) {
    const char c = *p;
    if (c == '.') {
      if (label_len == 0) return NET_CFG_REJECT_SHAPE;
      if (p[-1] == '-') return NET_CFG_REJECT_SHAPE;
      label_len = 0;
      ++dots;
      continue;
    }
    const int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '-';
    if (!ok) return NET_CFG_REJECT_SHAPE;
    if (label_len == 0 && c == '-') return NET_CFG_REJECT_SHAPE;
    if (++label_len > 63) return NET_CFG_REJECT_SHAPE;
  }
  if (label_len == 0) return NET_CFG_REJECT_SHAPE;
  if (dots == 0) return NET_CFG_REJECT_SHAPE;
  return NET_CFG_OK;
}

static void record_reject(net_policy_config_t* out, const char* text,
                          net_cfg_reject_reason_t why) {
  ++out->rejects_seen;
  if (out->rejects_recorded >= (int)(sizeof(out->rejects) / sizeof(out->rejects[0]))) return;
  net_cfg_reject_t* r = &out->rejects[out->rejects_recorded++];
  snprintf(r->text, sizeof(r->text), "%s", text ? text : "");
  r->reason = (uint8_t)why;
}

/** 极简 JSON 取值：找 `"key"` 之后的 `:`，跳过空白。够用且**只在这里**。
 *
 * ⚠️ 为什么不用 ArduinoJson：本模块要在**宿主机**上逐项断言
 *    "坏配置怎么办"，而引入完整 JSON 库会把"解析失败"的形态
 *    交给库去决定，我反而不好钉住。手写一个小提取器，
 *    **每种坏形态都是我自己的用例**。 */
static const char* find_key(const char* json, size_t len, const char* key) {
  if (!json || !key) return nullptr;
  const size_t klen = strlen(key);
  for (size_t i = 0; i + klen + 2 <= len; ++i) {
    if (json[i] != '"') continue;
    if (strncmp(json + i + 1, key, klen) != 0) continue;
    if (json[i + 1 + klen] != '"') continue;
    /* 之后允许空白，然后必须是 `:` */
    size_t j = i + 2 + klen;
    while (j < len && (json[j] == ' ' || json[j] == '\t' ||
                       json[j] == '\n' || json[j] == '\r')) ++j;
    if (j < len && json[j] == ':') return json + j + 1;
  }
  return nullptr;
}

/** 读取 `true` / `false`；非法返回 -1。 */
static int read_bool(const char* p, size_t len) {
  if (!p) return -1;
  while (len && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) { ++p; --len; }
  if (len >= 4 && strncmp(p, "true", 4) == 0) return 1;
  if (len >= 5 && strncmp(p, "false", 5) == 0) return 0;
  return -1;
}

net_cfg_status_t net_policy_config_parse(const char* json, size_t len,
                                         net_policy_config_t* out) {
  if (!out) return NET_CFG_ERR_NULL;
  memset(out, 0, sizeof(*out));
  /* 🔴 **默认不启用**（= 保持 v0.8.71 的行为）。见头文件第 ③ 条：
   *    "没配" 与 "配了但坏了" 必须能区分开，所以这里只置默认值，
   *    真正的判断交给下面的 `enforce` + `host_count`。 */
  out->enabled = 0;

  if (!json) return NET_CFG_ERR_NULL;
  if (len == 0) return NET_CFG_ERR_NOT_JSON;

  /* 顶层必须是对象：跳过前导空白后第一个字符要是 `{` */
  {
    size_t i = 0;
    while (i < len && (json[i] == ' ' || json[i] == '\t' ||
                       json[i] == '\n' || json[i] == '\r')) ++i;
    if (i >= len) return NET_CFG_ERR_NOT_JSON;
    if (json[i] != '{') return NET_CFG_ERR_NOT_OBJECT;

  }

  /* 🔴 **整份文本的结构检查**：括号必须配平，且最后一个非空白字符必须是 `}`。
   *
   *    为什么需要它：`find_key` 只在文本里**找字段**，对"文本本身是不是完整`
   *    的 JSON 对象"没有任何意见。于是 `「{ bad」` 这样**被截断的配置**会解析
   *    "成功"，字段全缺省 ⇒ `enabled = 0` ⇒ **策略静默不生效**。
   *    而用户看到的是"解析成功"，他会以为白名单生效了。
   *
   *    ⚠️ 这不是完整的 JSON 校验器（不查逗号、不查值的类型对不对），
   *       只查**最容易被截断破坏的那一部分**：外层括号与内部配平。
   *       字符串里的括号与转义要跳过 —— 主机名里不会有括号，
   *       但 JSON 的其他字段可能有。 */
  {
    int depth = 0;
    int in_str = 0, esc = 0;
    int last_nonspace = -1;
    for (size_t i = 0; i < len; ++i) {
      const char c = json[i];
      if (c != ' ' && c != '\t' && c != '\n' && c != '\r') last_nonspace = (int)i;
      if (in_str) {
        if (esc) { esc = 0; continue; }
        if (c == '\\') { esc = 1; continue; }
        if (c == '"') in_str = 0;
        continue;
      }
      if (c == '"') { in_str = 1; continue; }
      if (c == '{') ++depth;
      else if (c == '}') { --depth; if (depth < 0) return NET_CFG_ERR_NOT_JSON; }
    }
    if (in_str || depth != 0) return NET_CFG_ERR_NOT_JSON;   /* 截断 */
    if (last_nonspace < 0 || json[last_nonspace] != '}') return NET_CFG_ERR_NOT_JSON;
  }

  const int enforce = read_bool(find_key(json, len, "enforce"), len);

  /* 解析 allow_hosts（可选）。 */
  const char* arr = find_key(json, len, "allow_hosts");
  int saw_array = 0;
  if (arr) {
    const char* p = arr;
    const char* end = json + len;
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    if (p >= end || *p != '[') {
      /* 字段在但类型不对 —— **如实报错**，而不是静默当空 */
      return NET_CFG_ERR_BAD_TYPE;
    }
    saw_array = 1;
    ++p;                                  /* 跳过 `[` */
    while (p < end) {
      while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' ||
                         *p == '\r' || *p == ',')) ++p;
      if (p >= end) break;
      if (*p == ']') break;
      if (*p != '"') return NET_CFG_ERR_BAD_TYPE;   /* 数组里有非字符串 */
      ++p;
      char buf[NET_POLICY_HOST_LEN + 1];
      size_t bn = 0;
      int closed = 0;
      while (p < end) {
        if (*p == '"') { closed = 1; ++p; break; }
        if (*p == '\\') { ++p; if (p >= end) break; }   /* 转义：原样收下一个字符 */
        if (bn < NET_POLICY_HOST_LEN) buf[bn++] = *p;
        ++p;
      }
      if (!closed) return NET_CFG_ERR_NOT_JSON;
      buf[bn] = 0;

      if (out->host_count >= NET_POLICY_MAX_HOSTS) return NET_CFG_ERR_TOO_MANY;

      /* ① 逐条校验：非法项**丢弃该条**，但记下来 */
      const net_cfg_reject_reason_t why = net_cfg_check_host(buf);
      if (why != NET_CFG_OK) { record_reject(out, buf, why); continue; }

      /* ② 去重（大小写归一）：**保序**，便于与用户的文件对照 */
      int dup = 0;
      for (int i = 0; i < out->host_count; ++i) {
        const char* a = out->hosts[i];
        const char* b = buf;
        int same = 1;
        while (*a && *b) { if (lc(*a) != lc(*b)) { same = 0; break; } ++a; ++b; }
        if (same && *a == 0 && *b == 0) { dup = 1; break; }
      }
      if (dup) { record_reject(out, buf, NET_CFG_REJECT_DUP); continue; }

      /* 归一化为小写后存下 */
      for (size_t i = 0; i <= bn; ++i) out->hosts[out->host_count][i] = lc(buf[i]);
      ++out->host_count;
    }
  }

  /* 🔴 生效条件：**显式 enforce 为 true 且至少一条合法主机**。
   *
   *    `enforce=true` 而主机全被丢弃 -> `host_count == 0` -> **不启用**。
   *    这是刻意的：空名单的语义是"谁都不许"，会让下载功能整个失效，
   *    而用户的本意显然不是那个（他是想限定，不是想关闭）。
   *    调用方应当从 `rejects_seen > 0` 看出"你配了但没一条能用"。 */
  out->enabled = (enforce == 1 && out->host_count > 0) ? 1 : 0;
  (void)saw_array;
  return NET_CFG_OK;
}
