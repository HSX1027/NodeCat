/**
 * @file test_url_policy.cpp
 * @brief 出站 URL 策略的宿主机测试（T47）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这是**安全边界**代码，所以用例的主体是**攻击形态**而不是正常形态
 * ══════════════════════════════════════════════════════════════════════════
 * "合法 URL 通过"这种断言几乎没有价值 —— 它很容易写对。
 * 有价值的是**每一个已知绕过手法都必须被拒**，并且**拒的是具体那一种**
 * （错误名字不同，用户要改的东西不同）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 三条承重的判定，每一条都对应一类真实的绕过
 * ══════════════════════════════════════════════════════════════════════════
 * ① **`userinfo@host`**：`https://good.com@evil.com/x`
 *    人看到 good.com，HTTP 客户端连 evil.com（`@` 之后才是主机）。
 *    ⇒ 一律拒绝含 `@` 的 URL。
 *
 * ② **后缀匹配白名单**：`https://good.com.evil.com/x`
 *    以 `good.com` 结尾，但 DNS 从左往右收窄 ⇒ 真实主机是 **evil.com**。
 *    ⇒ 白名单**逐字符精确比对**，绝不子串/后缀。
 *    本文件专门放了一条"如果我改成后缀匹配，这条会红"的用例。
 *
 * ③ **IP 字面量的等价写法**：`127.0.0.1` / `2130706433` / `0x7f000001` /
 *    `0177.0.0.1` / `[::1]` —— 不同解析器接受程度不同。
 *    ⇒ 只放**含字母的真正域名**，纯数字/点分形式一律拒。
 *
 * ⚠️ 还有一条**不被注意但同样致命**的：URL 里的 `\r` / `\n`。
 *    它们是**请求头注入**（把一个请求拆成两个）的经典原料。
 *    测试里用真实字节构造，而不是靠"看起来像"。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "url_policy.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/** 断言：该 URL 必须被拒，且**拒的原因正是** `want`。 */
static void reject(const char* url, url_policy_status_t want, const char* why,
                   const char* const* allow = nullptr, int n = 0) {
  char host[URL_POLICY_MAX_HOST + 1];
  const url_policy_status_t got = url_policy_check(url, allow, n, host, sizeof(host));
  if (got == want) {
    ++g_pass;
    printf("  PASS 拒绝(%s) %s\n", url_policy_status_name(want), why);
  } else {
    ++g_fail;
    printf("  FAIL 期望 %s 实得 %s —— %s\n     url=「%s」\n",
           url_policy_status_name(want), url_policy_status_name(got), why,
           url ? url : "(null)");
  }
}

/** 断言：该 URL 必须通过。 */
static void accept(const char* url, const char* why,
                   const char* const* allow = nullptr, int n = 0,
                   const char* want_host = nullptr) {
  char host[URL_POLICY_MAX_HOST + 1];
  const url_policy_status_t got = url_policy_check(url, allow, n, host, sizeof(host));
  if (got != URL_OK) {
    ++g_fail;
    printf("  FAIL 期望通过 实得 %s —— %s\n     url=「%s」\n",
           url_policy_status_name(got), why, url);
    return;
  }
  if (want_host && strcmp(host, want_host) != 0) {
    ++g_fail;
    printf("  FAIL 主机名归一化错：期望「%s」实得「%s」—— %s\n", want_host, host, why);
    return;
  }
  ++g_pass;
  printf("  PASS 通过 %s\n", why);
  if (want_host) printf("       [info] 主机归一为 %s\n", want_host);
}

