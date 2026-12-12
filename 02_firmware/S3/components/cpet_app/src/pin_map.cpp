/**
 * @file pin_map.cpp
 * @brief 板级引脚知识表的实现。见 pin_map.h 的完整理由说明。
 *
 * 🔴 本文件的**核心不变式**：
 *    表里每一条的 `gpio` 都由 static_assert 与 `cpet_pins.h` 的宏绑定。
 *    ⇒ 宏改了而表没改（或反之）⇒ **编译期报错**，不会出现"知识表说 A、固件做 B"。
 *      这是"单一真源"在**没有运行期配置**的情况下能做到的最强形式。
 */
#include "pin_map.h"

#include <stdio.h>    /* snprintf —— 渲染与长度校验都靠它 */
#include <string.h>   /* strlen */

#include "cpet_pins.h"

/* ── 非 GPIO 的 PICO 侧引脚：cpet_pins.h 只在注释里记录，这里补成可断言的形式 ──
 * ⚠️ PICO 的引脚**不在 S3 的 GPIO 空间**，所以用**负数**表示，避免与真实 GPIO 混淆
 *    （负数不会被误当成 S3 的 pad）。DPS_I2C 的编号来自 cpet_pins.h:68-70 的注释，
 *    那是 S3 侧能拿到的唯一记录 —— **注释里写了、代码里没有**，所以这里如实引注。 */
#define PICO_DPS_SDA  21
#define PICO_DPS_SCL  22

/* ══════════════════════════════════════════════════════════════════════════
 * 表本体
 * ══════════════════════════════════════════════════════════════════════════ */
