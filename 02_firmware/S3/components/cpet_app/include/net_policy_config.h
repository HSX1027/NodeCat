/**
 * @file net_policy_config.h
 * @brief **用户可配置的出站主机白名单**：从卡上的 `settings/net.json` 读入并校验。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要这一份配置（v0.8.71 留下的话）
 * ══════════════════════════════════════════════════════════════════════════
 * v0.8.71 给 AI 自编程装了网络边界（`url_policy`），但那条策略**默认只做
 * 结构校验** —— 它挡掉明文、IP、内网、userinfo，而**不限定具体主机**。
 * 当时写明的理由是：本设备的下载能力是给用户自编程用的，
 * 出厂时**无法预知**用户要从哪个站取图。
 *
 * 而"不限定主机"意味着**边界只挡了一半**：AI 仍然可以往任意公网主机
 * 发请求（把读到的内容拼进 query 就能外泄）。本轮补上后半句：
 * **用户可以把允许的主机写死。**
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 为什么是"卡上的文件"而不是"编译进固件"
 * ══════════════════════════════════════════════════════════════════════════
 * 白名单是**用户的东西**：他要换一个图床，不该需要重新编译刷机。
 * 卡是用户能改的那一层，所以配置放卡上。
 *
 * ⚠️ **代价如实记账**：卡上文件**也在攻击面里**。但能把文件写到卡上的人
 *    已经有物理接触，他直接改 AI 的程序 blob 更省事 ——
 *    所以这不是新增的信任边界，只是**多了一个配置入口**。
 *    真正要防的是**误配置把策略整个关掉**，见下面第 ③④ 条。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 三条刻意的设计（都是"失败方向"的选择）
 * ══════════════════════════════════════════════════════════════════════════
 * ① **主机名逐条校验，非法项整条丢弃**（不是整份丢弃）。
 *    写错一个主机名不该让用户其他的配置失效 —— 但**必须报出**是哪一条。
 *
 * ② **重复项去重**，保持首次出现的顺序（便于日志对照用户的文件）。
 *
 * ③ 🔴 **`enabled` 缺失或非法时 = 不启用**（保持 v0.8.71 的默认行为），
 *    而**不是**"parsing 失败就当成空白名单"。
 *    这两种写法**结果一样**（空白名单也是不限定），但**含义相反**：
 *    前者是"用户没配"，后者是"用户配了但坏了"。**必须区分**，
 *    否则用户改错一个字符，会以为自己的白名单生效了而其实没有。
 *    ⇒ 解析结果里带 `parse_error`，让调用方能**明确告诉用户**。
 *
 * ④ **绝不因为解析失败而"放宽"策略**。解析器只返回数据，
 *    是否启用由调用方按 `enabled` 决定 —— 没有"出错就放行"这条路径。
 */
#ifndef NET_POLICY_CONFIG_H
#define NET_POLICY_CONFIG_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 配置里最多几台主机（与 `URL_POLICY_MAX_ALLOW` 同量级）。 */
#define NET_POLICY_MAX_HOSTS 16
/** 单个主机名最长。 */
#define NET_POLICY_HOST_LEN 128



/** 一条被丢弃的主机名及原因（诊断用；**调用方应当报给用户**）。 */
typedef struct {
  char    text[NET_POLICY_HOST_LEN + 1];  /**< 原始文本（截断） */
  uint8_t reason;                          /**< 见 `net_cfg_reject_t` */
} net_cfg_reject_t;

/* ⚠️ 这两个枚举**共享同一个 0 值**（`NET_CFG_OK`），所以合并成一份声明。
 *    在 C 里枚举常量共享命名空间，重复定义同名常量会直接编译失败 ——
 *    而"成功"对两者本来就是同一个意思（一条主机没问题 / 一份配置没问题）。 */
typedef enum {
  NET_CFG_OK = 0,             /**< 通过（主机合法 / 配置解析成功）*/
  /* —— 配置整体的问题 —— */
  NET_CFG_ERR_NULL,
  NET_CFG_ERR_NOT_JSON,
  NET_CFG_ERR_NOT_OBJECT,
  NET_CFG_ERR_BAD_TYPE,
  NET_CFG_ERR_TOO_MANY,
  /* —— 单条主机被丢弃的原因 —— */
  NET_CFG_REJECT_SHAPE,       /**< 不是合法域名（非 ASCII/空标签/单标签…）*/
  NET_CFG_REJECT_DUP,         /**< 与前面重复 */
  NET_CFG_REJECT_EMPTY,       /**< 空串 */
  NET_CFG_REJECT_INTERNAL     /**< 内网/保留名字（不该出现在白名单里）*/
} net_cfg_status_t;

/** 与 `net_cfg_status_t` 同域：单条主机的判定结果就是它的子集。 */
typedef net_cfg_status_t net_cfg_reject_reason_t;

const char* net_cfg_status_name(net_cfg_status_t s);

typedef struct {
  int   enabled;                 /**< 白名单是否生效（默认 0） */
  char  hosts[NET_POLICY_MAX_HOSTS][NET_POLICY_HOST_LEN + 1];
  int   host_count;
  int   rejects_seen;            /**< 被丢弃的条数（>= 记录下来的） */
  net_cfg_reject_t rejects[8];   /**< 最多记 8 条，够用户定位问题 */
  int   rejects_recorded;
} net_policy_config_t;

/**
 * @brief 解析 `settings/net.json` 的文本。
 *
 * 期望形态（**字段都可选**）：
 * @code
 * { "allow_hosts": ["cdn.images.io", "api.deepseek.com"], "enforce": true }
 * @endcode
 *
 * `enforce` 缺省为 **false**（= 不限定主机，与 v0.8.71 一致）。
 * 只有 `enforce` 为 true 且至少解析出**一条**主机时，白名单才生效 ——
 * **`enforce=true` 而主机全被丢弃时，结果是"不启用"而不是"空名单"**，
 * 因为空名单的语义是"谁都不许"，会让下载功能整个失效，
 * 而用户的本意显然不是那个。调用方应当从 `host_count == 0` 与
 * `rejects_seen > 0` 看出"你配了但没一条能用"。
 */
net_cfg_status_t net_policy_config_parse(const char* json, size_t len,
                                         net_policy_config_t* out);

/**
 * @brief 校验一个**白名单主机名**（比 `url_policy` 更严：不接受 IP/内网/单标签）。
 *
 * 单独导出是为了让"什么算合法主机名"这件事**只有一处定义**，
 * 并且能被逐项断言（T48）。
 */
net_cfg_reject_reason_t net_cfg_check_host(const char* host);

#ifdef __cplusplus
}
#endif

#endif /* NET_POLICY_CONFIG_H */
