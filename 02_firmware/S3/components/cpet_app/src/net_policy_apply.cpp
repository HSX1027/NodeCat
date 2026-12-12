/**
 * @file net_policy_apply.cpp
 * @brief 配置 -> `url_policy` 参数的摊平。理由见头文件。
 */
#include "net_policy_apply.h"

int net_policy_view_fill(const net_policy_config_t* cfg, net_policy_view_t* view) {
  if (!view) return 0;
  for (int i = 0; i < NET_POLICY_MAX_HOSTS; ++i) view->ptrs[i] = nullptr;
  view->count = 0;
  if (!cfg) return 0;

  /* 🔴 **不启用时必须是"不限定"，而不是"名单为空"。**
   *
   *    `url_policy_check()` 的语义：`allow_count == 0` = 不限定主机。
   *    所以没启用时把 count 留 0 是**对的**；但如果反过来，
   *    在"没启用"时仍把 hosts 填进去，默认行为就会变成
   *    "只允许配置文件里那几条" —— 而用户根本没写过配置文件。
   *    这两种混淆**不会报错**，只会让默认行为悄悄变严/变松。 */
  if (!cfg->enabled) return 0;

  /* 摊平：只填前 host_count 项（不是整个数组）。
   * 越界读的源头就是"填多了"或"数多了"。 */
  int n = cfg->host_count;
  if (n < 0) n = 0;
  if (n > NET_POLICY_MAX_HOSTS) n = NET_POLICY_MAX_HOSTS;
  for (int i = 0; i < n; ++i) view->ptrs[i] = cfg->hosts[i];
  view->count = n;
  return n;
}