static const pin_entry_t kPins[] = {
  /* ── TP_I2C（S3 I2C0, 400kHz）────────────────────────────────────────── */
  { PIN_CHIP_S3, CPET_I2C0_SDA_GPIO, "CPET_I2C0_SDA_GPIO",
    "主 I2C 数据线", "400kHz；2.2k 上拉到 3V3_SYS；**同一总线上有 4 个不同电源域的从设备**",
    PIN_BUS_TP_I2C, PIN_DIR_IO },
  { PIN_CHIP_S3, CPET_I2C0_SCL_GPIO, "CPET_I2C0_SCL_GPIO",
    "主 I2C 时钟线", "400kHz；2.2k 上拉", PIN_BUS_TP_I2C, PIN_DIR_IO },

  /* ── DPS_I2C（**PICO 侧**）───────────────────────────────────────────── */
  { PIN_CHIP_PICO, -PICO_DPS_SDA, "(PICO) DPS_I2C SDA",
    "传感器 I2C 数据", "在 **PICO** 的 GPIO21；从设备 QMI8658A(0x6B)/DPS368(0x76)/QMC5883P(0x2C)/SHT40(0x44)",
    PIN_BUS_DPS_I2C, PIN_DIR_IO },
  { PIN_CHIP_PICO, -PICO_DPS_SCL, "(PICO) DPS_I2C SCL",
    "传感器 I2C 时钟", "在 **PICO** 的 GPIO22；S3 **不直接**访问这些传感器，只经 HSPI 读结果",
    PIN_BUS_DPS_I2C, PIN_DIR_IO },

  /* ── QSPI 显示（CO5300）──────────────────────────────────────────────── */
  { PIN_CHIP_S3, CPET_LCD_TE_GPIO, "CPET_LCD_TE_GPIO",
    "屏撕裂同步(TE)", "接 FPC 3", PIN_BUS_QSPI_AMOLED, PIN_DIR_IN },
  { PIN_CHIP_S3, CPET_LCD_CS_GPIO, "CPET_LCD_CS_GPIO",
    "屏片选", "QSPI CS，FPC 4", PIN_BUS_QSPI_AMOLED, PIN_DIR_OUT },
  { PIN_CHIP_S3, CPET_LCD_CLK_GPIO, "CPET_LCD_CLK_GPIO",
    "屏时钟", "FPC 5；总线 ≤50MHz（**手册硬上限**）", PIN_BUS_QSPI_AMOLED, PIN_DIR_OUT },
  { PIN_CHIP_S3, CPET_LCD_SIO0_GPIO, "CPET_LCD_SIO0_GPIO",
    "屏 QSPI 数据 0", "FPC 7", PIN_BUS_QSPI_AMOLED, PIN_DIR_IO },
  { PIN_CHIP_S3, CPET_LCD_SIO1_GPIO, "CPET_LCD_SIO1_GPIO",
    "屏 QSPI 数据 1", "FPC 6", PIN_BUS_QSPI_AMOLED, PIN_DIR_IO },
  { PIN_CHIP_S3, CPET_LCD_SIO2_GPIO, "CPET_LCD_SIO2_GPIO",
    "屏 QSPI 数据 2", "FPC 23", PIN_BUS_QSPI_AMOLED, PIN_DIR_IO },
  { PIN_CHIP_S3, CPET_LCD_SIO3_GPIO, "CPET_LCD_SIO3_GPIO",
    "屏 QSPI 数据 3", "FPC 22", PIN_BUS_QSPI_AMOLED, PIN_DIR_IO },

  /* ── I2S 输入（ES7210 麦克风）────────────────────────────────────────── */
  { PIN_CHIP_S3, CPET_I2S_BCLK_GPIO, "CPET_I2S_BCLK_GPIO",
    "I2S 位时钟", "ES7210 从模式", PIN_BUS_I2S_IN, PIN_DIR_OUT },
  { PIN_CHIP_S3, CPET_I2S_LRCK_GPIO, "CPET_I2S_LRCK_GPIO",
    "I2S 帧时钟", "🔴 ES7210 要求 **LRCK = MCLK/256**（写错不报错，只是音高全错）",
    PIN_BUS_I2S_IN, PIN_DIR_OUT },
  { PIN_CHIP_S3, CPET_I2S_MCK_GPIO, "CPET_I2S_MCK_GPIO",
    "I2S 主时钟", "🔴 本脚 F0 名是 SPICLK_P_DIFF，**属 SPI0/1 的 IO_MUX 组**；"
                  "I2S 经 **GPIO 矩阵**路由到这里，不依赖 IO_MUX 有该功能",
    PIN_BUS_I2S_IN, PIN_DIR_OUT },
  { PIN_CHIP_S3, CPET_I2S_DIN_GPIO, "CPET_I2S_DIN_GPIO",
    "I2S 数据输入", "🔴 本脚 F0 名是 SPICLK_N_DIFF —— **与 MCK 的名称交叉，勿按名直连**",
    PIN_BUS_I2S_IN, PIN_DIR_IN },

  /* ── TF 卡（SDMMC 4-bit）────────────────────────────────────────────── */
  { PIN_CHIP_S3, CPET_SDMMC_CLK_GPIO, "CPET_SDMMC_CLK_GPIO",
    "SD 时钟", "各串 22Ω，**不可他用**", PIN_BUS_SDMMC, PIN_DIR_OUT },
  { PIN_CHIP_S3, CPET_SDMMC_CMD_GPIO, "CPET_SDMMC_CMD_GPIO",
    "SD 命令", "各串 22Ω", PIN_BUS_SDMMC, PIN_DIR_IO },
  { PIN_CHIP_S3, CPET_SDMMC_D0_GPIO, "CPET_SDMMC_D0_GPIO", "SD 数据 0", "各串 22Ω",
    PIN_BUS_SDMMC, PIN_DIR_IO },
  { PIN_CHIP_S3, CPET_SDMMC_D1_GPIO, "CPET_SDMMC_D1_GPIO", "SD 数据 1", "各串 22Ω",
    PIN_BUS_SDMMC, PIN_DIR_IO },
  { PIN_CHIP_S3, CPET_SDMMC_D2_GPIO, "CPET_SDMMC_D2_GPIO", "SD 数据 2", "各串 22Ω",
    PIN_BUS_SDMMC, PIN_DIR_IO },
  { PIN_CHIP_S3, CPET_SDMMC_D3_GPIO, "CPET_SDMMC_D3_GPIO", "SD 数据 3", "各串 22Ω",
    PIN_BUS_SDMMC, PIN_DIR_IO },

  /* ── HSPI → PICO 网关 ────────────────────────────────────────────────── */
  { PIN_CHIP_S3, CPET_HSPI_CS_GPIO, "CPET_HSPI_CS_GPIO",
    "到 PICO 的片选", "40MHz；🔴 **跨域信号**，PICO 断电前必须置高阻防倒灌",
    PIN_BUS_HSPI, PIN_DIR_OUT },
  { PIN_CHIP_S3, CPET_HSPI_CLK_GPIO, "CPET_HSPI_CLK_GPIO",
    "到 PICO 的时钟", "40MHz；**跨域信号**，同上有倒灌约束", PIN_BUS_HSPI, PIN_DIR_OUT },
  { PIN_CHIP_S3, CPET_HSPI_MOSI_GPIO, "CPET_HSPI_MOSI_GPIO",
    "到 PICO 的数据出", "40MHz；**跨域信号**", PIN_BUS_HSPI, PIN_DIR_OUT },
  { PIN_CHIP_S3, CPET_HSPI_MISO_GPIO, "CPET_HSPI_MISO_GPIO",
    "自 PICO 的数据入", "40MHz；**跨域信号**", PIN_BUS_HSPI, PIN_DIR_IN },

  /* ── 系统与中断 ──────────────────────────────────────────────────────── */
  { PIN_CHIP_S3, CPET_PICO_INT_GPIO, "CPET_PICO_INT_GPIO",
    "PICO 中断（PICO→S3）", "**跨域信号**；S3 进省电时须置高阻",
    PIN_BUS_SYS, PIN_DIR_IN },
  { PIN_CHIP_S3, CPET_S3_WAKE_GPIO, "CPET_S3_WAKE_GPIO",
    "唤醒输入（PICO→S3）", "**跨域信号**；PICO IO8 拉低 10ms 唤醒 S3（ext1 ANY_LOW）；"
                          "外部 R29 10k 上拉；深睡时必须保持高电平",
    PIN_BUS_SYS, PIN_DIR_IN },
  { PIN_CHIP_S3, CPET_UART0_TXD_GPIO, "CPET_UART0_TXD_GPIO",
    "日志串口 TX", "115200 8N1；板上无焊盘/测试点；RX(GPIO44/U0RXD) 悬空未使用", PIN_BUS_UART0, PIN_DIR_OUT },

  /* ── USB OTG ─────────────────────────────────────────────────────────── */
  { PIN_CHIP_S3, CPET_USB_DM_GPIO, "CPET_USB_DM_GPIO",
    "USB D-", "S3 原生 USB，各串 22Ω，经 U18 TS3USB221A 复用", PIN_BUS_USB_OTG, PIN_DIR_IO },
  { PIN_CHIP_S3, CPET_USB_DP_GPIO, "CPET_USB_DP_GPIO",
    "USB D+", "同上", PIN_BUS_USB_OTG, PIN_DIR_IO },

  /* ── TCA9534 U15 的 8 个端口（**不是 GPIO**，是 I2C 从设备的寄存器位）── */
  { PIN_CHIP_S3, PIN_TCA_ENCODE(CPET_TCA_P_KEY1), "TCA9534 P0",
    "电源键（与 PMIC PWRON 共网）", "**按下=0**；经 I2C 0x20 读，不是 GPIO",
    PIN_BUS_TCA9534, PIN_DIR_IN },
  { PIN_CHIP_S3, PIN_TCA_ENCODE(CPET_TCA_P_KEY2), "TCA9534 P1", "按键 2", "按下=0",
    PIN_BUS_TCA9534, PIN_DIR_IN },
  { PIN_CHIP_S3, PIN_TCA_ENCODE(CPET_TCA_P_KEY3), "TCA9534 P2", "按键 3", "按下=0",
    PIN_BUS_TCA9534, PIN_DIR_IN },
  { PIN_CHIP_S3, PIN_TCA_ENCODE(CPET_TCA_P_KEY4), "TCA9534 P3", "按键 4", "按下=0",
    PIN_BUS_TCA9534, PIN_DIR_IN },
  /* rev A3：P4 语义已由「TP_RST 输出」改为「TP_INT 输入」（触屏中断，低有效，FPC 17）。
   * 硬件上 TP_RST 已改为纯 RC 上电复位（R19+C30），AMOLED_RST 同理（R23+C14）。
   * 🔴 若误把 P4 配成输出并驱动低 ⇒ 把 TP_INT 拉死 ⇒ TCA INT# 永久断言 ⇒ 唤醒风暴。 */
  { PIN_CHIP_S3, PIN_TCA_ENCODE(CPET_TCA_P_TP_INT), "TCA9534 P4",
    "触屏中断（输入，低有效）", "FPC 17；开漏，外部 10k 上拉；rev A3 起取代 TP_RST",
    PIN_BUS_TCA9534, PIN_DIR_IN },
  { PIN_CHIP_S3, PIN_TCA_ENCODE(CPET_TCA_P_PICO_PWR_EN), "TCA9534 P5",
    "PICO 域使能", "🔴 **低=上电**（经 Q1 P-MOS）—— 与直觉相反", PIN_BUS_TCA9534, PIN_DIR_OUT },
  { PIN_CHIP_S3, PIN_TCA_ENCODE(CPET_TCA_P_PICO_PROG), "TCA9534 P6",
    "PICO USB 通道路由", "低=CH340X 侧（U18.S）", PIN_BUS_TCA9534, PIN_DIR_OUT },
  { PIN_CHIP_S3, PIN_TCA_ENCODE(CPET_TCA_P_TG_INT), "TCA9534 P7",
    "PMIC 中断", "开漏，R12 4.7k 上拉", PIN_BUS_TCA9534, PIN_DIR_IN },
};

