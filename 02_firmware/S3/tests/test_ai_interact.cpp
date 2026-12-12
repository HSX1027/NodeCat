/**
 * @file test_ai_interact.cpp
 * @brief **需求澄清阶段**的判定逻辑（T82）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么把它做成纯逻辑并逐分支断言
 * ══════════════════════════════════════════════════════════════════════════
 * 用户的要求是"AI 必须先与用户交互、确定需求、明确范围"。这句话拆开是三件事：
 *   ① 该问的时候**别急着写代码**；
 *   ② 问清楚了要**复述**，因为"理解偏了"在代码里看不出来
 *      （用户说"触控板"，AI 可能理解成"点哪跳哪"的绝对定位 ——
 *        两种写法**都能跑通、都不报错**）；
 *   ③ 不能**永远问下去**（那比猜错更让人恼火）。
 *
 * 这三件事都是**可判定但不可观测**的：判错了不会崩、不会报错，
 * 只是用户拿到一个不是他要的程序。⇒ 抽成纯函数，逐分支钉住。
 *
 * ⚠️ 本套件只测**判定**；"模型的提问质量"要靠真模型实测（见版本记录）。
 */
#include <cstdio>
#include <cstring>
#include <string>

#include "ai_interact.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("========================================\n");
  printf("  T82 ai_interact 需求澄清阶段\n");
  printf("========================================\n");

  printf("\n[1] 四段都存在且互不相同（顺序即真实流程）\n");
  {
    check(AI_REPLY_ASK == 0, "**ASK = 0**（第一段必须是提问）");
    check(AI_REPLY_CONFIRM == 1, "**CONFIRM = 1**（第二段是复述）");
    check(AI_REPLY_BUILD == 2, "**BUILD = 2**（最后才是写代码）");
    check(AI_REPLY_ANSWER == 3, "**ANSWER = 3**（能力问题单独一段）");
    check(AI_REPLY_COUNT == 4, "共 4 段");
  }

  printf("\n[2] 🔴 新需求进来必须先问，**不许直接写代码**\n");
  {
    /* 这是用户要求的核心：ai 必须与用户交互、确定需求。
     * 所以"第一句就产出程序"必须**不可能**发生。 */
    ai_interact_t st;
    ai_interact_reset(&st);
    ai_interact_out_t o = ai_interact_next(&st, "");
    check(o.reply == AI_REPLY_ASK, "**第一段 = 提问**（不是 BUILD）");
    check(o.reply != AI_REPLY_BUILD, "**绝不允许一步到 BUILD**");
    check(o.directive && strstr(o.directive, "不许输出程序") != nullptr,
          "指令里**明确禁止**在这一段输程序");
    check(o.directive && strstr(o.directive, "最多 3 个") != nullptr,
          "指令里点明**最多 3 个**问题（问太多用户会乱答）");
    check(o.can_ask_more, "还能继续问");
    check(o.screen_line[0] != 0, "**屏幕上有提示**（用户要知道设备在等他回答）");
    printf("       [info] 屏上提示：「%s」\n", o.screen_line);
  }

  printf("\n[3] 🔴 回答之后要**复述**，因为【理解偏了】在代码里看不出来\n");
  {
    ai_interact_t st;
    ai_interact_reset(&st);
    ai_interact_next(&st, "");                 /* ① 提问 */
    ai_interact_note_questions(&st, 2);        /* 模型问出 2 条 */
    ai_interact_note_answer(&st, true);        /* 用户答了 */
    ai_interact_out_t o = ai_interact_next(&st, "要快一点，单指就行");

    check(o.reply == AI_REPLY_CONFIRM, "**回答之后进复述段**");
    check(o.reply != AI_REPLY_BUILD,
          "**不许把【回答追问】当成【可以开工】**（那等于把澄清做成走过场）");
    check(o.directive && strstr(o.directive, "复述") != nullptr, "指令要求复述");
    check(o.directive && strstr(o.directive, "默认") != nullptr,
          "指令要求列出**按默认值处理的**部分（用户才知道自己没选什么）");
    check(o.directive && strstr(o.directive, "不做") != nullptr,
          "指令要求**明确不做**的部分（这就是【明确范围】）");
    check(o.directive && strstr(o.directive, "不许输出程序") != nullptr,
          "复述段同样禁止输程序");
    printf("       [info] 屏上提示：「%s」\n", o.screen_line);
  }

  printf("\n[4] 确认之后才写代码\n");
  {
    ai_interact_t st;
    ai_interact_reset(&st);
    ai_interact_next(&st, "");
    ai_interact_note_questions(&st, 2);
    ai_interact_note_answer(&st, true);
    ai_interact_next(&st, "要快一点");
    ai_interact_confirm(&st);                  /* 用户点头 */
    ai_interact_note_answer(&st, true);
    ai_interact_out_t o = ai_interact_next(&st, "可以，开始吧");
    check(o.reply == AI_REPLY_BUILD, "**确认之后进实现段**");
    check(o.directive && strstr(o.directive, "只输出 JSON") != nullptr,
          "这一段才要求输出 JSON");
    check(!o.can_ask_more, "此时不再继续问");
  }

  printf("\n[5] 🔴 不许无限问下去（到上限强制往下做）\n");
  {
    ai_interact_t st;
    ai_interact_reset(&st);
    int asks = 0;
    ai_reply_t last = AI_REPLY_ASK;
    for (int i = 0; i < 12; ++i) {
      ai_interact_out_t o = ai_interact_next(&st, "嗯");
      if (o.reply == AI_REPLY_ASK) ++asks;
      last = o.reply;
      if (o.reply == AI_REPLY_BUILD) break;
      ai_interact_note_questions(&st, 1);
      ai_interact_note_answer(&st, true);
    }
    check(last == AI_REPLY_BUILD, "**轮次用完之后一定进 BUILD**（不会永远问）");
    check(asks <= AI_MAX_TURNS, "问的次数不超过上限");
    printf("       [info] 共问 %d 次后进入实现段\n", asks);
  }

  printf("\n[6] 🔴 能力边界问题：先答，**不消耗澄清轮次**\n");
  {
    ai_interact_t st;
    ai_interact_reset(&st);
    ai_interact_next(&st, "");
    ai_interact_note_questions(&st, 2);
    ai_interact_note_answer(&st, true);
    ai_interact_next(&st, "要快一点");
    const int turn_before = st.turn;

    ai_interact_out_t o = ai_interact_next(&st, "你这设备能做什么？");
    check(o.reply == AI_REPLY_ANSWER, "**能力问题走 ANSWER 段**");
    check(st.turn == turn_before,
          "**不消耗澄清轮次**（他是在确认边界，不是在给需求）");
    check(o.directive && strstr(o.directive, "做不到") != nullptr,
          "指令要求**明确说出做不到的部分**");
    check(o.can_ask_more, "答完还要能继续澄清");
  }

  printf("\n[7] 确认判定的边界：含糊的话**不算**确认\n");
  {
    /* 为什么这条重要：把"嗯"当成确认会让他拿到一个不是他要的程序，
     * 那比多问一句糟得多。 */
    /* ⚠️ 这里**刻意用多字、且不会被否定词包含**的说法。
     *    我第一版把单字"对"和"行"也列为肯定，结果 "还行" 里含 "行"
     *    ⇒ **含糊的敷衍被判成确认**（本套件自己抓到的）。
     *    单字太容易被别的词包含（不行/哪行/行不行/对不对），
     *    所以 kYes 里只留至少两个字、且能挡否定词的说法。 */
    static const char* yes[] = {"可以", "就这样", "开始吧", "没问题", "ok", "这样就行"};
    static const char* vague[] = {"嗯", "哦", "还行", "看看吧", "随便", "", "不行", "先等等"};

    bool ok_yes = true, ok_vague = true;
    for (const char* s : yes) if (!ai_interact_is_confirm(s)) ok_yes = false;
    for (const char* s : vague) if (ai_interact_is_confirm(s)) ok_vague = false;
    check(ok_yes, "**明确的肯定都算确认**");
    check(ok_vague, "**含糊/敷衍的话不算确认**（含糊时继续复述更安全）");
    check(!ai_interact_is_confirm(nullptr), "nullptr 不算确认（不崩）");
    check(!ai_interact_is_capability_question(nullptr), "nullptr 不算能力问题（不崩）");
  }

  printf("\n[8] 🔴 能力边界说明里必须写明【做不到】（不许只吹能做）\n");
  {
    const std::string b = ai_interact_boundary();
    check(b.size() > 200, "边界说明不是一句话糊过去");
    check(b.find("做不到") != std::string::npos, "**有【做不到】段**");
    /* 这五条都是**已确认的硬件事实**，少写任何一条，AI 都会去承诺做不了的事 */
    check(b.find("没有喇叭") != std::string::npos, "写明**没有喇叭**（beep 实为震动）");
    check(b.find("双指") != std::string::npos || b.find("多指") != std::string::npos,
          "写明**没有双指/多指**（触控板需求会直接问到这个）");
    check(b.find("无线") != std::string::npos, "写明 **S3 没有无线功能**");
    check(b.find("wait") != std::string::npos, "写明 `wait` 不真的阻塞（做不到毫秒级节拍）");
    check(b.find("视频") != std::string::npos, "写明**不能播放视频**");
  }

  printf("\n[9] 边界说明的渲染：长度自报且不静默截断\n");
  {
    const size_t need = ai_interact_boundary_len();
    check(need > 0, "长度 > 0");
    char small[32];
    const size_t r1 = ai_interact_render_boundary(small, sizeof(small));
    check(r1 == need, "**装不下时返回【需要多少】**（调用方据此扩容）");
    check(strlen(small) == sizeof(small) - 1, "小缓冲被填满且以 NUL 结尾（不越界）");

    char big[4096];
    const size_t r2 = ai_interact_render_boundary(big, sizeof(big));
    check(r2 == need, "够大时返回的长度与自报一致");
    check(strlen(big) == need, "**没有 NUL 提前截断**");
    check(ai_interact_render_boundary(nullptr, 0) == need, "cap=0 也如实报需求（不崩）");
  }

  printf("\n[10] 空指针/边界输入不崩（调用方一次疏忽不该死锁）\n");
  {
    ai_interact_out_t o = ai_interact_next(nullptr, "说什么都行");
    check(o.reply == AI_REPLY_BUILD, "**没有状态时直接进 BUILD**（不装作能澄清）");
    ai_interact_reset(nullptr);
    ai_interact_note_questions(nullptr, 3);
    ai_interact_note_answer(nullptr, true);
    ai_interact_confirm(nullptr);
    check(true, "所有 setter 对 nullptr 都是空操作（不崩）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
