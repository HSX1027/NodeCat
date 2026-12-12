#ifndef TREND_HINT_H
#define TREND_HINT_H

/**
 * @file trend_hint.h
 * @brief 解析 `trend:<情绪>[:<标签>]` 选择器 —— 纯字符串逻辑，宿主可测。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么抽它：错误信息**指错了地方**
 * ══════════════════════════════════════════════════════════════════════════
 * 这段原来是 `hal_bridge.cpp` 里 `resolve_trend_hint()` 的前半段（main 侧 ⇒ 零断言），
 * 而它把**三种完全不同的失败**混成同一个 `false`：
 *
 * | 实际原因 | 该改什么 |
 * |---|---|
 * | 语法不对（`tren:excited`、`trend:`、冒号后为空）| 改**选择器写法** |
 * | 情绪/标签**名字**不认识 | 改**名字拼写**，并去看有哪些可用名字 |
 * | 情绪认识、但**索引里没有**可下载条目 | 改**素材索引**（不是选择器！）|
 *
 * 原实现对外只回一个 `false`，调用方（AI 契约）分不清这三种 ⇒
 * **报错指错方向**，而这正是本项目反复记过的形状。
 *
 * ⇒ 本模块把前两种分开（`NO_PREFIX` / `EMPTY_MOOD` / `MOOD_TOO_LONG`），
 *    并把"名字不认识"留给调用方 —— 因为**名字表不在本模块里**
 *    （`meme_mood_from_name` 在 `meme_fetch`，本模块刻意不依赖它，才能纯逻辑测试）。
 *
 * ⚠️ 第三种（索引里没有）由 `meme_fetch_resolve()` 报，不属于本模块。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 一条**静默截断**：情绪名限长 31 字节
 * ══════════════════════════════════════════════════════════════════════════
 * 原实现 `char mood_name[32]` + `if (mn >= sizeof(mood_name)) return false;` ——
 * 这一条**是对的**（拒绝而不是截断），但它把"太长"和"不认识"混在同一个 `false` 里。
 * 本模块给它一个**自己的状态码**，于是"选择器写太长"与"名字写错"不再互相掩盖。
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 情绪名缓冲区上限（含结尾 NUL）。 */
#define TREND_HINT_MOOD_CAP  32
/** 标签名缓冲区上限（含结尾 NUL）。 */
#define TREND_HINT_TAG_CAP   64

/** 解析结果。**每一种失败都有自己的码** —— 这是本模块存在的主要理由。 */
typedef enum {
  TREND_HINT_OK = 0,        /**< 解析成功；mood/tag 已填好 */
  TREND_HINT_NO_PREFIX,     /**< 不是 `trend:` 开头（**正常用法**，调用方当作"不是选择器"）*/
  TREND_HINT_EMPTY_MOOD,    /**< `trend:` 后面为空，或紧跟冒号（`trend::x`）*/
  TREND_HINT_MOOD_TOO_LONG, /**< 情绪名超过 `TREND_HINT_MOOD_CAP - 1` 字节 */
} trend_hint_status_t;

/** 供日志/断言用的名字。 */
const char* trend_hint_status_name(trend_hint_status_t s);

typedef struct {
  char mood[TREND_HINT_MOOD_CAP];
  /** 标签名；总是 NUL 结尾。**可能被截断** —— 见 `tag_truncated`。 */
  char tag[TREND_HINT_TAG_CAP];
  /** 1 = 选择器带了标签（`trend:a:b`）；0 = 只有情绪（`trend:a`）。 */
  int  has_tag;
  /**
   * 1 = `tag` 因超长**被截断**。
   *
   * 🔴 这个标志是**必要的**，不是装饰。`snprintf` 截断之后，
   *    `tag` 可能**恰好**变成一个**别的、合法的**标签名，
   *    于是选择器会**静默地下到另一类图**上（见 T76 的那条断言）。
   *    原实现用 `snprintf` 截断而**不报告**，调用方于是无法区分
   *    "用户真写了这个名字"与"名字被我们改短了"。
   */
  int  tag_truncated;
} trend_hint_t;

/**
 * @brief 解析选择器。
 *
 * @param hint 形如 `trend:excited` 或 `trend:excited:funny`；可为 NULL。
 * @param out  输出；**成功时** mood 非空。
 */
trend_hint_status_t trend_hint_parse(const char* hint, trend_hint_t* out);

#ifdef __cplusplus
}
#endif

#endif /* TREND_HINT_H */
