/**
 * @file test_expression_act.cpp
 * @brief 表情 -> 身体动作映射（T51）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 这一组最重要的用例不是"数字对不对"，而是"表里有没有做不到的东西"
 * ══════════════════════════════════════════════════════════════════════════
 * 我的第一版表里有 `beep_hz`，还配了"开心的音高高于难过"这种断言。
 * 去核对硬件才发现：
 *   · `beep()` 是 `(void)freq_hz; vibrate(ms);` —— **蜂鸣器已取消**，频率被丢掉；
 *   · `power_vibrate()` 是 `set_rail(..., true)` + 定时关断 —— **只有开关，没有强度**；
 *   · 全工程搜 `LEDC`/`buzzer`/`piezo`：**一个都没有**。
 *
 * ⇒ 那一版**测试会全绿**（我断言的是自己编的数字之间的关系），
 *    而设备上**开心与难过完全一样**。
 *
 * > **最坏的一种"测试全过"：断言的是我编的数字之间的关系，
 * > 而不是硬件真的会表现出来的差别。**
 *
 * 所以 §1 专门断言"动作表里没有声音通道"。
 * ⚠️ 本文件**故意没有**关于"声音"的断言 —— 不是遗漏，
 *    而是这台设备没有声音可断言。这个空位由注释说明，而不是由一句假断言填上。
 */
#include <cstdio>
#include <cstring>

#include "expression_act.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static const Face kAll[] = {
  Face::HAPPY, Face::SAD, Face::TIRED, Face::ANGRY, Face::SLEEP, Face::IDLE
};

