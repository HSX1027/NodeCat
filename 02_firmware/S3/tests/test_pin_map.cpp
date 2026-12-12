/**
 * @file test_pin_map.cpp
 * @brief 板级引脚知识表（T78）—— 并**证明它能作为 AI 知识的载体**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这套件要证明的三件事
 * ══════════════════════════════════════════════════════════════════════════
 * ① **表与 `cpet_pins.h` 一致** —— 且**不只靠 static_assert**
 *    （static_assert 保证"表里那几条"对；这里保证**没有漏**：
 *     每一根被产品引用的引脚宏都必须在表里出现）
 * ② **渲染是安全的** —— 长度自报一致、**不静默截断**、缓冲不足时**返回所需长度**
 * ③ **它真的是给 AI 的知识** —— 渲染文本包含**每一条**引脚，且带上了那些
 *    "不知道就会做错判断"的约束（IO_MUX 名称交叉 · GPIO44 已复用 · PICO 低=上电）
 *
 * ⚠️ 这套件**不能**证明"AI 看懂了吗" —— 那要靠真机上看它生成的规则对不对。
 *    这里只保证**给出的材料是完整且正确的**。
 */
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>

#include "pin_map.h"
#include "cpet_pins.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 产品引用的**全部**引脚宏 —— 漏一个就会让 AI 的地图缺一块 */
struct pin_expect_t { const char* macro; int gpio; };
static const pin_expect_t kExpect[] = {
  {"CPET_I2C0_SDA_GPIO",   1},  {"CPET_I2C0_SCL_GPIO",   2},
  {"CPET_S3_WAKE_GPIO",   21},  {"CPET_LCD_TE_GPIO",     5},
  {"CPET_LCD_CS_GPIO",     9},  {"CPET_LCD_CLK_GPIO",   10},
  {"CPET_LCD_SIO0_GPIO",  11},  {"CPET_LCD_SIO1_GPIO",  12},
  {"CPET_LCD_SIO2_GPIO",  13},  {"CPET_LCD_SIO3_GPIO",  14},
  {"CPET_I2S_BCLK_GPIO",  17},  {"CPET_I2S_LRCK_GPIO",  18},
  {"CPET_I2S_MCK_GPIO",   47},  {"CPET_I2S_DIN_GPIO",   48},
  {"CPET_SDMMC_CLK_GPIO",  3},  {"CPET_SDMMC_CMD_GPIO",  6},
  {"CPET_SDMMC_D0_GPIO",   7},  {"CPET_SDMMC_D1_GPIO",   8},
  {"CPET_SDMMC_D2_GPIO",  38},  {"CPET_SDMMC_D3_GPIO",   4},
  {"CPET_HSPI_CS_GPIO",   42},  {"CPET_HSPI_CLK_GPIO",  39},
  {"CPET_HSPI_MOSI_GPIO", 40},  {"CPET_HSPI_MISO_GPIO", 41},
  {"CPET_PICO_INT_GPIO",  46},  {"CPET_UART0_TXD_GPIO", 43},
  {"CPET_USB_DM_GPIO",    19},  {"CPET_USB_DP_GPIO",    20},
};