int main() {
  printf("=== 出站 URL 策略（AI 自编程的网络边界）===\n\n");

  /* ---- 1. 正常形态必须能过（否则边界变成了牢笼）---- */
  printf("[1] 合法 URL\n");
  {
    accept("https://cdn.images.io/a.jpg", "普通 HTTPS 图片");
    accept("https://cdn.images.io/path/to/x.png?w=200", "带路径与 query");
    accept("https://CDN.IMAGES.IO/x", "大写主机名（应归一为小写）", nullptr, 0, "cdn.images.io");
    accept("https://api.deepseek.com/chat/completions", "真实用到的 API 端点");
    accept("https://a-b.c-d.io/x", "含连字符的标签");
  }

  /* ---- 2. 🔴 userinfo@host：经典欺骗形态 ---- */
  printf("\n[2] userinfo@host（人看到的与连到的不是一个主机）\n");
  {
    reject("https://good.com@evil.com/x", URL_ERR_USERINFO,
           "**`@` 之前是诱饵、之后才是真主机**");
    reject("https://user:pass@good.com/x", URL_ERR_USERINFO, "带凭据");
    reject("https://evil.com@good.net/x", URL_ERR_USERINFO, "反过来也一样拒");
  }

  /* ---- 3. 🔴 白名单必须精确比对（后缀匹配是绕过）---- */
  printf("\n[3] 白名单精确比对\n");
  {
    const char* allow[] = { "good.com", "cdn.good.com" };
    accept("https://good.com/a.jpg", "白名单内（精确）", allow, 2, "good.com");
    accept("https://cdn.good.com/a.jpg", "白名单内（子域已单列）", allow, 2, "cdn.good.com");
    reject("https://good.com.evil.com/a.jpg", URL_ERR_NOT_ALLOWED,
           "**后缀匹配的经典绕过**（真实主机 evil.com）", allow, 2);
    reject("https://evilgood.com/a.jpg", URL_ERR_NOT_ALLOWED,
           "**子串包含不是命中**（evilgood.com 含 good.com）", allow, 2);
    reject("https://notgood.com/a.jpg", URL_ERR_NOT_ALLOWED, "后缀不同", allow, 2);
    reject("https://xgood.com/a.jpg", URL_ERR_NOT_ALLOWED, "前缀不同", allow, 2);
    /* 大小写：白名单比对要归一，否则 `GOOD.COM` 会被拒而用户莫名其妙 */
    accept("https://GOOD.COM/a.jpg", "白名单比对不区分大小写", allow, 2, "good.com");

    /* 白名单为空 = 只做结构校验（默认行为） */
    accept("https://anything-else.org/a.jpg", "**白名单为空时不限定主机**");
  }

  /* ---- 4. 🔴 IP 字面量与内网（SSRF）---- */
  printf("\n[4] SSRF：IP 与内网名字\n");
  {
    reject("https://127.0.0.1/x", URL_ERR_IP_LITERAL, "回环 IPv4");
    reject("https://192.168.1.1/x", URL_ERR_IP_LITERAL, "私有网段");
    reject("https://10.0.0.1/x", URL_ERR_IP_LITERAL, "私有网段");
    reject("https://169.254.169.254/latest/meta-data/", URL_ERR_IP_LITERAL,
           "**云元数据服务**（经典 SSRF 目标，能拿到实例凭据）");
    reject("https://[::1]/x", URL_ERR_IP_LITERAL, "IPv6 回环");
    reject("https://[fe80::1]/x", URL_ERR_IP_LITERAL, "IPv6 链路本地");
    /* 等价写法 —— 不同解析器接受程度不同，所以一律拒绝 */
    reject("https://2130706433/x", URL_ERR_IP_LITERAL,
           "**127.0.0.1 的十进制写法**");
    reject("https://0x7f000001/x", URL_ERR_BAD_HOST, "十六进制写法");
    reject("https://0177.0.0.1/x", URL_ERR_IP_LITERAL, "八进制写法");

    reject("https://localhost/x", URL_ERR_INTERNAL_HOST, "localhost");
    reject("https://router.local/x", URL_ERR_INTERNAL_HOST,
           "**`.local` = mDNS，内网设备常见名字**");
    reject("https://nas.lan/x", URL_ERR_INTERNAL_HOST, "`.lan`");
    reject("https://printer.home/x", URL_ERR_INTERNAL_HOST, "`.home`");
    reject("https://x.internal/x", URL_ERR_INTERNAL_HOST, "`.internal`");
    reject("https://foo.corp/x", URL_ERR_INTERNAL_HOST, "`.corp`");
    reject("https://a.test/x", URL_ERR_INTERNAL_HOST, "`.test`（RFC 保留）");
    reject("https://router/x", URL_ERR_BAD_HOST,
           "**单标签主机名**（公网服务不会用单标签）");
  }

  /* ---- 5. 明文与畸形 ---- */
  printf("\n[5] 明文与畸形\n");
  {
    reject("http://example.org/a.jpg", URL_ERR_NOT_HTTPS,
           "**明文 HTTP 一律拒绝**（中途可被改内容）");
    reject("ftp://example.org/a", URL_ERR_NOT_HTTPS, "非 HTTP 协议");
    reject("file:///etc/passwd", URL_ERR_NOT_HTTPS, "**本地文件协议**");
    accept("HTTPS://cdn.images.io/x", "**大写 scheme 也接受**（归一后判定）", nullptr, 0, "cdn.images.io");
    reject("https://", URL_ERR_NOT_HTTPS, "只有 scheme（没有主机名可切）");
    reject("https:///path", URL_ERR_NO_HOST, "没有主机名");
    reject("", URL_ERR_EMPTY, "空串");
    reject(nullptr, URL_ERR_NULL, "nullptr");

    /* 🔴 控制字符 / 空格：请求头注入的原料 */
    reject("https://cdn.images.io/a\r\nHost: evil.com", URL_ERR_BAD_CHARS,
           "**CRLF 注入**（能把一个请求拆成两个）");
    reject("https://cdn.images.io/a\n/x", URL_ERR_BAD_CHARS, "裸换行");
    reject("https://cdn.images.io/a b.jpg", URL_ERR_BAD_CHARS, "空格");
    reject("https://cdn.images.io/\x7F", URL_ERR_BAD_CHARS, "DEL");
    reject("https://cdn.images.io/\xC3\xA9", URL_ERR_BAD_CHARS, "非 ASCII 字节");

    reject("https://cdn.images.io/a#frag", URL_ERR_FRAGMENT, "片段无意义且是分歧点");

    /* 超长 */
    {
      std::string long_url = "https://cdn.images.io/?q=";
      long_url.append(URL_POLICY_MAX_LEN, 'a');
      reject(long_url.c_str(), URL_ERR_TOO_LONG, "超长 URL");
    }

    /* 主机名形状 */
    reject("https://exa mple.io/x", URL_ERR_BAD_CHARS, "主机名里带空格（字符集先挡）");
    reject("https://a..b.io/x", URL_ERR_BAD_HOST, "空标签");
    reject("https://-a.io/x", URL_ERR_BAD_HOST, "标签以连字符开头");
    reject("https://a-.io/x", URL_ERR_BAD_HOST, "标签以连字符结尾");
    reject("https://.images.io/x", URL_ERR_BAD_HOST, "以点开头");
    reject("https://images.io./x", URL_ERR_BAD_HOST, "以点结尾");
  }

  /* ---- 6. 导出的小工具各自单独验（它们是最容易写错的判据）---- */
  printf("\n[6] host_is_ip / host_is_internal / host_in_list\n");
  {
    check(url_policy_host_is_ip("127.0.0.1") == 1, "is_ip 认 127.0.0.1");
    check(url_policy_host_is_ip("192.168.1.1") == 1, "is_ip 认 192.168.1.1");
    check(url_policy_host_is_ip("[::1]") == 1, "is_ip 认 [::1]");
    check(url_policy_host_is_ip("2130706433") == 1, "**is_ip 认纯数字主机**");
    check(url_policy_host_is_ip("images.io") == 0, "is_ip 不误判域名");
    check(url_policy_host_is_ip("a1.images.io") == 0, "is_ip 不误判含数字的域名");
    check(url_policy_host_is_ip(nullptr) == 0, "is_ip(nullptr) = 0");

    check(url_policy_host_is_internal("localhost") == 1, "internal 认 localhost");
    check(url_policy_host_is_internal("router.local") == 1, "internal 认 .local");
    check(url_policy_host_is_internal("") == 1, "**空主机名按 internal 处理**（保守）");
    check(url_policy_host_is_internal("example.org") == 1,
          "**example.org 是 RFC 保留域，按 internal 拒**");
    check(url_policy_host_is_internal("cdn.images.example") == 1, "其子域同样拒（.example 后缀）");
    check(url_policy_host_is_internal("api.deepseek.com") == 0, "真实域不误判");
    check(url_policy_host_is_internal("myhost.io") == 0, "普通域不误判");

    const char* allow[] = { "good.com" };
    check(url_policy_host_in_list("good.com", allow, 1) == 1, "list 精确命中");
    check(url_policy_host_in_list("GOOD.COM", allow, 1) == 1, "list 大小写归一");
    check(url_policy_host_in_list("good.com.evil.com", allow, 1) == 0,
          "**list 不做后缀匹配**");
    check(url_policy_host_in_list("evilgood.com", allow, 1) == 0,
          "**list 不做子串匹配**");
    check(url_policy_host_in_list("good.com", nullptr, 0) == 0, "空白名单 -> 不在列表");
  }

  /* ---- 7. 🔴 承重断言的扰动记录 ----
   *
   * 这一节**不做扰动**（那要改源码重编），而是把"若改成某种写法会怎样"
   * 写成**可执行的期望**：下面每一条都对应总纲里记的那个绕过手法。
   * 也就是说：**如果实现改成后缀匹配，第 3 节会红。** */
  printf("\n[7] 与总纲对应的三条承重判定\n");
  {
    /* ① userinfo */
    char host[URL_POLICY_MAX_HOST + 1];
    check(url_policy_check("https://good.com@evil.com/x", nullptr, 0, host, sizeof(host))
          == URL_ERR_USERINFO, "① userinfo 形态被拒（不是靠主机名解析绕过）");
    /* ② 后缀 */
    const char* wl[] = { "good.com" };
    check(url_policy_check("https://good.com.evil.com/x", wl, 1, host, sizeof(host))
          == URL_ERR_NOT_ALLOWED, "② 后缀包含不被当成命中");
    /* ③ IP 等价写法 */
    check(url_policy_check("https://2130706433/x", nullptr, 0, host, sizeof(host))
          == URL_ERR_IP_LITERAL, "③ 十进制 IP 被拒（不依赖解析器行为）");
  }

  /* ---- 8. out_host 缓冲纪律 ---- */
  printf("\n[8] out_host 缓冲\n");
  {
    char tiny[4];
    memset(tiny, 0x7F, sizeof(tiny));
    const url_policy_status_t st =
        url_policy_check("https://very-long-hostname.images.io/x", nullptr, 0, tiny, sizeof(tiny));
    printf("       [info] 容量 4 -> %s \"%s\"\n", url_policy_status_name(st), tiny);
    check(st == URL_OK, "小缓冲仍返回 OK");
    check(strlen(tiny) == sizeof(tiny) - 1, "**严格截断到 cap-1 且以 0 结尾**");
    /* 传 nullptr 不应崩 */
    check(url_policy_check("https://cdn.images.io/x", nullptr, 0, nullptr, 0) == URL_OK,
          "out_host=nullptr 可接受");
    /* 失败时 out_host 被清空（调用方不该拿到上一次的残留） */
    char h2[64];
    snprintf(h2, sizeof(h2), "leftover");
    url_policy_check("http://cdn.images.io/x", nullptr, 0, h2, sizeof(h2));
    check(h2[0] == 0, "**失败时清空 out_host**（不留残留）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
