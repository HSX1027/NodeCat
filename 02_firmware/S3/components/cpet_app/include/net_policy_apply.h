/**
 * @file net_policy_apply.h
 * @brief 把配置解析结果**折叠成 `url_policy_check()` 需要的那两个参数**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么要单独一层（而不是让 `media_fetch` 直接读配置）
 * ══════════════════════════════════════════════════════════════════════════
 * `media_fetch` 里那行调用是：
 *
 *     url_policy_check(url, allow, allow_count, host, sizeof(host));
 *
 * 而 `allow` 需要**一个指向指针数组的指针**。配置结构里存的是
 * `char hosts[N][LEN]` —— 二维数组，**不是**指针数组。
 * 把它喂给 `url_policy_check` 需要先摊平成指针数组。
 *
 * 🔴 **这正是容易出致命错的地方**：如果摊平用的临时数组在函数返回后失效，
 *    调用方拿到的是**野指针**，而 `url_policy_host_in_list()` 会拿它去
 *    `strcmp` —— 越界读，症状是随机的崩溃或"白名单偶尔失效"。
 *    ⇒ 所以摊平结果**必须由调用方持有**，本函数只负责填。
 *
 * 另外一个不显然的点：**`enabled == 0` 时 `allow_count` 必须为 0** ——
 * 否则"没配白名单"会被当成"白名单是这几条"，而 `url_policy` 的语义是
 * `allow_count == 0` 表示"不限定主机"。两者混淆会让默认行为变成
 * "只允许配置文件里那几条"，而用户根本没写过配置文件。
 */
#ifndef NET_POLICY_APPLY_H
#define NET_POLICY_APPLY_H

#include <stdint.h>
#include <stddef.h>
#include "net_policy_config.h"
#include "url_policy.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 摊平后的白名单视图。**调用方必须持有它直到用完**（见头文件说明）。 */
typedef struct {
  const char* ptrs[NET_POLICY_MAX_HOSTS];
  int         count;
} net_policy_view_t;

/**
 * @brief 由配置填充一个**调用方持有的**视图。
 *
 * @param cfg 已解析的配置
 * @param view 输出（**必须由调用方持有**）
 * @return 视图里实际的主机条数（`enabled == 0` 时为 0）
 *
 * ⚠️ 返回 0 有**两种**含义，调用方要分清：
 *    · `cfg->enabled == 0`      -> 用户没启用（或不限定主机）
 *    · `cfg->enabled == 1` 但 `host_count == 0` —— 这种组合**不会出现**，
 *      因为 `net_policy_config_parse()` 只在两者同时满足时才置 `enabled = 1`。
 */
int net_policy_view_fill(const net_policy_config_t* cfg, net_policy_view_t* view);

#ifdef __cplusplus
}
#endif

#endif /* NET_POLICY_APPLY_H */