/* 这些宏必须**在表里**（用名字核对，因为它们是产品源码的锚点） */
static const char* const kMustBeInTable[] = {
  "CPET_I2C0_SDA_GPIO", "CPET_I2C0_SCL_GPIO",
  "CPET_S3_WAKE_GPIO", "CPET_LCD_TE_GPIO", "CPET_LCD_CS_GPIO", "CPET_LCD_CLK_GPIO",
  "CPET_LCD_SIO0_GPIO", "CPET_LCD_SIO1_GPIO", "CPET_LCD_SIO2_GPIO", "CPET_LCD_SIO3_GPIO",
  "CPET_I2S_BCLK_GPIO", "CPET_I2S_LRCK_GPIO", "CPET_I2S_MCK_GPIO", "CPET_I2S_DIN_GPIO",
  "CPET_SDMMC_CLK_GPIO", "CPET_SDMMC_CMD_GPIO", "CPET_SDMMC_D0_GPIO",
  "CPET_SDMMC_D1_GPIO", "CPET_SDMMC_D2_GPIO", "CPET_SDMMC_D3_GPIO",
  "CPET_HSPI_CS_GPIO", "CPET_HSPI_CLK_GPIO", "CPET_HSPI_MOSI_GPIO", "CPET_HSPI_MISO_GPIO",
  "CPET_PICO_INT_GPIO", "CPET_UART0_TXD_GPIO",
  "CPET_USB_DM_GPIO", "CPET_USB_DP_GPIO",
};

/* 那些"不知道就会做错判断"的约束 —— 地图里必须出现 */
static const char* const kMustBeExplained[] = {
  "IO_MUX",          /* GPIO47/48 属 SPI0/1 的 IO_MUX 组 */
  "名称交叉",         /* 47/48 在手册里的 F0 名是反的 */
  "U0RXD",           /* GPIO44 是 UART0 RX，板上悬空未使用 */
  "低=上电",          /* PICO 域使能是低有效 —— 与直觉相反 */
  "PICO",            /* 传感器在 PICO 侧，S3 不直接访问 */
  "跨域",             /* HSPI/PICO_INT 是跨域信号，有倒灌约束 */
  "LRCK = MCLK/256", /* ES7210 的分频硬约束 */
};

