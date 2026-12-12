#pragma once
/**
 * @file pmic_tg29.h
 * @brief **TG29 是新的目标 PMIC**（TG28-ESP 已被替换）——
 *        本文件是"**哪些寄存器已被核对、哪些还是 TG28 的**"的**单一真源**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 背景：硬件已把充电芯片从 TG28-ESP 换成 TG29
 * ══════════════════════════════════════════════════════════════════════════
 * 来源：`00_charter/broadcast_TG28_to_TG29.json`（BC-20261011-01，架构级）。
 * 器件：X-Powers **TG29**（立创 C55650173，**QFN-52 6×6**；TG28-ESP 为 QFN-40 5×5）。
 *
 * 固件侧行动项（广播原文，P0）：
 * > **暂停**基于 TG28 手册的寄存器实现（充电/输入限流/TS/JEITA/PWROK/UVP）；
 * > 等 TG29 寄存器映射与上电序列后再写
 *
 * ⚠️ **为什么必须暂停而不是"照着改"**：TG29 的寄存器映射与 TG28 **大面积不同**。
 *    实测对照（本文件下方的表）显示，同名地址的语义在多个关键点上已经错位。
 *    **猜一个寄存器映射写进充电/电源路径，比留着不写危险得多** ——
 *    电源路径配错可能让系统在电池耗尽时起不来，而这类错误**不会在编译期或静默日志里暴露**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * ✅ 已核对（有 TG29 手册原文佐证，来自 `30_hardware_tools/tg29/tg29_text.txt`）
 * ══════════════════════════════════════════════════════════════════════════
 *
 * **`REG 01H`（PMU status2）的位定义与现有驱动完全一致** —— §6.15.2.2，手册 p28-29：
 *
 * | 位    | 含义 |
 * |-------|------|
 * | `[7]`   | Reserved |
 * | `[6:5]` | Battery Current Direction：`00` Standby · `01` charge · `10` discharge · `11` Reserved |
 * | `[4]`   | System status：`0` power off · `1` power on |
 * | `[3]`   | VINDPM status |
 * | `[2:0]` | charging status：`000` tri_charge · `001` pre_charge · `010` CC · `011` CV · `100` charge done · `101` not charging · `11X` Reserved |
 *
 * ⇒ **充电状态读取这条路在 TG29 上仍然成立**，`tg28_charging_status()` 的位解释
 *    **无需改动**。这是本次核对唯一的"可以放心复用"的结论。
 *
 * ⚠️ **措辞要点**：本文件**不声称**"TG29 与 TG28 位定义相同" ——
 *    **本地没有 TG28 手册文本可比对**。能声称的是：
 *    "**现有代码的位解释与 TG29 手册一致**"（这是可比对的那一侧）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 已确认**不同**（不要照搬 TG28 的语义）
 * ══════════════════════════════════════════════════════════════════════════
 *
 * | 地址   | TG28 驱动里的语义（`pmic_tg28.h`）| TG29 手册（§6.15.1）|
 * |--------|-----------------------------------|---------------------|
 * | `0x10` | PMU_COMMON（软关机 / 重启 / PWROK）| **DCDC/LDO Discharge_configure** |
 * | `0x18` | CHG_GAUGE_WDT（看门狗 / 电芯充电）| **Reset the fuel gauge** |
 * | `0x22` | PWROFF_EN（长按关机在 `[1]`）| PWROFF_EN（**位定义尚未读**）|
 * | `0x24` | VSYS_PWROFF 门限 | VSYS voltage for PWROFF threshold |
 *
 * ⚠️ **`0x22` 是最要紧的一条**：TG28 上"**禁止长按关机**"（AI 编程界线的**硬件兜底**）
 *    靠写 `REG22H[1] = 0`。TG29 的这个寄存器**地址同名但位定义未确认** ⇒
 *    **在那条确认之前，不能声称"长按关机已被禁用"**。详见下文的运行时开关。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 仍未落实（广播 open_items 的固件部分）
 * ══════════════════════════════════════════════════════════════════════════
 *  · `0x16` 输入电压限 · `0x17` 输入电流限 · `0x1B` 低电警告
 *  · `0x1E` **Boost configure**（TG29 新增：内置 BOOST，`REG13H[0]=1` 使 RBFET 输出到 VBUS，
 *    限流由 `reg1EH[1:0]` 设 —— 这是 TG29 取代外部 OTG 升压的结构性优势）
 *  · `0x50~0x58` TS / JEITA · `0x61` Iprechg · `0x62` ICC · `0x63` Iterm · `0x64` CV
 *  · `0x67` 充电超时 · `0x70` CHGLED
 *  · `0x20/0x21` PWRON/PWROFF status · `0x25` Sleep/Wakeup · `0x26` IRQ/OFF/ON levels
 *  · `0x27` Soft Poweroff · `0x28~0x2A` Auto Sleep map · `0x2B~0x2F` Fast pwron
 *  · **上电序列**（`REG2BH~REG2FH` 配 DCDC/LDO 启动；`REG2FH[5]` 快速上电）
 */
