/**
 * @file test_net_policy_apply.cpp
 * @brief 配置 -> `url_policy` 参数的摊平（T48 第二部分）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这一层很小，但它连接的两端**语义容易混淆**，而混淆不会报错
 * ══════════════════════════════════════════════════════════════════════════
 * `url_policy_check()` 的契约是：
 *
 *     allow_count == 0  ->  **不限定主机**（只做结构校验）
 *     allow_count >  0  ->  主机必须精确命中其中一项
 *
 * 而"用户没配白名单"与"用户配了但名单是空的"**都**会得到 count == 0，
 * 于是**都**等于"不限定"。这是对的（默认就该宽松），
 * 但如果反过来在"没启用"时仍把 hosts 填进去，默认行为就会悄悄变成
 * "只允许配置文件里那几条" —— **而用户根本没写过配置文件**。
 *
 * 本文件钉住的就是这条边界，以及"摊平结果必须由调用方持有"这件事
 * （临时数组会让调用方拿到野指针）。
 */
#include <cstdio>
#include <cstring>

#include "net_policy_apply.h"
#include "net_policy_config.h"
#include "url_policy.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("=== 配置 -> url_policy 参数 ===\n\n");

  /* ---- 1. 未启用 -> count 必须是 0（= 不限定）---- */
  printf("[1] 未启用\n");
  {
    net_policy_config_t c;
    memset(&c, 0, sizeof(c));
    /* 故意塞进主机但 enabled = 0 —— 模拟"配了但没 enforce" */
    snprintf(c.hosts[0], sizeof(c.hosts[0]), "cdn.images.io");
    snprintf(c.hosts[1], sizeof(c.hosts[1]), "good.net");
    c.host_count = 2;
    c.enabled = 0;

    net_policy_view_t v;
    const int n = net_policy_view_fill(&c, &v);
    check(n == 0, "**未启用 -> count = 0（不限定主机）**");
    check(v.count == 0, "视图 count 也是 0");
    check(v.ptrs[0] == nullptr, "**未启用时不暴露任何主机指针**");

    /* 这一条是承重的：若上面填了指针，下面这个"任意公网主机"就会被拒 */
    char host[URL_POLICY_MAX_HOST + 1];
    const url_policy_status_t st =
        url_policy_check("https://anything-else.io/x", v.ptrs, v.count, host, sizeof(host));
    check(st == URL_OK,
          "**未启用时任意合法公网主机仍可通过**（默认行为没被悄悄收紧）");
  }

  /* ---- 2. 启用 -> 精确白名单生效 ---- */
  printf("\n[2] 已启用\n");
  {
    net_policy_config_t c;
    memset(&c, 0, sizeof(c));
    snprintf(c.hosts[0], sizeof(c.hosts[0]), "cdn.images.io");
    snprintf(c.hosts[1], sizeof(c.hosts[1]), "good.net");
    c.host_count = 2;
    c.enabled = 1;

    net_policy_view_t v;
    const int n = net_policy_view_fill(&c, &v);
    check(n == 2, "count = 2");
    check(v.ptrs[0] != nullptr && strcmp(v.ptrs[0], "cdn.images.io") == 0, "第 1 项指向配置里的字符串");
    check(v.ptrs[1] != nullptr && strcmp(v.ptrs[1], "good.net") == 0, "第 2 项指向配置里的字符串");
    check(v.ptrs[2] == nullptr, "**第 3 项被清空**（数多了会越界读）");

    char host[URL_POLICY_MAX_HOST + 1];
    check(url_policy_check("https://cdn.images.io/a.jpg", v.ptrs, v.count, host, sizeof(host))
          == URL_OK, "名单内主机通过");
    check(url_policy_check("https://good.net/a.jpg", v.ptrs, v.count, host, sizeof(host))
          == URL_OK, "名单内第二台通过");
    check(url_policy_check("https://evil.io/a.jpg", v.ptrs, v.count, host, sizeof(host))
          == URL_ERR_NOT_ALLOWED, "**名单外主机被拒**（白名单真的生效）");
    check(url_policy_check("https://cdn.images.io.evil.io/a.jpg", v.ptrs, v.count, host, sizeof(host))
          == URL_ERR_NOT_ALLOWED, "**后缀包含不被当成命中**（承接 T47 的那条）");
  }

  /* ---- 3. 摊平结果必须**由调用方持有** ---- */
  printf("\n[3] 生命周期\n");
  {
    /* 用一个**外层作用域**的视图，跨作用域使用 —— 模拟调用方持有。
     * 如果实现用的是函数内临时数组，下面这次读取会拿到失效内存。 */
    net_policy_config_t c;
    memset(&c, 0, sizeof(c));
    snprintf(c.hosts[0], sizeof(c.hosts[0]), "cdn.images.io");
    c.host_count = 1;
    c.enabled = 1;

    net_policy_view_t outer;
    net_policy_view_fill(&c, &outer);
    /* 让一个无关的深调用覆盖栈 —— 临时数组的实现会在这里被踩坏 */
    {
      char noise[4096];
      memset(noise, 0x5A, sizeof(noise));
      net_policy_view_t v2;
      net_policy_view_fill(&c, &v2);
      (void)noise;
    }
    char host[URL_POLICY_MAX_HOST + 1];
    const url_policy_status_t st =
        url_policy_check("https://cdn.images.io/x", outer.ptrs, outer.count, host, sizeof(host));
    printf("       [info] 跨作用域后 -> %s host=%s\n", url_policy_status_name(st), host);
    check(st == URL_OK, "**跨作用域仍可安全使用**（视图由调用方持有，不是临时数组）");
    check(strcmp(host, "cdn.images.io") == 0, "主机名仍正确（没被栈复用踩坏）");
  }

  /* ---- 4. 边界 ---- */
  printf("\n[4] 边界\n");
  {
    net_policy_view_t v;
    check(net_policy_view_fill(nullptr, &v) == 0, "cfg=nullptr -> 0");
    check(v.count == 0 && v.ptrs[0] == nullptr, "cfg=nullptr 时视图被清空");
    net_policy_config_t c;
    memset(&c, 0, sizeof(c));
    c.enabled = 1;
    c.host_count = -3;                /* 非法值 */
    check(net_policy_view_fill(&c, &v) == 0, "**负的 host_count -> 0**（不当成大数）");
    c.host_count = NET_POLICY_MAX_HOSTS + 5;   /* 超出上限 */
    const int n2 = net_policy_view_fill(&c, &v);
    check(n2 == NET_POLICY_MAX_HOSTS, "**超过上限时夹到上限**（不越界写 ptrs）");
    check(net_policy_view_fill(&c, nullptr) == 0, "view=nullptr -> 0");
  }

  /* ---- 5. 与 T48 第一部分串起来：坏配置的端到端语义 ---- */
  printf("\n[5] 端到端：坏配置的最终效果\n");
  {
    /* 配了 enforce 但主机全非法 -> 解析给 enabled=0 -> 视图 count=0
     * -> 任意合法公网主机仍可通过（**策略没被放宽也没被误收紧**）。
     * 用户能从 rejects_seen 看出"我配了但没生效"。 */
    const char* json = "{\"enforce\":true,\"allow_hosts\":[\"192.168.1.1\",\"router.local\"]}";
    net_policy_config_t c;
    const net_cfg_status_t st = net_policy_config_parse(json, strlen(json), &c);
    check(st == NET_CFG_OK, "配置解析成功（语法没错）");
    check(c.enabled == 0, "但全非法 -> 未启用");
    check(c.rejects_seen == 2, "**两条丢弃都被记下**（用户能看出自己配了）");

    net_policy_view_t v;
    net_policy_view_fill(&c, &v);
    check(v.count == 0, "视图为空 = 不限定主机");
    char host[URL_POLICY_MAX_HOST + 1];
    /* 🔴 这里**必须是 OK**：用户的本意是"限定"，配错了的结果是"没限定"，
     *    而不是"谁都不许"。若这里变成 NOT_ALLOWED，下载功能就整个失效了。 */
    check(url_policy_check("https://cdn.images.io/x", v.ptrs, v.count, host, sizeof(host))
          == URL_OK,
          "**配错不等于关闭功能**（结果是\"没用白名单\"而不是\"谁都不许\"）");

    /* 对比：正确配置会把名单外主机挡住 */
    const char* ok_json = "{\"enforce\":true,\"allow_hosts\":[\"cdn.images.io\"]}";
    net_policy_config_t c2;
    net_policy_config_parse(ok_json, strlen(ok_json), &c2);
    net_policy_view_t v2;
    net_policy_view_fill(&c2, &v2);
    check(url_policy_check("https://evil.io/x", v2.ptrs, v2.count, host, sizeof(host))
          == URL_ERR_NOT_ALLOWED, "正确配置 -> 名单外被拒（对照）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
