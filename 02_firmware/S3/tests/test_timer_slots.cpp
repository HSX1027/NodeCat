/**
 * @file test_timer_slots.cpp
 * @brief 定时器槽位管理（T75）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这一套存在
 * ══════════════════════════════════════════════════════════════════════════
 * 原来是 `S3HalIdf::timer_set()` 与 `poll()` 里两个小循环（main 侧 ⇒ 零断言）。
 * 它喂的是规则引擎的 `timer` 触发器 —— **AI 产物里"等 30 秒再做某事"的唯一手段**。
 *
 * 它有三条**静默失败**，每一条都让 AI 以为自己做成了：
 *
 * ① **槽位满时请求静默消失**（原实现返回 void，第 9 个定时器无声无息地没了）
 *    ⇒ 表现为"**这条规则有时候触发有时候不触发**"。
 * ② **名字超长静默截断** ⇒ 两个长名字前缀相同就**变成同一个**，
 *    取消/查询会命中**另一个**。
 * ③ 🔴 **到期判定用绝对比较在时间回绕时会卡住** ⇒ 约 49.7 天一次，
 *    定时器不再触发直到时钟绕过一整圈。
 *
 * ⚠️ ③ 是**只有真机能遇到**的现象（要跑 49.7 天），
 *    而这正是"可判定但不可观测"的定义 ⇒ **必须在这里钉住**，
 *    否则真机上没人会想到去查它。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>

#include "timer_slots.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("========================================\n");
  printf("  T75 定时器槽位（静默失败与回绕）\n");
  printf("========================================\n");

  timer_table_t t;
  uint32_t flags = 0;

  /* ---- 1. 基本排入与到期 ---- */
  printf("\n[1] 排入与到期\n");
  {
    timer_table_reset(&t);
    check(timer_set_slot(&t, "cook", 60, 1000, &flags) == TIMER_SLOT_OK, "排入成功");
    check(flags == 0, "名字没被截断");
    check(timer_active_count(&t) == 1, "活动槽位 = 1");

    char names[8][TIMER_NAME_CAP];
    check(timer_take_expired(&t, 1000 + 59000, names, 8) == 0, "**59 s 未到期**");
    check(timer_active_count(&t) == 1, "仍然活动");

    const int n = timer_take_expired(&t, 1000 + 60000, names, 8);
    check(n == 1, "**60 s 到期**");
    check(strcmp(names[0], "cook") == 0, "名字正确");
    check(timer_active_count(&t) == 0, "已消费（不再活动）");

    /* 不能重复触发 */
    check(timer_take_expired(&t, 1000 + 60000, names, 8) == 0,
          "**同一个定时器不会再次到期**（消费后清 active）");
  }

  /* ---- 2. 🔴 seconds = 0 合法 ---- */
  printf("\n[2] seconds = 0\n");
  {
    timer_table_reset(&t);
    check(timer_set_slot(&t, "now", 0, 5000, &flags) == TIMER_SLOT_OK, "0 秒可排入");
    char names[8][TIMER_NAME_CAP];
    check(timer_take_expired(&t, 5000, names, 8) == 1,
          "**0 秒 → 同一时刻即到期**（不是【永不触发】）");
  }

  /* ---- 3. 🔴 承重①：槽位满必须**报出来**，不能静默丢弃 ---- */
  printf("\n[3] 槽位满（承重）\n");
  {
    timer_table_reset(&t);
    for (int i = 0; i < TIMER_SLOT_COUNT; ++i) {
      char nm[16];
      snprintf(nm, sizeof(nm), "t%d", i);
      check(timer_set_slot(&t, nm, 60, 0, &flags) == TIMER_SLOT_OK, "前 8 个都能排入");
    }
    check(timer_active_count(&t) == TIMER_SLOT_COUNT, "8 个槽位全满");

    check(timer_set_slot(&t, "overflow", 60, 0, &flags) == TIMER_SLOT_FULL,
          "**第 9 个 → 明确返回 FULL**（原实现是 void，静默丢弃）");
    check(timer_active_count(&t) == TIMER_SLOT_COUNT,
          "**满时不会挤掉已有的**（不是覆盖最老的）");

    /* 消费一个之后应当又能排入 */
    char names[8][TIMER_NAME_CAP];
    check(timer_take_expired(&t, 60000, names, 8) == TIMER_SLOT_COUNT, "全部到期");
    check(timer_set_slot(&t, "after", 60, 0, &flags) == TIMER_SLOT_OK,
          "**腾出槽位后可以再排**");
  }

  /* ---- 4. 🔴 承重②：名字超长必须**报告截断** ---- */
  printf("\n[4] 名字超长（承重）\n");
  {
    timer_table_reset(&t);
    /* 恰好放得下：TIMER_NAME_CAP-1 个字符 + NUL */
    char exact[TIMER_NAME_CAP];
    memset(exact, 'a', TIMER_NAME_CAP - 1);
    exact[TIMER_NAME_CAP - 1] = '\0';
    check(timer_set_slot(&t, exact, 60, 0, &flags) == TIMER_SLOT_OK, "恰好放得下 → OK");
    check((flags & TIMER_NAME_TRUNCATED) == 0,
          "**恰好放得下不报截断**（边界不是差一）");

    timer_table_reset(&t);
    char toolong[TIMER_NAME_CAP + 40];
    memset(toolong, 'b', sizeof(toolong) - 1);
    toolong[sizeof(toolong) - 1] = '\0';
    check(timer_set_slot(&t, toolong, 60, 0, &flags) == TIMER_SLOT_OK, "超长仍排入");
    check((flags & TIMER_NAME_TRUNCATED) != 0,
          "**超长 → 明确报告截断**（原实现静默丢弃）");

    char names[8][TIMER_NAME_CAP];
    timer_take_expired(&t, 60000, names, 8);
    check(strlen(names[0]) == TIMER_NAME_CAP - 1, "存下的名字在界内且以 NUL 结尾");
  }

  /* ---- 5. 🔴🔴 承重③：时间回绕（只有真机能遇到）---- */
  printf("\n[5] 时间回绕（承重，只有真机能遇到）\n");
  {
    /* 32 位毫秒计约 49.7 天回绕。构造：deadline 在回绕之后一点点，
     * now 在回绕之前一点点 —— 两者"看起来"是 now < deadline（绝对比较会判未到期），
     * 但按**有符号差值**（无回绕语义）now 已经越过了 deadline。 */
    const uint32_t near_wrap = 0xFFFFFFFFu - 1000u;      /* 回绕前 1 s */
    const uint32_t after_wrap = 500u;                    /* 回绕后 0.5 s */

    timer_table_reset(&t);
    /* 在回绕前排一个 2 秒的定时器 —— 其 deadline 落到回绕之后 */
    check(timer_set_slot(&t, "wrap", 2, near_wrap, &flags) == TIMER_SLOT_OK, "回绕前排入");
    char names[8][TIMER_NAME_CAP];

    /* 回绕前 0.5 s：还没到期 */
    check(timer_take_expired(&t, near_wrap + 500u, names, 8) == 0,
          "回绕前未到期");

    /* 回绕后 0.5 s（= 排入后约 1.5 s，仍未到 2 s）*/
    check(timer_take_expired(&t, after_wrap, names, 8) == 0,
          "回绕后 1.5 s 仍未到期");

    /* 回绕后 1.5 s（= 排入后约 2.5 s ⇒ 应已到期）*/
    check(timer_take_expired(&t, after_wrap + 1000u, names, 8) == 1,
          "**回绕后 2.5 s → 到期**（有符号差值判据；绝对比较会卡住）");
    check(strcmp(names[0], "wrap") == 0, "名字正确");

    /* 直接钉住判据本身：deadline 在回绕后、now 也在回绕后且更晚 ⇒ 到期 */
    timer_table_reset(&t);
    timer_set_slot(&t, "post", 1, after_wrap, &flags);   /* deadline = 1500 */
    check(timer_take_expired(&t, after_wrap + 999u, names, 8) == 0, "999 ms 未到");
    check(timer_take_expired(&t, after_wrap + 1000u, names, 8) == 1, "1000 ms 到期");
  }

  /* ---- 6. 输出缓冲不够时**不丢到期事件** ---- */
  printf("\n[6] 输出缓冲不够\n");
  {
    timer_table_reset(&t);
    for (int i = 0; i < TIMER_SLOT_COUNT; ++i) {
      char nm[16]; snprintf(nm, sizeof(nm), "x%d", i);
      timer_set_slot(&t, nm, 1, 0, &flags);
    }
    char names[2][TIMER_NAME_CAP];
    const int n = timer_take_expired(&t, 1000, names, 2);
    check(n == TIMER_SLOT_COUNT,
          "**返回值是到期【总数】(8)**，不是写出去的个数(2) ⇒ 调用方知道还有更多");
    check(timer_active_count(&t) == 0,
          "**全部都已消费**（不会下一轮重复触发）");
  }

  /* ---- 7. NULL 与边界 ---- */
  printf("\n[7] NULL 与边界\n");
  {
    timer_table_reset(&t);
    check(timer_set_slot(&t, nullptr, 1, 0, &flags) == TIMER_SLOT_OK,
          "**name = NULL → 可排入（当作空名）**，不崩");
    check(timer_set_slot(nullptr, "x", 1, 0, &flags) == TIMER_SLOT_FULL,
          "table = NULL → FULL（不崩）");
    check(timer_active_count(nullptr) == 0, "active_count(NULL) = 0");
    char names[8][TIMER_NAME_CAP];
    check(timer_take_expired(nullptr, 1000, names, 8) == 0, "take_expired(NULL) = 0");
    check(timer_set_slot(&t, "n", 1, 0, nullptr) == TIMER_SLOT_OK, "out_flags = NULL 可用");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
