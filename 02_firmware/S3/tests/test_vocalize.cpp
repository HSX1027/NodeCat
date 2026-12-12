/**
 * @file test_vocalize.cpp
 * @brief `vocalize`：该不该出声，以及**拦截迟到的语音**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这组用例守的核心是一条判断：**迟到的话比不说更糟**
 * ══════════════════════════════════════════════════════════════════════════
 * 文字与表情是**本地立刻**显示的，而语音要**一次网络往返**（本设备没有喇叭，
 * 音频只能走云端合成 → HSPI → PICO → A2DP）。于是必然出现：
 *
 * ```
 *   t=0.0s  显示 [happy] 今天外面好热闹！   ← 用户已经看到了
 *   t=2.5s  语音"今天外面好热闹！"          ← 迟到的声音配着**新的**表情
 * ```
 *
 * 用户会觉得它"反应迟钝、答非所问"。⇒ §4 专门断言两种"过时"都被拦：
 * **年龄超期** 与 **表情已翻页**。
 *
 * 第 ② 条最容易被漏掉 —— 即使音频只迟了 1 秒，
 * 只要表情已经换过，声音配的就是**别的画面**。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include "vocalize.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static vocalize_input_t base(const char* text) {
  vocalize_input_t in;
  memset(&in, 0, sizeof(in));
  in.text = text;
  in.has_link = 1;
  in.user_present = 1;
  return in;
}

int main() {
  printf("=== vocalize 单元测试 ===\n\n");

  /* ---- 1. 内容层面：该不该说 ---- */
  printf("[1] 该不该说（内容层面）\n");
  {
    vocalize_input_t in = base("今天外面好热闹！");
    check(vocalize_should_speak(&in) == VOCALIZE_OK, "正常文本 -> 可以");

    in.text = nullptr;
    check(vocalize_should_speak(&in) == VOCALIZE_NO_TEXT, "text=nullptr -> no_text");
    in.text = "";
    check(vocalize_should_speak(&in) == VOCALIZE_NO_TEXT, "空串 -> no_text");
    /* ⚠️ 只有空白的串若当"有内容"，会白白发一次合成请求 */
    in.text = "   \t\n  ";
    check(vocalize_should_speak(&in) == VOCALIZE_NO_TEXT, "**只有空白 -> no_text**（不白发请求）");

    check(vocalize_should_speak(nullptr) == VOCALIZE_NO_TEXT, "in=nullptr -> no_text");

    /* 长度边界：恰好上限可以，超一个字符不行 */
    std::string at_max(VOCALIZE_TEXT_MAX, 'a');
    std::string over(VOCALIZE_TEXT_MAX + 1, 'a');
    in.text = at_max.c_str();
    check(vocalize_should_speak(&in) == VOCALIZE_OK, "**恰好上限 -> 可以**（含端）");
    in.text = over.c_str();
    check(vocalize_should_speak(&in) == VOCALIZE_TOO_LONG, "**超过上限 -> too_long**");
    /* 前导空白不该把长度算过头 */
    std::string padded = std::string("   ") + at_max;
    in.text = padded.c_str();
    check(vocalize_should_speak(&in) == VOCALIZE_OK,
          "**前导空白不计入长度**（按去掉空白后算）");
  }

  /* ---- 2. 场合：不该打扰 ---- */
  printf("\n[2] 场合\n");
  {
    vocalize_input_t in = base("晚安");
    in.quiet_time = 1;
    check(vocalize_should_speak(&in) == VOCALIZE_QUIET, "**静音时段 -> quiet**");
    in.quiet_time = 0; in.user_present = 0;
    check(vocalize_should_speak(&in) == VOCALIZE_QUIET, "**用户不在场 -> quiet**");
    in.user_present = 1; in.in_conversation = 1;
    check(vocalize_should_speak(&in) == VOCALIZE_IN_CONVERSATION,
          "**对话中 -> 我方不出声**（避免同一内容出两次声）");
    /* 三种原因必须可区分 —— 否则用户无法判断问题在哪 */
    check(strcmp(vocalize_reason_name(VOCALIZE_QUIET), "quiet") == 0 &&
          strcmp(vocalize_reason_name(VOCALIZE_IN_CONVERSATION), "in_conversation") == 0,
          "**quiet 与 in_conversation 的名字不同**（可区分）");
  }

  /* ---- 3. 链路层面：能不能播 ---- */
  printf("\n[3] 能不能播（链路层面）\n");
  {
    vocalize_input_t in = base("你好");
    check(vocalize_can_play(&in) == VOCALIZE_OK, "链路可用 -> 可以");
    in.has_link = 0;
    check(vocalize_can_play(&in) == VOCALIZE_NO_LINK, "**耳机没连 -> no_link**");
    in.has_link = 1; in.audio_busy = 1;
    check(vocalize_can_play(&in) == VOCALIZE_BUSY, "**正在放歌 -> busy（不抢）**");
    check(vocalize_can_play(nullptr) == VOCALIZE_NO_LINK, "nullptr -> no_link");

    /* 🔴 两条判断**互相独立**：内容该说但链路不通，与内容不该说，
     *    必须在日志里区分得开 —— 否则"它为什么不说话"永远查不清。 */
    in.has_link = 0; in.text = "该说的内容";
    check(vocalize_should_speak(&in) == VOCALIZE_OK &&
          vocalize_can_play(&in) == VOCALIZE_NO_LINK,
          "**【内容该说】与【链路不通】可分别判定**");
  }

  /* ---- 4. 🔴 迟到语音拦截（本模块存在的理由） ---- */
  printf("\n[4] 迟到语音\n");
  {
    vocalize_ticket_t tk;
    memset(&tk, 0, sizeof(tk));
    tk.face_generation = 7;
    tk.born_ms = 1000;
    tk.text_len = 10;

    /* ① 正常：年龄小、表情没变 -> 播 */
    check(vocalize_check_ticket(&tk, 1500, 7, 0) == VOCALIZE_OK, "1.5s 后、表情未变 -> 播");
    /* 边界：恰好 TTL 仍可播（含端，与 presence/mailbox 一致） */
    check(vocalize_check_ticket(&tk, 1000 + VOCALIZE_TTL_MS_DEFAULT, 7, 0) == VOCALIZE_OK,
          "**恰好等于 TTL -> 仍可播**（含端）");
    check(vocalize_check_ticket(&tk, 1000 + VOCALIZE_TTL_MS_DEFAULT + 1, 7, 0) == VOCALIZE_STALE,
          "**超过 TTL 1ms -> stale**");

    /* ② 🔴 表情翻页 —— 即使年龄很小也必须拦 */
    check(vocalize_check_ticket(&tk, 1100, 8, 0) == VOCALIZE_STALE,
          "**只迟 100ms 但表情已翻页 -> stale**（这是【答非所问】的直接成因）");
    check(vocalize_check_ticket(&tk, 1000, 8, 0) == VOCALIZE_STALE,
          "同一时刻、表情已变 -> 仍 stale");

    /* ③ 时间倒退：保守当作过时 */
    check(vocalize_check_ticket(&tk, 500, 7, 0) == VOCALIZE_STALE,
          "**时间倒退 -> stale**（保守：宁可不说话）");

    /* ④ 自定义 TTL */
    check(vocalize_check_ticket(&tk, 2000, 7, 500) == VOCALIZE_STALE, "自定义 TTL 500ms -> stale");
    check(vocalize_check_ticket(&tk, 1400, 7, 500) == VOCALIZE_OK, "自定义 TTL 内 -> 播");

    /* ⑤ 表情版本用**不等**判断（不是"更大"）：
     *    版本号回绕/重置时也必须拦，因为画面确实变了。 */
    tk.face_generation = 0;
    check(vocalize_check_ticket(&tk, 1500, 0, 0) == VOCALIZE_OK, "版本相等（0）-> 播");
    check(vocalize_check_ticket(&tk, 1500, 1, 0) == VOCALIZE_STALE, "版本不等（0 vs 1）-> stale");

    check(vocalize_check_ticket(nullptr, 0, 0, 0) == VOCALIZE_NO_TEXT, "ticket=nullptr -> no_text");
  }

  /* ---- 5. 原因名必须全部可区分 ---- */
  printf("\n[5] 原因名\n");
  {
    const vocalize_reason_t all[] = {
      VOCALIZE_OK, VOCALIZE_NO_TEXT, VOCALIZE_TOO_LONG, VOCALIZE_NO_LINK,
      VOCALIZE_BUSY, VOCALIZE_QUIET, VOCALIZE_STALE, VOCALIZE_IN_CONVERSATION
    };
    int dup = 0, unknown = 0;
    for (size_t i = 0; i < sizeof(all)/sizeof(all[0]); ++i) {
      const char* a = vocalize_reason_name(all[i]);
      if (strcmp(a, "?") == 0) ++unknown;
      for (size_t j = i + 1; j < sizeof(all)/sizeof(all[0]); ++j)
        if (strcmp(a, vocalize_reason_name(all[j])) == 0) ++dup;
    }
    check(unknown == 0, "**八种原因都有名字**（没有问号）");
    check(dup == 0, "**八种原因名互不重复**（日志才能区分）");
    check(strcmp(vocalize_reason_name((vocalize_reason_t)99), "?") == 0,
          "未知值返回 '?'（不崩）");
  }

  /* ---- 6. 完整流程走一遍（决策 -> 票据 -> 播出前复检） ---- */
  printf("\n[6] 完整流程\n");
  {
    /* 场景：用户在场、耳机已连、内容合适 -> 发合成请求，拿到 PCM 时复检 */
    vocalize_input_t in = base("[happy] 今天外面好热闹！");
    check(vocalize_should_speak(&in) == VOCALIZE_OK, "内容合适");
    check(vocalize_can_play(&in) == VOCALIZE_OK, "链路可用");

    vocalize_ticket_t tk;
    memset(&tk, 0, sizeof(tk));
    tk.face_generation = 3;      /* 定这句话时的表情版本 */
    tk.born_ms = 10000;
    tk.text_len = (uint16_t)strlen(in.text);

    /* 合成回来时表情还是 happy -> 播 */
    check(vocalize_check_ticket(&tk, 12500, 3, 0) == VOCALIZE_OK, "2.5s 后表情未变 -> 播");

    /* 合成回来时用户已经说话了、表情换成 idle -> 不播 */
    check(vocalize_check_ticket(&tk, 12500, 4, 0) == VOCALIZE_STALE,
          "**表情已换成 idle -> 不播**（否则声音配着别的画面）");

    /* 场景：耳机中途断开 -> 内容仍然"该说"，但链路不通 */
    in.has_link = 0;
    check(vocalize_should_speak(&in) == VOCALIZE_OK, "内容仍该说");
    check(vocalize_can_play(&in) == VOCALIZE_NO_LINK, "但播不出来");
    printf("       [info] 该说=%s 能播=%s\n",
           vocalize_reason_name(vocalize_should_speak(&in)),
           vocalize_reason_name(vocalize_can_play(&in)));
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
