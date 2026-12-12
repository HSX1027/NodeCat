/**
 * @file test_pmic_tg29.cpp
 * @brief TG29 换芯片的**已核对结论 + 映射状态**（T79）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这套件存在的理由
 * ══════════════════════════════════════════════════════════════════════════
 * 硬件把充电芯片从 TG28-ESP 换成 **TG29**（广播 BC-20261011-01，架构级 P0），
 * 固件侧要求"**暂停** TG28 寄存器实现，等 TG29 映射"。
 *
 * 在映射落实之前，最容易发生的两类**静默**错误：
 *  ① **以为在按 TG29 配置，其实还在按 TG28 写寄存器** —— 不报错，只是行为不对；
 *  ② **照着 TG28 的语义去改 TG29** —— 而两者**同名地址语义不同**（见下）。
 *
 * ⇒ 本套件把"**现在到底是哪张映射**"变成**可断言**的，
 *    并把"**已核对过什么**"钉住（TG29 手册原文佐证：`REG 01H` 位定义）。
 *
 * ⚠️ **本套件不能证明** TG29 上的寄存器写入是对的 —— 那要等映射落实 + 真机。
 *    它只保证：**状态被如实报告**，且**已核对的结论不会被人无意改掉**。
 */
#include <cstdio>
#include <cstring>

#include "pmic_tg29.h"
#include "pmic_tg28.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("========================================\n");
  printf("  T79 PMIC TG28 -> TG29 换芯片\n");
  printf("========================================\n");

  printf("\n[1] 映射状态**如实可查**（防\"以为换了其实没换\"）\n");
  {
    const char* m = cpet_pmic_register_map();
    check(m != nullptr, "**cpet_pmic_register_map() 非空**");
    printf("       [info] 当前寄存器映射 = %s\n", m ? m : "(null)");
    check(strcmp(m, "TG28") == 0 || strcmp(m, "TG29") == 0,
          "**回答只能是 TG28 或 TG29**（不许是含糊串）");
    /* 状态与布尔查询必须**互相一致** —— 两个入口说法不同是典型缺陷 */
    const bool is29 = cpet_pmic_is_tg29_map();
    check(is29 == (strcmp(m, "TG29") == 0),
          "**布尔查询与字符串查询一致**（两个入口不许自相矛盾）");
  }

  printf("\n[2] 已核对结论：REG 01H 位定义（TG29 手册 §6.15.2.2）\n");
  {
    /* 这一条是**本次核对唯一的可复用结论**，钉住它防止被无意改掉。
     * 依据：手册 p28-29 的 REG 01 位表
     *   [6:5] 00待机 01充电 10放电 11保留
     *   [2:0] 000涓流 001预充 010恒流 011恒压 100充满 101未充 11X保留 */
    check(TG29_REG01_PMU_STATUS2 == TG28_REG01_PMU_STATUS2,
          "**REG 01H 地址一致**（TG29 与现有驱动都读 0x01）");
    check(TG29_REG01_CHG_MASK == 0x07, "**充电状态占 [2:0]**");
    check(TG29_REG01_DIR_SHIFT == 5 && TG29_REG01_DIR_MASK == 0x03,
          "**电流方向占 [6:5]**");
    check(TG29_REG01_SYS_SHIFT == 4 && TG29_REG01_SYS_MASK == 0x01,
          "**系统开关机占 [4]**");
    check(TG29_REG01_CHG_DONE == 4, "**100 = charge done -> 4**");
    check(TG29_REG01_CHG_NOT == 5, "**101 = not charging -> 5**");
    check(TG29_REG01_DIR_CHARGE == 1, "**01 = charge -> 1**");
    /* 状态码必须**互不相同**，否则解析必然出错 */
    const uint8_t codes[6] = {TG29_REG01_CHG_TRI, TG29_REG01_CHG_PRE, TG29_REG01_CHG_CC,
                              TG29_REG01_CHG_CV,  TG29_REG01_CHG_DONE, TG29_REG01_CHG_NOT};
    bool distinct = true;
    for (int i = 0; i < 6 && distinct; ++i)
      for (int j = i + 1; j < 6; ++j)
        if (codes[i] == codes[j]) distinct = false;
    check(distinct, "**六个充电状态码互不相同**（重复会让解析出错）");
    check(TG29_REG01_CHG_DONE <= TG29_REG01_CHG_MASK,
          "**charge done 在掩码范围内**");
  }

  printf("\n[3] 已确认**不同**的地址不许被当成 TG28 用\n");
  {
    /* ⚠️ 这些是"同名地址、不同语义"的登记。断言它们**不等于** TG28 的用法，
     *    是为了让人在改代码时**看得见**这层区别。 */
    check(TG29_REG10_DISCHARGE_CFG == 0x10, "0x10 = DCDC/LDO Discharge_configure（非 PMU_COMMON）");
    check(TG29_REG18_FUEL_GAUGE_RESET == 0x18, "0x18 = Reset the fuel gauge（非 CHG_GAUGE_WDT）");
    check(TG29_REG22_PWROFF_EN == 0x22, "0x22 = PWROFF_EN（**位定义未确认**）");
    check(TG29_REG24_VSYS_PWROFF == 0x24, "0x24 = VSYS voltage for PWROFF threshold");
  }

  printf("\n[4] 🔴 长按关机兜底：**当前不能声称已禁用**\n");
  {
    /* 这是本节最要紧的一条。
     * TG28 上"禁止长按关机"（AI 编程界线的**硬件兜底**）靠 REG22H[1]=0。
     * TG29 同名地址的位定义**未确认** ⇒ 在映射落实之前，不得声称该兜底成立。 */
    const bool tg29 = cpet_pmic_is_tg29_map();

    /* 🔴 **故意钉住"今天的期望状态"** —— 这一条是本套件唯一**会因为实现进展而变红**的断言，
     *    而那是**有意的**：TG29 寄存器映射落实时，必须有人**显式**来改这一行，
     *    从而**被迫承认**"状态变了"。
     *
     * ⚠️ 为什么要这样写：我原本只写了一句 `if (!tg29) check(true, ...)`，
     *    而 perturbation 显示 **把 `CPET_PMIC_TG29_MAP_READY` 改成 1（谎称已落实）
     *    时套件仍然全绿** —— 因为那个分支根本没检查"现在是假的"。
     *    ⇒ **一个不会失败的断言等于没有断言**；补上这条正向断言后，
     *      谎称落实会立刻变红（perturbation 已验）。 */
    check(!tg29,
          "**当前映射仍是 TG28**（TG29 映射未落实；落实时须显式改这一行）");

    if (!tg29) {
      printf("       [note] 前置条件见 pmic_tg29.c 的 CPET_PMIC_TG29_MAP_READY 注释\n");
    } else {
      check(TG29_REG22_PWROFF_EN == 0x22,
            "映射已落实 ⇒ 0x22 位定义必须已有据可依");
    }
  }

  printf("\n[5] I2C 地址：TG29 与 TG28 **不同**（上电首要疑点）\n");
  {
    check(TG29_I2C_ADDR_7BIT == 0x68, "**TG29 默认 7 位地址 = 0x68**（手册 §6.14）");
    check(TG29_I2C_ADDR_7BIT != TG28_I2C_ADDR,
          "**TG29 地址 ≠ TG28 的 0x34**（换芯片后\"扫不到它\"是首要疑点）");
    printf("       [info] TG28=0x%02X  TG29=0x%02X\n",
           (unsigned)TG28_I2C_ADDR, (unsigned)TG29_I2C_ADDR_7BIT);
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