int main() {
  printf("========================================\n");
  printf("  T78 pin_map 引脚知识表\n");
  printf("========================================\n");

  size_t n = 0;
  const pin_entry_t* tab = pin_map_all(&n);

  printf("\n[1] 表的基本形态\n");
  check(tab != nullptr, "**pin_map_all() 非空**");
  check(n > 0, "**条目数 > 0**（空表会让后面所有断言变成空转）");
  printf("       [info] 条目数 = %u\n", (unsigned)n);

  /* 表里的 GPIO 号必须**与 cpet_pins.h 的宏逐一相同** ——
   * static_assert 已在编译期保证，这里给出**运行期**的第二次核对，
   * 因为 static_assert 只在"表里那几条"上生效，而下面 [2] 查**有没有漏**。 */
  printf("\n[2] 与 cpet_pins.h 一致（运行期复核，且查漏项）\n");
  {
    int mismatched = 0, missing = 0;
    for (const pin_expect_t& e : kExpect) {
      bool found = false;
      for (size_t i = 0; i < n; ++i) {
        if (tab[i].gpio == e.gpio) { found = true; break; }
      }
      if (!found) { ++mismatched; printf("       [miss] %s (GPIO%d) 不在表里\n", e.macro, e.gpio); }
    }
    check(mismatched == 0, "**每一条期望的引脚号都在表里**（漏一条地图就缺一块）");

    /* 🔴 调用模块自带的校验器：这是"表 ↔ cpet_pins.h"的**官方**守卫。
     * 用产品宏（而不是本文件里的字面量）去比，所以**改宏不改表必红**。 */
    char detail[2048];
    const size_t bad = pin_map_check_against_pins(detail, sizeof(detail));
    check(bad == 0, "**pin_map_check_against_pins() == 0**（表与 cpet_pins.h 一致）");
    if (bad != 0) printf("       [detail]\n%s\n", detail);
    printf("       [info] 期望 %u 条，缺失 %d 条\n",
           (unsigned)(sizeof(kExpect)/sizeof(kExpect[0])), mismatched);

    /* 名字核对：表里的 name 字段应与产品宏名一致 */
    for (const char* want : kMustBeInTable) {
      bool found = false;
      for (size_t i = 0; i < n; ++i) {
        if (tab[i].name && strcmp(tab[i].name, want) == 0) { found = true; break; }
      }
      if (!found) { ++missing; printf("       [miss-name] %s 的名字没出现在表里\n", want); }
    }
    check(missing == 0, "**每个引脚宏名都出现在表里**（便于与源码对照）");
  }

  printf("\n[3] 不静默截断（本项目反复修的缺陷形状）\n");
  const size_t need = pin_map_prompt_len();
  {
    check(need > 0, "**pin_map_prompt_len() > 0**");
    printf("       [info] 完整渲染需要 %u 字节\n", (unsigned)need);

    char big[16384];
    const size_t wrote = pin_map_render_for_prompt(big, sizeof(big));
    check(wrote == need, "**够大时 wrote == need**（长度自报一致）");
    check(strlen(big) == need, "**strlen == need**（没有被 NUL 提前截断）");

    /* 🔴 关键：缓冲**故意小**时，必须返回**所需长度**，而不是"我写了多少" */
    char small[64];
    memset(small, 0xAA, sizeof(small));
    const size_t wrote_small = pin_map_render_for_prompt(small, sizeof(small));
    check(wrote_small == need,
          "**缓冲不足时仍返回【所需长度】**（调用方能据此发现截断）");
    check(strlen(small) < sizeof(small),
          "**小缓冲里仍是合法 C 串**（没有越界、没有丢 NUL）");
    printf("       [info] 小缓冲实际写入 %u 字节，声称需要 %u\n",
           (unsigned)strlen(small), (unsigned)wrote_small);
  }

  printf("\n[4] 渲染文本真的带上了硬件事实\n");
  {
    char* big = (char*)malloc(need + 1);
    check(big != nullptr, "能分配渲染缓冲");
    if (big) {
      const size_t wrote = pin_map_render_for_prompt(big, need + 1);
      check(wrote == need, "渲染长度正确");
      std::string s(big, wrote);

      /* 每一根引脚都必须出现在文本里 */
      int absent = 0;
      for (size_t i = 0; i < n; ++i) {
        if (tab[i].name && s.find(tab[i].name) == std::string::npos) {
          ++absent; printf("       [absent] %s 没出现在渲染文本里\n", tab[i].name);
        }
      }
      check(absent == 0, "**每一根引脚都出现在渲染文本里**");

      /* 那些"不知道就会做错判断"的约束 */
      int why_missing = 0;
      for (const char* w : kMustBeExplained) {
        if (s.find(w) == std::string::npos) {
          ++why_missing; printf("       [why-missing] 渲染文本里没有 \"%s\"\n", w);
        }
      }
      check(why_missing == 0,
            "**关键约束都在**（IO_MUX/名称交叉/U0RXD/低=上电/跨域/ES7210 分频）");

      /* 行数 == 条目数：一行一根，便于模型按行读 */
      size_t lines = 0;
      for (char c : s) if (c == '\n') ++lines;
      check(lines == n, "**行数 == 条目数**（一行一根，模型可按行解析）");
      printf("       [info] 行数 = %u, 条目数 = %u\n", (unsigned)lines, (unsigned)n);

      free(big);
    }
  }

  printf("\n[5] 只读性：没有任何配置入口\n");
  {
    /* 这一条**无法失败**，如实标注：C 语言里"不存在某个函数"无法在运行期断言，
     * 它由**链接期**保证 —— 若有人加了 pin_map_set() 而没人调用，
     * audit_orphans 的 [3] 段会报"零调用者"，那才是它的守卫。
     * 这里只做一个**接口形状**的检查：返回的是 const 指针。 */
    const pin_entry_t* t2 = pin_map_all(nullptr);
    check(t2 == tab, "**pin_map_all(nullptr) 不崩且返回同一张表**（count 参数可为空）");
    printf("       [note] 【无法配置引脚】由接口设计保证（返回 const、无 setter）。\n");
    printf("              此性质无法在运行期断言；守卫在 audit_orphans 的零调用者检查。\n");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
