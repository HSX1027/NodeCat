/**
 * @file proactive_mailbox.cpp
 * @brief 单槽投递箱（正向 + v0.8.77 的反向显示槽）。设计见头文件。
 */
#include "proactive_mailbox.h"
#include <string.h>

/* 时间比较一律用有符号差值：无符号相减在"时间倒退"时会下溢成巨大值，
 * 于是"刚投递的请求"会被算成"已经等了几十天" ⇒ 每一条都被当过期丢掉，
 * 表现为"主动性彻底不说话"，而代码里看不出哪里错。
 * （与 presence.cpp 同一条教训，这里同样适用。） */
static int32_t since(uint32_t now, uint32_t then) {
  return (int32_t)(now - then);
}

void proactive_mailbox_init(proactive_mailbox_t* mb) {
  if (!mb) return;
  memset(mb, 0, sizeof(*mb));
  /* 🔴 默认值必须**显式**设置，不能靠 memset 的 0：
   *    `ttl_ms = 0` 会让每一条请求在投递的**同一毫秒**就过期
   *    （`age > 0` 立刻成立）⇒ 主动性彻底不说话，
   *    而代码里"看起来"一切正常。 */
  mb->ttl_ms = PROACTIVE_MAILBOX_TTL_MS_DEFAULT;
  mb->pending = 0;
  /* v0.8.77：反向槽也必须从"空"开始 —— 靠 memset 的 0 恰好也对，
   * 但**显式写出来**，免得将来有人改了 memset 的范围。 */
  mb->display.pending = 0;
}

int proactive_mailbox_post(proactive_mailbox_t* mb, const initiative_req_t* req,
                           uint32_t now_ms) {
  if (!mb || !req) return 0;
  const int was_pending = mb->pending ? 1 : 0;
  mb->slot = *req;
  mb->pending = 1;
  mb->post_ms = now_ms;
  ++mb->posted;
  if (was_pending) ++mb->superseded;
  return was_pending ? 2 : 1;
}

int proactive_mailbox_has(const proactive_mailbox_t* mb) {
  return (mb && mb->pending) ? 1 : 0;
}

int proactive_mailbox_take(proactive_mailbox_t* mb, initiative_req_t* out,
                           uint32_t now_ms, uint32_t* out_post_ms) {
  if (!mb || !mb->pending) return 0;

  const int32_t age = since(now_ms, mb->post_ms);
  /* 🔴 过期即丢。两种"看起来像过期"的情况都要处理：
   *   ① 正常变老：age 超过 TTL；
   *   ② **时间倒退**（age < 0）：不能负着算，也不能当"刚投递"就放行 ——
   *      保守起见**当作已过期丢掉**，因为"说不合时宜的话"比"不说"更糟。 */
  if (age < 0 || (uint32_t)age > mb->ttl_ms) {
    mb->pending = 0;
    ++mb->stale_dropped;
    return 0;
  }

  if (out) *out = mb->slot;
  if (out_post_ms) *out_post_ms = mb->post_ms;
  mb->pending = 0;
  ++mb->taken;
  return 1;
}

void proactive_mailbox_set_ttl(proactive_mailbox_t* mb, uint32_t ttl_ms) {
  if (!mb) return;
  mb->ttl_ms = ttl_ms ? ttl_ms : PROACTIVE_MAILBOX_TTL_MS_DEFAULT;
}

/* ── v0.8.77：反向槽（任务 -> 主循环）。理由见头文件。 ─────────────────── */

int proactive_mailbox_post_display(proactive_mailbox_t* mb, int face, const char* text) {
  if (!mb) return 0;

  /* ⚠️ **新的一律覆盖旧的**，并清零 `truncated` ——
   *    它是"这一次的文本被截断了吗"，不是"历史上有没有截断过"。
   *    忘了清零会让一次截断永久地把之后每条都标成截断。 */
  mb->display.truncated = 0;
  mb->display.face = face;

  if (!text) text = "";
  const size_t n = strlen(text);
  const size_t cap = sizeof(mb->display.text) - 1;   /* 留结尾 0 */
  const size_t cpy = (n < cap) ? n : cap;
  memcpy(mb->display.text, text, cpy);
  mb->display.text[cpy] = 0;
  /* n == cap 时正好放得下（不含结尾 0 的部分），不算截断；
   * 只有 n > cap 才是真的丢了字符。 */
  if (n > cap) mb->display.truncated = 1;

  mb->display.pending = 1;
  return 1;
}

int proactive_mailbox_take_display(proactive_mailbox_t* mb, proactive_display_t* out) {
  if (!mb || !mb->display.pending) return 0;
  if (out) *out = mb->display;
  /* 取走即清空。⚠️ 只清 `pending` 而**不清文本**：
   *    下一次 `post` 会整体覆盖文本，留着上一份不影响正确性，
   *    而 memset 整个结构会多一次 PROACTIVE_DISPLAY_TEXT_MAX 字节的拷贝。 */
  mb->display.pending = 0;
  return 1;
}
