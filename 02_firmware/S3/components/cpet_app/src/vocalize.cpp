/**
 * @file vocalize.cpp
 * @brief 出声决策与"迟到语音"拦截。硬件现实见头文件。
 */
#include "vocalize.h"
#include <string.h>

/* 时间比较一律有符号差值：无符号相减在"时间倒退"时会下溢成巨大值，
 * 于是"刚请求的语音"被算成"已经过了几十天" ⇒ 每一条都被当过期丢掉，
 * 表现为"宠物彻底不说话了"，而代码里看不出哪里错。
 * （与 presence.cpp / proactive_mailbox.cpp 同一条教训。） */
static int32_t since(uint32_t now, uint32_t then) {
  return (int32_t)(now - then);
}

const char* vocalize_reason_name(vocalize_reason_t r) {
  switch (r) {
    case VOCALIZE_OK:                return "ok";
    case VOCALIZE_NO_TEXT:           return "no_text";
    case VOCALIZE_TOO_LONG:          return "too_long";
    case VOCALIZE_NO_LINK:           return "no_link";
    case VOCALIZE_BUSY:              return "busy";
    case VOCALIZE_QUIET:             return "quiet";
    case VOCALIZE_STALE:             return "stale";
    case VOCALIZE_IN_CONVERSATION:   return "in_conversation";
  }
  return "?";
}

vocalize_reason_t vocalize_should_speak(const vocalize_input_t* in) {
  if (!in || !in->text) return VOCALIZE_NO_TEXT;

  /* 先去掉首尾空白：模型偶尔会回一个只有空白的串，
   * 那种情况若当"有内容"就会白白发一次合成请求。 */
  const char* p = in->text;
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
  if (*p == 0) return VOCALIZE_NO_TEXT;

  const size_t n = strlen(p);
  if (n > VOCALIZE_TEXT_MAX) return VOCALIZE_TOO_LONG;

  /* 正在对话：语音由**对话方自己**负责（否则会同一条内容出两次声）。
   * ⚠️ 这里返回的是"我方不该出声"，不是"不能出声" —— 所以是
   *    `IN_CONVERSATION` 而不是某种错误。 */
  if (in->in_conversation) return VOCALIZE_IN_CONVERSATION;

  /* 静音时段或用户不在场：**不该打扰**。
   * 注意这与"能不能播"无关 —— 即使耳机连着也不该在半夜突然说话。 */
  if (in->quiet_time) return VOCALIZE_QUIET;
  if (!in->user_present) return VOCALIZE_QUIET;

  return VOCALIZE_OK;
}

vocalize_reason_t vocalize_can_play(const vocalize_input_t* in) {
  if (!in) return VOCALIZE_NO_LINK;
  if (!in->has_link) return VOCALIZE_NO_LINK;
  /* 音频通路被占用（例如正在放歌）：**不抢**。
   * 与资源仲裁器同一立场：抢断音乐会比"这轮不说话"更糟。 */
  if (in->audio_busy) return VOCALIZE_BUSY;
  return VOCALIZE_OK;
}

vocalize_reason_t vocalize_check_ticket(const vocalize_ticket_t* ticket,
                                        uint32_t now_ms,
                                        uint32_t face_gen_now,
                                        uint32_t ttl_ms) {
  if (!ticket) return VOCALIZE_NO_TEXT;
  if (ttl_ms == 0) ttl_ms = VOCALIZE_TTL_MS_DEFAULT;

  /* ① **表情已经翻页** —— 这是"答非所问"的直接成因，且容易被漏掉：
   *    即使音频只迟了 1 秒，只要表情已经换过，声音配的就是**别的画面**。 */
  if (ticket->face_generation != face_gen_now) return VOCALIZE_STALE;

  /* ② 年龄超期 / 时间倒退 */
  const int32_t age = since(now_ms, ticket->born_ms);
  if (age < 0) return VOCALIZE_STALE;             /* 时间倒退：保守当作过时 */
  if ((uint32_t)age > ttl_ms) return VOCALIZE_STALE;

  return VOCALIZE_OK;
}