#ifndef CPET_PMIC_TG29_H
#define CPET_PMIC_TG29_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ══════════════ TG29 在 I2C 上的地址 ══════════════
 * ⚠️ 手册 p? §6.14：默认从地址 **0x68/0x69**（7 位）。
 *    而**现有 TG28 驱动用的是 0x34** —— 两者**不同**，
 *    所以"换芯片后 I2C 找不到它"本身就是一个**上电首要疑点**。 */
#define TG29_I2C_ADDR_7BIT      0x68  /* 手册：default address 0x68/0x69 */
#define TG29_I2C_ADDR_ALT       0x69

/* ══════════════ ✅ 已核对：REG 01H 位定义（§6.15.2.2）══════════════
 * 这些常量是"**已核对**"的机器可读形式；`pmic_tg28.c` 的位解释必须与它们一致。 */
#define TG29_REG01_PMU_STATUS2        0x01

#define TG29_REG01_DIR_SHIFT          5
#define TG29_REG01_DIR_MASK           0x03
#define TG29_REG01_DIR_STANDBY        0x00
#define TG29_REG01_DIR_CHARGE         0x01
#define TG29_REG01_DIR_DISCHARGE      0x02

#define TG29_REG01_SYS_SHIFT          4
#define TG29_REG01_SYS_MASK           0x01

#define TG29_REG01_CHG_SHIFT          0
#define TG29_REG01_CHG_MASK           0x07
#define TG29_REG01_CHG_TRI            0x00  /* tri_charge */
#define TG29_REG01_CHG_PRE            0x01  /* pre_charge */
#define TG29_REG01_CHG_CC             0x02  /* constant charge */
#define TG29_REG01_CHG_CV             0x03  /* constant voltage */
#define TG29_REG01_CHG_DONE           0x04  /* charge done */
#define TG29_REG01_CHG_NOT            0x05  /* not charging */

/* ══════════════ 🔴 已确认不同：同名地址、不同语义（防误用）══════════════
 * 列在这里是为了让"照搬 TG28 语义"这件事**看得见**。 */
#define TG29_REG10_DISCHARGE_CFG      0x10  /* ≠ TG28 的 PMU_COMMON */
#define TG29_REG18_FUEL_GAUGE_RESET   0x18  /* ≠ TG28 的 CHG_GAUGE_WDT */
#define TG29_REG22_PWROFF_EN          0x22  /* 位定义**未确认** —— 见 cpet_pmic_path() */
#define TG29_REG24_VSYS_PWROFF        0x24

/* ══════════════ 🔴 TG29 关键差异：内置 BOOST 与 CC 逻辑 ══════════════ */
#define TG29_REG13_BOOST_CTRL         0x13  /* [0]=1 使 RBFET 输出到 VBUS（自产 5V）*/
#define TG29_REG1E_BOOST_CFG          0x1E  /* [1:0] boost 模式下 RBFET 的输出限流 */

/**
 * @brief 该固件当前是按哪颗 PMIC 的寄存器映射在跑？
 *
 * 🔴 为什么需要它在**运行期**可查：广播说固件侧"**暂停** TG28 寄存器实现"，
 *    而在 TG29 映射落实之前，**固件里跑的就是 TG28 的映射**。
 *    如果没有人能在运行期问出这件事，就会发生
 *    "**以为在跑 TG29 映射，其实在按 TG28 写寄存器**"这种最坏情况 ——
 *    而它**不报错**，只是行为不对（同本项目反复修的静默缺陷同类）。
 *
 * @return "TG28"（当前，映射未落实）或 "TG29"（映射落实后）
 */
const char* cpet_pmic_register_map(void);

/**
 * @brief 当前固件是否**已**按 TG29 映射配置电源/充电？
 *
 * ⚠️ 在它返回 true 之前：
 *   · **不得**声称"长按关机已被禁用"（那是 TG28 的 `REG22H[1]`，TG29 位定义未确认）；
 *   · **不得**把 TG29 版固件送产（广播 §五：未闭环前不得送产）。
 */
bool cpet_pmic_is_tg29_map(void);

#ifdef __cplusplus
}
#endif
#endif /* CPET_PMIC_TG29_H */
