/**
 * @file trend_hint.cpp
 * @brief `trend:<情绪>[:<标签>]` 选择器解析。理由见 trend_hint.h。
 */
#include "trend_hint.h"

#include <stdio.h>
#include <string.h>

static const char kPrefix[] = "trend:";

const char* trend_hint_status_name(trend_hint_status_t s) {
  switch (s) {
    case TREND_HINT_OK:             return "OK";
    case TREND_HINT_NO_PREFIX:      return "不是 trend: 选择器";
    case TREND_HINT_EMPTY_MOOD:     return "情绪名为空";
    case TREND_HINT_MOOD_TOO_LONG:  return "情绪名过长";
    default:                        return "?";
  }
}

trend_hint_status_t trend_hint_parse(const char* hint, trend_hint_t* out) {
  if (!out) return TREND_HINT_NO_PREFIX;
  memset(out, 0, sizeof(*out));

  if (!hint) return TREND_HINT_NO_PREFIX;
  /* ⚠️ 必须是**前缀**比较，不是"包含"。`xtrend:a` 不是选择器。 */
  if (strncmp(hint, kPrefix, sizeof(kPrefix) - 1) != 0) return TREND_HINT_NO_PREFIX;

  const char* rest = hint + (sizeof(kPrefix) - 1);
  const char* colon = strchr(rest, ':');

  /* ── 情绪名：**过长就拒绝**（不截断）──────────────────────────────────
   * ⚠️ 与标签的处理**刻意不同**（见下面）。理由：情绪是**必填**的，
   *    而且名字表很小；一个过长的情绪名**不可能**是合法名
   *    ⇒ 截断只会把"太长"伪装成"不认识"，反而指错方向。 */
  const size_t mn = colon ? (size_t)(colon - rest) : strlen(rest);
  if (mn == 0) return TREND_HINT_EMPTY_MOOD;
  if (mn >= sizeof(out->mood)) return TREND_HINT_MOOD_TOO_LONG;
  memcpy(out->mood, rest, mn);
  out->mood[mn] = '\0';

  /* ── 可选标签 ────────────────────────────────────────────────────────
   * ⚠️ `colon[1] == '\0'`（即 `trend:a:` 尾随冒号）**不算带标签** ——
   *    原实现就是 `if (colon && colon[1])`，保持等价。
   *    ⇒ `trend:a:` 与 `trend:a` 等价，而不是"标签为空所以失败"。 */
  if (colon && colon[1]) {
    const char* tag = colon + 1;
    const size_t tn = strlen(tag);
    out->has_tag = 1;
    if (tn >= sizeof(out->tag)) {
      /* 🔴 **截断并报告**。原实现用 snprintf 静默截断 —— 而截断后的串
       *    可能**恰好**是另一个合法标签名，于是选择器会静默地下错类别的图。
       *    这里让调用方**必须**知道发生了截断，从而可以选择拒绝。 */
      memcpy(out->tag, tag, sizeof(out->tag) - 1);
      out->tag[sizeof(out->tag) - 1] = '\0';
      out->tag_truncated = 1;
    } else {
      memcpy(out->tag, tag, tn + 1);
    }
  }

  return TREND_HINT_OK;
}
