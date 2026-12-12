/**
 * @file url_policy.h
 * @brief **AI 自己写的程序能取什么 URL** —— 出站网络的策略防火墙。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要它（这是本项目**唯一**由 AI 完全控制的出站口）
 * ══════════════════════════════════════════════════════════════════════════
 * `download` 动词的 URL 参数**完全由 AI 生成**，而它一路往下传：
 *
 *   AI blob → sandbox `OP_DOWNLOAD` → `hal.media_fetch()`
 *          → `media_downloader` → HSPI → PICO `pico_net_dl_begin()`
 *          → `esp_http_client` → **用户的网络**
 *
 * v0.8.70 之前，**这条路上没有任何一处校验 URL**（全仓库搜不到）。
 * ⇒ 后果分三类，都真实存在：
 *
 *  ① **外泄**：AI 可以把 `mem_rd` 读到的内容拼进 URL 的 query 里发出去。
 *     这是一条**由用户自己的设备发起**的外发通道，防火墙不会拦。
 *  ② **SSRF / 内网探测**：`http://192.168.1.1/...`、`http://router.local/`、
 *     `http://127.0.0.1:8080/` —— 宠物变成了用户内网的探测器。
 *     内网设备的接口**普遍不做鉴权**（这正是不该让它去碰的原因）。
 *  ③ **降级与畸形**：`http://`（明文）让人在中途改内容；
 *     超长 URL、含控制字符的 URL 则是解析器分歧的来源。
 *
 * ⚠️ 这与"AI 能不能自己写程序"**不冲突**。沙盒给的是**能力面**，
 *    而"能对哪里说话"是**边界**。一个连宿主网络边界都不设的自编程系统，
 *    等于把用户的网络当成了自己的。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 设计上最容易写错的一点：主机名**只能精确比对**
 * ══════════════════════════════════════════════════════════════════════════
 * 白名单**绝不能**用子串、后缀或 `contains` 来判断。这两个都是经典绕过：
 *
 *   · `https://good.com.evil.com/x`  —— 后缀匹配 `good.com` 会**通过**，
 *     而真实主机是 `evil.com`（DNS 从左往右收窄）：
 *   · `https://evil.com@good.com/x`  —— `userinfo@host` 形式。
 *     **人看到的是 `evil.com`，而 HTTP 客户端连的是 `good.com`。**
 *
 * ⇒ 本模块的规则：
 *   · **拒绝** URL 里出现 `@`（本设备没有任何需要凭据的下载场景）；
 *   · 白名单用**逐字符相等的完整主机名**比对，且大小写归一。
 * 这两条各有专门的用例，并且都做过扰动验证（见 T47）。
 */
#ifndef URL_POLICY_H
#define URL_POLICY_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 判定结果。**细分到调用方能告诉用户该改什么**。 */
typedef enum {
  URL_OK = 0,
  URL_ERR_NULL,
  URL_ERR_EMPTY,
  URL_ERR_TOO_LONG,        /**< 超过 URL_POLICY_MAX_LEN */
  URL_ERR_NOT_HTTPS,       /**< 不是 https://（明文一律拒绝）*/
  URL_ERR_BAD_CHARS,       /**< 含控制字符 / 空格 / 非 ASCII */
  URL_ERR_NO_HOST,         /**< `https://` 之后没有主机名 */
  URL_ERR_USERINFO,        /**< 含 `@`（userinfo@host 是经典欺骗形态）*/
  URL_ERR_FRAGMENT,        /**< 含 `#`（对下载无意义，且是解析器分歧点）*/
  URL_ERR_BAD_HOST,        /**< 主机名不是合法域名（含 IP 字面量）*/
  URL_ERR_INTERNAL_HOST,   /**< 内网/本机名字（localhost / .local / 私有域）*/
  URL_ERR_IP_LITERAL,      /**< 直接写 IP（含 IPv6 方括号）*/
  URL_ERR_NOT_ALLOWED      /**< 不在白名单里（白名单非空时才可能）*/
} url_policy_status_t;

/** URL 长度上限。与 `dl_request` 的缓冲一致，留出余量。 */
#define URL_POLICY_MAX_LEN 768
/** 主机名长度上限（DNS 规定 253，这里更紧一点）。 */
#define URL_POLICY_MAX_HOST 128
/** 白名单最多几项。 */
#define URL_POLICY_MAX_ALLOW 16

const char* url_policy_status_name(url_policy_status_t s);

/**
 * @brief 校验一个 URL 是否**允许 AI 用它取数据**。
 *
 * @param url         待校验的 URL
 * @param allow       白名单（可为 nullptr = 空）
 * @param allow_count 白名单项数
 * @param out_host    输出：归一化（小写）后的主机名（可传 nullptr）
 * @param host_cap    `out_host` 容量
 * @return `URL_OK` 或具体拒绝原因
 *
 * **白名单语义**：`allow_count == 0` 表示"不限定主机"，
 * 此时只做**结构校验**（HTTPS、非内网、非 IP、无 userinfo）。
 * `allow_count > 0` 时主机必须**精确命中**其中一项。
 *
 * ⚠️ 为什么允许"白名单为空"：本设备的下载能力是给用户自编程用的，
 *    出厂时**无法预知**用户要从哪个站取图。所以默认是**结构校验**，
 *    白名单是**用户可选收紧**的手段。这与"趋势图只来自固定白名单源"
 *    并不矛盾 —— 那是**内容来源**的收敛（`meme_trend_source`），
 *    这是**网络边界**，两者是不同的层。
 */
url_policy_status_t url_policy_check(const char* url,
                                     const char* const* allow, int allow_count,
                                     char* out_host, size_t host_cap);

/** 判断一个已经归一化的小写主机名是否属于白名单（内部用，也导出以便断言）。 */
int url_policy_host_in_list(const char* host, const char* const* allow, int allow_count);

/** 判断主机名是否"看起来是内网/本机"。导出以便单独断言。 */
int url_policy_host_is_internal(const char* host);

/** 判断主机名是否是 IP 字面量（v4 或 [v6]）。导出以便单独断言。 */
int url_policy_host_is_ip(const char* host);

#ifdef __cplusplus
}
#endif

#endif /* URL_POLICY_H */
