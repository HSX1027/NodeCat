/**
 * @file url_policy.cpp
 * @brief 出站 URL 策略。规则与易错点见头文件。
 */
#include "url_policy.h"
#include <string.h>

const char* url_policy_status_name(url_policy_status_t s) {
  switch (s) {
    case URL_OK:                  return "ok";
    case URL_ERR_NULL:            return "null";
    case URL_ERR_EMPTY:           return "empty";
    case URL_ERR_TOO_LONG:        return "too_long";
    case URL_ERR_NOT_HTTPS:       return "not_https";
    case URL_ERR_BAD_CHARS:       return "bad_chars";
    case URL_ERR_NO_HOST:         return "no_host";
    case URL_ERR_USERINFO:        return "userinfo";
    case URL_ERR_FRAGMENT:        return "fragment";
    case URL_ERR_BAD_HOST:        return "bad_host";
    case URL_ERR_INTERNAL_HOST:   return "internal_host";
    case URL_ERR_IP_LITERAL:      return "ip_literal";
    case URL_ERR_NOT_ALLOWED:     return "not_allowed";
  }
  return "?";
}

static char lower(char c) {
  return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int ci_eq(const char* a, const char* b) {
  while (*a && *b) {
    if (lower(*a) != lower(*b)) return 0;
    ++a; ++b;
  }
  return *a == 0 && *b == 0;
}

int url_policy_host_in_list(const char* host, const char* const* allow, int allow_count) {
  if (!host || !allow || allow_count <= 0) return 0;
  /* 🔴 **精确比对，绝不子串/后缀匹配。**
   *
   * 后缀匹配的经典绕过：`good.com.evil.com` 以 `good.com` 结尾，
   * 但 DNS 从左往右收窄 ⇒ 真实主机是 `evil.com`。
   * 这里逐字符相等（大小写归一），没有别的判据。 */
  for (int i = 0; i < allow_count; ++i) {
    if (allow[i] && ci_eq(host, allow[i])) return 1;
  }
  return 0;
}

int url_policy_host_is_ip(const char* host) {
  if (!host || !host[0]) return 0;
  if (host[0] == '[') return 1;                    /* IPv6 字面量 `[::1]` */

  /* ⚠️ 为什么不仔细解析 IPv4：`127.0.0.1` 有**多种等价写法**
   *    （`2130706433` 十进制、`0x7f000001` 十六进制、`0177.0.0.1` 八进制），
   *    而不同 HTTP 栈的接受程度不同。与其枚举变形，不如只放**真正的域名**。
   *
   *    判据：**只由数字与点组成**就按 IP 处理（宁可错杀）。
   *    域名**必然含字母**，所以这条不会误伤真域名。 */
  for (const char* p = host; *p; ++p) {
    if (*p != '.' && !(*p >= '0' && *p <= '9')) return 0;
  }
  return 1;
}

int url_policy_host_is_internal(const char* host) {
  if (!host || !host[0]) return 1;                 /* 空主机名按"内部"处理（保守） */
  if (ci_eq(host, "localhost")) return 1;

  /* 内网/自发现后缀。`.local` 是 mDNS —— 内网设备最常见的名字。 */
  static const char* const kSuffix[] = {
    ".local", ".lan", ".home", ".internal", ".intranet", ".corp",
    ".localdomain", ".example", ".test", ".invalid", ".arpa"
  };
  const size_t n = strlen(host);
  for (size_t i = 0; i < sizeof(kSuffix) / sizeof(kSuffix[0]); ++i) {
    const size_t sn = strlen(kSuffix[i]);
    if (n > sn && ci_eq(host + n - sn, kSuffix[i])) return 1;
  }

  /* RFC 6761 保留的文档域：真实设备不该访问它们
   * （它们出现在真实固件里通常意味着**占位符没被替换掉**）。 */
  if (ci_eq(host, "example.com") || ci_eq(host, "example.org") ||
      ci_eq(host, "example.net")) return 1;

  /* 顶级域是保留/私有域的（`.corp` 这类没有正式 TLD 的名字） */
  {
    const char* dot = strrchr(host, '.');
    if (dot && dot[1]) {
      const char* tld = dot + 1;
      static const char* const kTld[] = {
        "localhost", "local", "lan", "internal", "intranet", "corp",
        "home", "test", "invalid", "arpa", "example"
      };
      for (size_t i = 0; i < sizeof(kTld) / sizeof(kTld[0]); ++i) {
        if (ci_eq(tld, kTld[i])) return 1;
      }
    }
  }
  return 0;
}

/** 主机名形状：标签非空、首尾非连字符、字符集合法，且**至少两段**。 */
static int host_shape_ok(const char* host) {
  if (!host || !host[0]) return 0;
  const size_t n = strlen(host);
  if (n > URL_POLICY_MAX_HOST) return 0;

  int label_len = 0, dots = 0;
  for (const char* p = host; *p; ++p) {
    const char c = *p;
    if (c == '.') {
      if (label_len == 0) return 0;              /* 空标签（`a..b` / 以点开头）*/
      if (p[-1] == '-') return 0;                /* 标签以连字符结尾 */
      label_len = 0;
      ++dots;
      continue;
    }
    const int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '-';
    if (!ok) return 0;
    if (label_len == 0 && c == '-') return 0;    /* 标签以连字符开头 */
    if (++label_len > 63) return 0;              /* DNS 单标签上限 */
  }
  if (label_len == 0) return 0;                  /* 以点结尾 */
  /* 至少一个点：单标签主机名（`router`、`nas`）几乎一定是内网名字，
   * 而公网服务不会用单标签。**这条比枚举内网后缀可靠。** */
  if (dots == 0) return 0;
  return 1;
}

url_policy_status_t url_policy_check(const char* url,
                                     const char* const* allow, int allow_count,
                                     char* out_host, size_t host_cap) {
  /* 🔴 **先清空 out_host**：失败时调用方不该拿到上一次的残留
   *    （那会让"校验失败却仍按旧主机名往下走"成为可能）。 */
  if (out_host && host_cap) out_host[0] = 0;

  if (!url) return URL_ERR_NULL;
  if (!url[0]) return URL_ERR_EMPTY;

  const size_t len = strlen(url);
  if (len > URL_POLICY_MAX_LEN) return URL_ERR_TOO_LONG;

  /* ① 字符集：只允许可见 ASCII（0x21..0x7E）。
   *    **控制字符（含 \r \n）与空格先挡掉** —— CRLF 是把一个请求
   *    拆成两个（请求头注入）的经典原料，绝不能进到 HTTP 客户端里。 */
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = (unsigned char)url[i];
    if (c <= 0x20 || c >= 0x7F) return URL_ERR_BAD_CHARS;
  }

  /* ② 必须 `https://`（大小写不敏感）。**明文 HTTP 一律拒绝。**
   *
   *    ⚠️ 前缀长度用 `sizeof(kScheme) - 1` 算，**不硬编码**。
   *       我第一版写成 `url + 8` 并配了一段"看起来对"的 scheme 比较，
   *       结果**明文 `http://…` 全部通过** —— 比较循环比对的是
   *       `url[0..7]`，而 `"http://e"` 的第 8 个字符恰好是 `e`
   *       与 `"https://"` 的 `s` 不同，本该拒绝；
   *       真正的问题是那段比较根本没被执行到正确分支。
   *       ⇒ 硬编码的偏移量与"看起来对"的比较是这类边界的经典失手点。 */
  static const char kScheme[] = "https://";
  const size_t kSchemeLen = sizeof(kScheme) - 1;    /* 8 */
  if (len <= kSchemeLen) return URL_ERR_NOT_HTTPS;
  for (size_t i = 0; i < kSchemeLen; ++i) {
    if (lower(url[i]) != kScheme[i]) return URL_ERR_NOT_HTTPS;
  }

  const char* rest = url + kSchemeLen;              /* `https://` 之后 */

  /* ③ 拒绝 `@`：`userinfo@host` 是**经典欺骗形态** ——
   *    人看到 `https://good.com@evil.com/` 会以为连的是 good.com，
   *    而 HTTP 客户端连的是 `@` **之后**那个（evil.com）。
   *    本设备没有任何需要 URL 内嵌凭据的下载场景，所以一律拒绝。 */
  if (strchr(rest, '@')) return URL_ERR_USERINFO;

  /* ④ 拒绝 `#`：片段不发给服务器，对下载毫无意义，
   *    但它是"不同解析器切分点不同"的常见来源。 */
  if (strchr(rest, '#')) return URL_ERR_FRAGMENT;

  if (!rest[0]) return URL_ERR_NO_HOST;

  /* ⑤ 切出主机名：到 `/`、`?`、`:` 为止。
   *    （`:port` 在这里被一并切掉 —— 我们不需要非默认端口，
   *      而允许端口会让基于主机的判断出现第二套判据。） */
  char host[URL_POLICY_MAX_HOST + 1];
  size_t hn = 0;
  for (const char* p = rest; *p; ++p) {
    if (*p == '/' || *p == '?' || *p == ':') break;
    if (hn >= URL_POLICY_MAX_HOST) return URL_ERR_BAD_HOST;
    host[hn++] = *p;
  }
  host[hn] = 0;
  if (hn == 0) return URL_ERR_NO_HOST;

  /* ⑥ IP 字面量（含各种等价写法）一律拒绝。 */
  if (url_policy_host_is_ip(host)) return URL_ERR_IP_LITERAL;

  /* ⑦ 内网 / 保留名字（SSRF），**先于形状检查**。
   *
   *    ⚠️ 顺序在这里是有意义的：`localhost` 与 `router` 都**不含点**，
   *       会先被形状检查判成 `bad_host`。那样用户看到的是"域名格式不对"，
   *       而真实原因是"**不允许访问本机/内网**" —— 该改的东西完全不同
   *       （前者让人去改拼写，后者才让人明白这是**故意的**边界）。
   *       ⇒ 更具体的判定**放在前面**。 */
  if (url_policy_host_is_internal(host)) return URL_ERR_INTERNAL_HOST;

  /* ⑧ 主机名形状（含"至少两段"）。 */
  if (!host_shape_ok(host)) return URL_ERR_BAD_HOST;

  /* ⑨ 白名单（非空才检查）。**精确比对。** */
  if (allow_count > 0 && !url_policy_host_in_list(host, allow, allow_count)) {
    return URL_ERR_NOT_ALLOWED;
  }

  /* ⑩ 归一化输出（小写）。**严格截断到 cap-1 并补 0。** */
  if (out_host && host_cap) {
    size_t i = 0;
    for (; i + 1 < host_cap && host[i]; ++i) out_host[i] = lower(host[i]);
    out_host[i] = 0;
  }
  return URL_OK;
}
