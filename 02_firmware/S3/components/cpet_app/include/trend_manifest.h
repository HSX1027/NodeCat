/**
 * @file trend_manifest.h
 * @brief **热梗清单**：从一份 JSON 里读出一批"路径 -> URL"的绑定，并逐条校验。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这是"从哪里下"那一问的答案（v0.8.70/71/72 都把它留在了未做里）
 * ══════════════════════════════════════════════════════════════════════════
 * 之前三段已经把"下到哪"这条路铺好了：
 *   · `meme_fetch` 从**索引**取路径（v0.8.70）——决定下到哪；
 *   · `url_policy` 校验出站 URL（v0.8.71）——决定能对谁说话；
 *   · `net.json` 让用户收紧主机（v0.8.72）。
 *
 * **而"URL 从哪来"一直是空的** —— AI 得自己编一个 URL，
 * 那既不可靠（它不知道最近有什么梗）也不是我们想要的（等于让它自由访问网络）。
 *
 * 本模块读一份**清单**，把"哪个文件该从哪个 URL 下"这件事变成**数据**，
 * 于是它可以被更新、被审计、被限制在一批固定的来源里。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 三条安全性质（每一条都是"宁可少要，不可多给"）
 * ══════════════════════════════════════════════════════════════════════════
 * ① **清单是外部数据，不是可执行指令。** 它只能表达"路径 <- URL"，
 *    不能表达任何动作。任何解析不出来的条目**整条丢弃**，不做猜测。
 *
 * ② **每个 URL 都必须过 `url_policy`。** 清单本身也可能被污染
 *    （它从网上下载），所以**在清单这一层再挡一次**：
 *    明文、IP、内网、userinfo 一律丢。白名单非空时还必须命中白名单。
 *    这与"下载时还会再校验一次"**不是重复** —— 那是纵深，
 *    而这里是**在数据进入系统之前**就把它拦掉。
 *
 * ③ 🔴 **只接受索引里真实存在的 `builtin = 0` 条目。**
 *    清单写了一个索引里没有的路径，就等于往卡上写一个
 *    **永远显示不出来的文件**（v0.8.67 记过同一类问题）。
 *    而 `builtin = 1` 的内置素材**绝不允许被覆盖** —— 覆盖不可逆。
 *    ⇒ 不是"下完再检查"，而是**在清单解析阶段就对照索引筛掉**。
 *
 * ⚠️ 与"用户自己写配置"的区别：`net.json` 是**用户的**，
 *    而清单是**我们/上游给的**。所以对清单要**更不信任**。
 */
#ifndef TREND_MANIFEST_H
#define TREND_MANIFEST_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 一份清单最多接受几条绑定。 */
#define TREND_MAX_ITEMS 16
/** 单个 URL 最长。 */
#define TREND_MAX_URL   768

/**
 * 单条卡片路径最长。
 *
 * 🔴 为什么必须**显式设限**，而不是"照着 `TREND_MAX_URL` 给足 768"：
 *
 *    我第一版正是给了 768（与 `url` 同源），理由是"来源同为 769 字节的字段"。
 *    那个理由本身成立，但**代价是真的**：`trend_manifest_t` 里有
 *    `items[16]` 与 `rejects[8]` 两个数组，各长 768-96=672 字节/条 ⇒
 *    静态 DRAM 直接多出约 16 KB。
 *    实测：S3 目标的 `dram0_0_seg` **本来就溢出 205 KB**（见版本记录），
 *    再多吃 16 KB 是往伤口上撒盐。
 *
 * ⇒ 取 128：真实卡片路径形如 `media/image/100_trend1.jpg`（约 28 字节），
 *    128 留了 4 倍余量；**超出即拒绝**（`parse_item` 返回 0 ⇒ 该条记
 *    `TREND_ERR_BAD_ITEM`），而不是静默截断。
 *    "宁可明确拒绝，不要静默截断" —— 这也是本模块 `image_png.h` 已立的约定。
 *
 * ⚠️ 若将来真的需要更长路径，**先解决 DRAM 问题**再调大，
 *    别再把静态数组当无限资源用。
 */
#define TREND_MAX_PATH  128

typedef enum {
  TREND_OK = 0,
  TREND_ERR_NULL,
  TREND_ERR_EMPTY,
  TREND_ERR_NOT_JSON,        /**< 顶层不是 JSON 对象 */
  TREND_ERR_NO_ITEMS,        /**< `items` 缺失 / 不是数组 */
  TREND_ERR_BAD_ITEM,        /**< 条目不是对象 */
  TREND_ERR_TOO_MANY         /**< 条数超过上限 */
} trend_status_t;

const char* trend_status_name(trend_status_t s);

/** 一条被丢弃的条目及原因（诊断用；**调用方应当报出来**）。 */
typedef struct {
  char    path[TREND_MAX_PATH];
  uint8_t reason;            /**< 见 `trend_reject_t` */
} trend_reject_t;

typedef enum {
  TREND_REJECT_NO_PATH      = 1,  /**< 缺 `path` 或 `url` */
  TREND_REJECT_UNKNOWN_PATH = 2,  /**< 索引里没有这个路径 */
  TREND_REJECT_BUILTIN      = 3,  /**< 命中的是内置素材（**不可覆盖**）*/
  TREND_REJECT_URL          = 4,  /**< URL 未通过 `url_policy` */
  TREND_REJECT_DUP          = 5   /**< 同一路径出现两次 */
} trend_reject_reason_t;

/** 一条被接受的绑定。 */
typedef struct {
  char path[TREND_MAX_PATH]; /**< 卡片相对路径（**必须是索引里存在的**）*/
  char url[TREND_MAX_URL + 1];
} trend_item_t;

typedef struct {
  trend_item_t items[TREND_MAX_ITEMS];
  int          count;
  int          rejects_seen;
  trend_reject_t rejects[8];
  int          rejects_recorded;
} trend_manifest_t;

/**
 * @brief 解析并**逐条校验**一份热梗清单。
 *
 * @param json, len 清单文本
 * @param allow     出站主机白名单（可 nullptr = 空；语义同 `url_policy`）
 * @param allow_count 白名单项数
 * @param out       结果
 *
 * 期望形态：
 * @code
 * { "items": [ { "path": "media/image/100_trend1.jpg",
 *                "url":  "https://cdn.images.io/a.jpg" } ] }
 * @endcode
 *
 * **条目级失败不牵连整体**：一条坏的就丢一条，其余照收。
 * 全部被丢时返回 `TREND_OK` 但 `count == 0` ——
 * 由调用方按 `rejects_seen` 判断"清单本身有问题"还是"清单是空的"。
 */
trend_status_t trend_manifest_parse(const char* json, size_t len,
                                    const char* const* allow, int allow_count,
                                    trend_manifest_t* out);

/**
 * @brief 在**已解析的**清单里按路径找 URL。
 * @return 找到返回 URL 指针（指向 `m` 内部，**调用方不得释放**）；否则 nullptr。
 */
const char* trend_manifest_lookup(const trend_manifest_t* m, const char* path);

#ifdef __cplusplus
}
#endif

#endif /* TREND_MANIFEST_H */