int main() {
  printf("=== 表情 -> 身体动作（T51）===\n\n");

  /* ---- 1. 🔴 表里不许有做不到的东西 ---- */
  printf("[1] 表与实际硬件能力一致\n");
  {
    /* `expression_act_t` 只有两个字段（时长 + 颜色）。若将来有人加回 `beep_hz`，
     * 结构体会变大，这条会红，逼他先去看硬件有没有那个通道。 */
    check(sizeof(expression_act_t) == 2 * sizeof(uint16_t) + sizeof(uint32_t),
          "**动作表恰好是【uint16 时长 + uint32 颜色】**（多一个通道就会超）");
    printf("       [info] sizeof(expression_act_t) = %u\n", (unsigned)sizeof(expression_act_t));
    printf("       [info] 本设备无喇叭；beep() = (void)freq; vibrate(ms)。\n");
    printf("       [info] 震动驱动只有开关（DLDO1），**没有强度**。\n");
    printf("       [info] => 可表达的维度只有：脸 / 震动时长 / LED 颜色。\n");
  }

  /* ---- 2. 表与枚举一致 ---- */
  printf("\n[2] 表与 Face 枚举\n");
  {
    check(expression_act_table_ok() == 1,
          "**表与 Face 枚举一一对应**（长度 + 顺序；顺序错会张冠李戴且不报错）");
  }

  /* ---- 3. 🔴 sleep / idle 必须安静 ---- */
  printf("\n[3] 安静的表情\n");
  {
    const expression_act_t sl = expression_act_for(Face::SLEEP);
    const expression_act_t id = expression_act_for(Face::IDLE);
    printf("       [info] sleep: vib=%ums led=0x%06X\n", (unsigned)sl.vibrate_ms, (unsigned)sl.led_rgb);
    printf("       [info] idle : vib=%ums led=0x%06X\n", (unsigned)id.vibrate_ms, (unsigned)id.led_rgb);
    /* 🔴 承重：给 sleep 配一次震动 = 把睡着的小动物抖醒。
     *    而"补全所有格子"的冲动恰好会犯这个错。 */
    check(sl.vibrate_ms == 0 && sl.led_rgb == 0,
          "**`sleep` 不震不亮**（安静本身是一种表达）");
    check(id.vibrate_ms == 0 && id.led_rgb == 0,
          "**`idle` 不震不亮**（不表达就不该有身体动作）");
    check(expression_act_is_silent(sl) == 1, "is_silent(sleep) = 1");
    check(expression_act_is_silent(id) == 1, "is_silent(idle) = 1");
    check(expression_act_is_silent(expression_act_for(Face::HAPPY)) == 0,
          "is_silent(happy) = 0（有表达就该动）");
  }

  /* ---- 4. 有表达的表情**真的会动、真的会亮** ---- */
  printf("\n[4] 有表达的表情必须动\n");
  {
    const Face expressive[] = { Face::HAPPY, Face::SAD, Face::TIRED, Face::ANGRY };
    int no_vib = 0, no_led = 0;
    for (size_t i = 0; i < sizeof(expressive)/sizeof(expressive[0]); ++i) {
      const expression_act_t x = expression_act_for(expressive[i]);
      if (x.vibrate_ms == 0) { ++no_vib; printf("       [diag] face %d 没有震动\n", (int)expressive[i]); }
      if (x.led_rgb == 0)    { ++no_led; printf("       [diag] face %d 没有颜色\n", (int)expressive[i]); }
    }
    check(no_vib == 0, "**happy/sad/tired/angry 都有震动**");
    check(no_led == 0, "**happy/sad/tired/angry 都有颜色**");
  }

  /* ---- 5. 四个颜色互不重复 ---- */
  printf("\n[5] 颜色区分度\n");
  {
    const Face expressive[] = { Face::HAPPY, Face::SAD, Face::TIRED, Face::ANGRY };
    int dup = 0;
    for (size_t i = 0; i < 4; ++i) {
      for (size_t j = i + 1; j < 4; ++j) {
        const uint32_t a = expression_act_for(expressive[i]).led_rgb;
        const uint32_t b = expression_act_for(expressive[j]).led_rgb;
        if (a == b) { ++dup; printf("       [diag] face %d 与 %d 颜色相同\n", (int)expressive[i], (int)expressive[j]); }
      }
    }
    /* ⚠️ 这条只保证"不重复"，**不保证"人眼容易分辨"** ——
     *    颜色是否好分辨要看真实 LED，宿主机上验不了（如实记账）。 */
    check(dup == 0, "**四个有表达的情绪颜色互不重复**");
  }

  /* ---- 6. 相对关系是有意的 ---- */
  printf("\n[6] 震动时长的相对关系\n");
  {
    const uint16_t h = expression_act_for(Face::HAPPY).vibrate_ms;
    const uint16_t s = expression_act_for(Face::SAD).vibrate_ms;
    const uint16_t t = expression_act_for(Face::TIRED).vibrate_ms;
    const uint16_t a = expression_act_for(Face::ANGRY).vibrate_ms;
    printf("       [info] happy=%u sad=%u tired=%u angry=%u (ms)\n",
           (unsigned)h, (unsigned)s, (unsigned)t, (unsigned)a);
    /* 这些关系本身是设计：改数字可以，但改坏关系应当红 ——
     * 因为"哪两个更用力"就是这只宠物的性格。 */
    check(a > h, "**生气比开心更用力**（顶一下 vs 摇一下）");
    check(s > t, "**难过比疲惫更有力气**（疲惫几乎不动）");
    check(h > s, "**开心比难过活跃**");
    check(a > s, "**生气比难过外放**");
  }

  /* ---- 7. 值域 ---- */
  printf("\n[7] 值域\n");
  {
    int bad_vib = 0, bad_led = 0;
    for (size_t i = 0; i < sizeof(kAll)/sizeof(kAll[0]); ++i) {
      const expression_act_t x = expression_act_for(kAll[i]);
      if (x.vibrate_ms > EXPRESSION_VIBRATE_MS_MAX) { ++bad_vib; printf("       [diag] vib %u 越界\n", (unsigned)x.vibrate_ms); }
      if (x.led_rgb > 0xFFFFFFu) { ++bad_led; printf("       [diag] led 0x%X 越界\n", (unsigned)x.led_rgb); }
    }
    check(bad_vib == 0, "**每个震动时长都在 VIBRATE_MS_MAX 内**（static_assert 也钉了一层）");
    check(bad_led == 0, "**每个颜色都在 24 位内**");
  }

  /* ---- 8. 越界的 Face ---- */
  printf("\n[8] 越界\n");
  {
    const expression_act_t bad = expression_act_for((Face)99);
    printf("       [info] Face(99) -> vib=%u led=0x%X\n",
           (unsigned)bad.vibrate_ms, (unsigned)bad.led_rgb);
    check(bad.vibrate_ms == 0 && bad.led_rgb == 0,
          "**越界的 Face 返回【什么都不做】**（而不是相邻表情的动作）");
    const expression_act_t neg = expression_act_for((Face)(-1));
    check(neg.vibrate_ms == 0 && neg.led_rgb == 0, "负数 Face 同样安全");
  }

  /* ---- 9. 确定性 ---- */
  printf("\n[9] 确定性\n");
  {
    int diff = 0;
    for (size_t i = 0; i < sizeof(kAll)/sizeof(kAll[0]); ++i) {
      const expression_act_t p = expression_act_for(kAll[i]);
      const expression_act_t q = expression_act_for(kAll[i]);
      if (p.vibrate_ms != q.vibrate_ms || p.led_rgb != q.led_rgb) ++diff;
    }
    /* 宠物"有性格"来自**同一个表情总是同一个反应**。 */
    check(diff == 0, "**同一个表情每次给同一套动作**（这是性格的来源）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