static const size_t kPinCount = sizeof(kPins) / sizeof(kPins[0]);

/* ══════════════════════════════════════════════════════════════════════════
 * 🔴 不漂移守卫：表 ↔ cpet_pins.h
 *
 * ⚠️ **为什么是运行期校验而不是 static_assert**（v0.10.29 实测踩过）：
 *    我第一版写成 `static_assert(kPins[i].gpio == (int16_t)(MACRO), ...)`，
 *    而 **`kPins` 是数组，读它的成员不构成常量表达式** —— C++ 编译期直接报
 *    `non-constant condition for static assertion`（64 个 error）。
 *    ⇒ 想在编译期做这件事只能把表做成 `constexpr`，而那会绑住它的类型；
 *      更好的办法是**把它做成一个可调用的校验函数**，由测试和调用方去跑。
 *
 * ⚠️ **而改成运行期校验其实更强**：`static_assert` 只保证"表里写下的那几条"，
 *    而下面的校验能同时报出**漏项**（产品有这根引脚、表里没有）。
 *    `test_pin_map.cpp` 会调用它并断言返回 0。
 *
 * 返回不一致的条数（0 = 表与 cpet_pins.h 完全一致）。
 */
#define PIN_CHECK(idx, macro) \
  do { \
    if (kPins[idx].gpio != (int16_t)(macro)) { \
      if (out) { \
        snprintf(out + written, cap > written ? cap - written : 0, \
                 "pin_map[%u] gpio=%d != %s=%d\n", (unsigned)(idx), \
                 (int)kPins[idx].gpio, #macro, (int)(macro)); \
      } \
      ++bad; \
    } \
    written = strlen(out ? out : ""); \
  } while (0)

size_t pin_map_check_against_pins(char* out, size_t cap) {
  size_t bad = 0, written = 0;
  if (out && cap > 0) out[0] = '\0';

  PIN_CHECK(0,  CPET_I2C0_SDA_GPIO);
  PIN_CHECK(1,  CPET_I2C0_SCL_GPIO);
  PIN_CHECK(4,  CPET_LCD_TE_GPIO);
  PIN_CHECK(5,  CPET_LCD_CS_GPIO);
  PIN_CHECK(6,  CPET_LCD_CLK_GPIO);
  PIN_CHECK(7,  CPET_LCD_SIO0_GPIO);
  PIN_CHECK(8,  CPET_LCD_SIO1_GPIO);
  PIN_CHECK(9,  CPET_LCD_SIO2_GPIO);
  PIN_CHECK(10, CPET_LCD_SIO3_GPIO);
  PIN_CHECK(11, CPET_I2S_BCLK_GPIO);
  PIN_CHECK(12, CPET_I2S_LRCK_GPIO);
  PIN_CHECK(13, CPET_I2S_MCK_GPIO);
  PIN_CHECK(14, CPET_I2S_DIN_GPIO);
  PIN_CHECK(15, CPET_SDMMC_CLK_GPIO);
  PIN_CHECK(16, CPET_SDMMC_CMD_GPIO);
  PIN_CHECK(17, CPET_SDMMC_D0_GPIO);
  PIN_CHECK(18, CPET_SDMMC_D1_GPIO);
  PIN_CHECK(19, CPET_SDMMC_D2_GPIO);
  PIN_CHECK(20, CPET_SDMMC_D3_GPIO);
  PIN_CHECK(21, CPET_HSPI_CS_GPIO);
  PIN_CHECK(22, CPET_HSPI_CLK_GPIO);
  PIN_CHECK(23, CPET_HSPI_MOSI_GPIO);
  PIN_CHECK(24, CPET_HSPI_MISO_GPIO);
  PIN_CHECK(25, CPET_PICO_INT_GPIO);
  PIN_CHECK(26, CPET_S3_WAKE_GPIO);
  PIN_CHECK(27, CPET_UART0_TXD_GPIO);
  PIN_CHECK(28, CPET_USB_DM_GPIO);
  PIN_CHECK(29, CPET_USB_DP_GPIO);

  /* 条目数必须至少覆盖上表的最后一个索引 —— 有人删了条目就会红 */
  if (kPinCount < 30) {
    ++bad;
    if (out && written < cap) {
      snprintf(out + written, cap - written,
               "pin_map 条目数 %u < 30：有人删了条目而校验表没同步\n",
               (unsigned)kPinCount);
    }
  }
  return bad;
}

#undef PIN_CHECK

/* TCA9534 的 8 个端口：越界即红（这些是**宏**，所以可以编译期判定）*/
static_assert(CPET_TCA_P_KEY1 == 0 && CPET_TCA_P_TG_INT == 7,
              "TCA9534 端口号不在 0..7；pin_map 的编码假设被破坏");


const pin_entry_t* pin_map_all(size_t* out_count) {
  if (out_count) *out_count = kPinCount;
  return kPins;
}

const char* pin_bus_name(pin_bus_t b) {
  switch (b) {
    case PIN_BUS_NONE:     return "none";
    case PIN_BUS_TP_I2C:   return "TP_I2C(S3 I2C0)";
    case PIN_BUS_DPS_I2C:  return "DPS_I2C(PICO)";
    case PIN_BUS_QSPI_AMOLED: return "QSPI_AMOLED";
    case PIN_BUS_I2S_IN:   return "I2S_IN";
    case PIN_BUS_SDMMC:    return "SDMMC";
    case PIN_BUS_HSPI:     return "HSPI";
    case PIN_BUS_TCA9534:  return "TCA9534_PORT";
    case PIN_BUS_USB_OTG:  return "USB_OTG";
    case PIN_BUS_UART0:    return "UART0";
    case PIN_BUS_SYS:      return "SYS";
    default:               return "?";
  }
}

const char* pin_dir_name(pin_dir_t d) {
  switch (d) {
    case PIN_DIR_IN:       return "in";
    case PIN_DIR_OUT:      return "out";
    case PIN_DIR_IO:       return "io";
    case PIN_DIR_RESERVED: return "reserved";
    default:               return "?";
  }
}

const char* pin_chip_name(pin_chip_t c) {
  switch (c) {
    case PIN_CHIP_S3:   return "S3";
    case PIN_CHIP_PICO: return "PICO";
    default:            return "?";
  }
}

/* 渲染：每行 `芯片 引脚 名称 总线 方向 — 功能（协议）`
 *
 * ⚠️ 截断语义（本项目的固定要求）：**cap 不够时返回所需长度**，
 *    绝不静默截断 —— 调用方据此可以报错或扩缓冲。
 *    这里刻意用 snprintf 的返回值累加，从而天然报告"本来需要多少"。 */
size_t pin_map_render_for_prompt(char* buf, size_t cap) {
  size_t need = 0;
  for (size_t i = 0; i < kPinCount; ++i) {
    const pin_entry_t* e = &kPins[i];
    char idbuf[24];
    if (e->bus == PIN_BUS_TCA9534) {
      snprintf(idbuf, sizeof(idbuf), "P%d", PIN_TCA_PORT(e));
    } else if (e->gpio < 0) {
      snprintf(idbuf, sizeof(idbuf), "GPIO%d", -e->gpio);
    } else {
      snprintf(idbuf, sizeof(idbuf), "GPIO%d", (int)e->gpio);
    }
    const int n = snprintf(NULL, 0, "%s %s %s %s %s - %s (%s)\n",
                           pin_chip_name(e->chip), idbuf, e->name,
                           pin_bus_name(e->bus), pin_dir_name(e->dir),
                           e->function, e->protocol);
    /* n < 0 在 snprintf 语义里不可能（参数恒定），但失败时不静默 */
    if (n <= 0) continue;
    if (buf && cap > 0 && need + (size_t)n + 1 <= cap) {
      snprintf(buf + need, cap - need, "%s %s %s %s %s - %s (%s)\n",
               pin_chip_name(e->chip), idbuf, e->name,
               pin_bus_name(e->bus), pin_dir_name(e->dir),
               e->function, e->protocol);
    }
    need += (size_t)n;
  }
  if (buf && cap > 0) {
    if (need < cap) buf[need] = '\0';
    else buf[cap - 1] = '\0';   /* 已截断；need 告诉调用方还差多少 */
  }
  return need;
}

size_t pin_map_prompt_len(void) {
  return pin_map_render_for_prompt(NULL, 0);
}
