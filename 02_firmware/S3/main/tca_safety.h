/**
 * @file tca_safety.h
 * @brief TCA9534（IO 扩展器 @0x20）**编译期护栏**：引脚身份 + 方向掩码 + 只读判据
 *
 * ════════════════════════════════════════════════════════════════════════════
 * 单一事实源与出处
 * ════════════════════════════════════════════════════════════════════════════
 *   引脚号     : 02_firmware/S3/components/cpet_core/include/cpet_pins.h
 *                （CPET_TCA_P_*；它 include 的 cpet_pins_revA3.h 记着"P4 由
 *                  TP_RST 改 TP_INT"的变更说明）
 *   语义/铁律  : 04_docs/113_硬件设计书_revA3_20261029.md §9
 *                04_docs/105_未确定项关闭_20261023.md
 *                （101 号文曾把 P4 误定为 TP_RST —— 已被 105 号推翻，别照 101 写代码）
 *   寄存器语义 : CONFIG(0x03)  1=输入  0=输出      ← 与"直觉"相反，最容易写错的地方
 *                OUTPUT(0x01)  输出锁存器（写它不会改方向，但会改 P5/P6 的电平）
 *                INPUT (0x00)  只读，反映真实引脚电平
 *                POLARITY(0x02) 输入极性翻转（本板不用）
 *
 * ════════════════════════════════════════════════════════════════════════════
 * 为什么需要这个头文件
 * ════════════════════════════════════════════════════════════════════════════
 * 2026-12-04 审计发现 `touch_bridge.c` 里有两处"把 P4 当 TP_RST 释放复位"的写法，
 * 一处写 REG_OUTPUT（整端口），一处连 REG_CONFIG 都写（把输入改成输出）。
 * 两次都是"整端口写"，只要快照和别处（power_mgr / calib_cli）的写交错，
 * P5（PICO 域使能，低有效）/ P6（USB 通道路由）就会被一起回滚
 * ⇒ PICO 掉电重连、或 USB 枚举失败。
 *
 * 本文件把三件事固定下来，让"写错"在**编译期**就红：
 *   ① P0..P4 / P7 是输入，P5/P6 是输出（_Static_assert 固化，cpet_pins.h 被改坏立刻失败）；
 *   ② TCA_INPUT_MASK = 0x9F、TCA_OUTPUT_MASK = 0x60，代码里不许再出现裸魔数；
 *   ③ 提供只读判据 tca_cfg_inputs_safe() / tca_cfg_pin_is_output()，
 *      任何"写之前先断言方向"的地方都调它，而不是自己移位。
 *
 * 🔴 铁律（违反任何一条都直接导致掉电/唤醒风暴，不是"可能"）：
 *    · P4 = TP_INT（CST820 开漏中断，R20 10k 上拉，低有效）。
 *      配成输出并驱低 ⇒ INT 被永久拉死 ⇒ 触摸端持续认为有事件 ⇒ **唤醒风暴**。
 *    · P0 = KEY1（与 PMIC PWRON 共网）。配成输出并驱低 ⇒ **按住电源键** ⇒ 关机/重启循环。
 *    · P5 = PICO_PWR_EN（低有效，经 Q1 P-MOS）、P6 = PICO_PROG（USB 去 CH340X）。
 *      它们是**真输出**，写错 ⇒ PICO 域断电 / USB 切错通道 ⇒ 枚举失败。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_bit_defs.h" /* BIT(n) —— IDF 的位宏，避免自己再定义一遍 */
#include "cpet_pins.h"    /* CPET_TCA_P_* 与 CPET_ADDR_TCA9534（单一事实源） */

/* ══════════════════════════════════════════════════════════════════════════
 * 1. 引脚身份：与 cpet_pins.h 逐条对齐（改了引脚号而不改这里 ⇒ 编译失败）
 * ══════════════════════════════════════════════════════════════════════════ */
_Static_assert(CPET_TCA_P_KEY1 == 0, "P0 必须是 KEY1（输入，与 PMIC PWRON 共网）");
_Static_assert(CPET_TCA_P_KEY2 == 1, "P1 必须是 KEY2（输入）");
_Static_assert(CPET_TCA_P_KEY3 == 2, "P2 必须是 KEY3（输入）");
_Static_assert(CPET_TCA_P_KEY4 == 3, "P3 必须是 KEY4（输入）");
_Static_assert(CPET_TCA_P_TP_INT == 4, "P4 必须是 TP_INT（输入，低有效）—— 不是 TP_RST");
_Static_assert(CPET_TCA_P_PICO_PWR_EN == 5, "P5 必须是 PICO_PWR_EN（输出，低有效）");
_Static_assert(CPET_TCA_P_PICO_PROG == 6, "P6 必须是 PICO_PROG（输出，USB 路由）");
_Static_assert(CPET_TCA_P_TG_INT == 7, "P7 必须是 TG_INT（输入，PMIC IRQ，开漏）");
_Static_assert(CPET_ADDR_TCA9534 == 0x20, "TCA9534 的 7 位地址必须是 0x20");

/* ══════════════════════════════════════════════════════════════════════════
 * 2. 方向掩码（CONFIG 语义：1=输入，0=输出）
 *    —— 以后再看到 `1u << 4`、`0x9F`、`0x60` 这类裸魔数，请改成这里的宏。
 * ══════════════════════════════════════════════════════════════════════════ */
#define TCA_INPUT_MASK  (BIT(0) | BIT(1) | BIT(2) | BIT(3) | BIT(4) | BIT(7)) /* 0x9F */
#define TCA_OUTPUT_MASK (BIT(5) | BIT(6))                                     /* 0x60 */

/** 期望的 CONFIG 值：P0..P3/P4/P7=输入(1)，P5/P6=输出(0) ⇒ 0x9F */
#define TCA_CFG_SAFE ((uint8_t)TCA_INPUT_MASK)

_Static_assert(TCA_INPUT_MASK == 0x9F, "TCA_INPUT_MASK 必须等于 0x9F");
_Static_assert(TCA_OUTPUT_MASK == 0x60, "TCA_OUTPUT_MASK 必须等于 0x60");
_Static_assert((TCA_INPUT_MASK & TCA_OUTPUT_MASK) == 0, "输入掩码与输出掩码不得重叠");
_Static_assert((TCA_INPUT_MASK | TCA_OUTPUT_MASK) == 0xFF, "8 个脚必须被两个掩码全覆盖");

/* P4 / P0 只能在输入掩码里 —— 这是本次审计的核心结论 */
_Static_assert((TCA_INPUT_MASK & BIT(CPET_TCA_P_TP_INT)) != 0, "P4(TP_INT) 必须是输入");
_Static_assert((TCA_OUTPUT_MASK & BIT(CPET_TCA_P_TP_INT)) == 0, "P4(TP_INT) 绝不许是输出");
_Static_assert((TCA_INPUT_MASK & BIT(CPET_TCA_P_KEY1)) != 0, "P0(KEY1) 必须是输入");
_Static_assert((TCA_OUTPUT_MASK & BIT(CPET_TCA_P_KEY1)) == 0, "P0(KEY1) 绝不许是输出");
_Static_assert((TCA_INPUT_MASK & BIT(CPET_TCA_P_TG_INT)) != 0, "P7(TG_INT) 必须是输入");

/* P5 / P6 只能是输出 */
_Static_assert((TCA_OUTPUT_MASK & BIT(CPET_TCA_P_PICO_PWR_EN)) != 0, "P5 必须是输出");
_Static_assert((TCA_INPUT_MASK & BIT(CPET_TCA_P_PICO_PWR_EN)) == 0, "P5 绝不许是输入");
_Static_assert((TCA_OUTPUT_MASK & BIT(CPET_TCA_P_PICO_PROG)) != 0, "P6 必须是输出");
_Static_assert((TCA_INPUT_MASK & BIT(CPET_TCA_P_PICO_PROG)) == 0, "P6 绝不许是输入");

/* ══════════════════════════════════════════════════════════════════════════
 * 3. 寄存器地址（所有模块共用，别在各自 .c 里再起一套）
 * ══════════════════════════════════════════════════════════════════════════ */
#define TCA9534_REG_INPUT    0x00 /* 只读：真实引脚电平 */
#define TCA9534_REG_OUTPUT   0x01 /* 输出锁存（会动 P5/P6 的电平） */
#define TCA9534_REG_POLARITY 0x02 /* 输入极性翻转（本板不用） */
#define TCA9534_REG_CONFIG   0x03 /* 方向：1=输入 0=输出 */

/* ══════════════════════════════════════════════════════════════════════════
 * 4. 只读判据（全部是纯函数，任何一条都不会碰总线）
 * ══════════════════════════════════════════════════════════════════════════ */

/** CONFIG 里第 pin 位是否为"输入"（bit=1） */
static inline bool tca_cfg_pin_is_input(uint8_t cfg, unsigned pin)
{
    return (cfg & (uint8_t)(1u << pin)) != 0u;
}

/** CONFIG 里第 pin 位是否为"输出"（bit=0）—— 注意 0 才是输出 */
static inline bool tca_cfg_pin_is_output(uint8_t cfg, unsigned pin)
{
    return (cfg & (uint8_t)(1u << pin)) == 0u;
}

/**
 * @brief 方向是否**整体**正确：P0..P3/P4/P7 全输入、P5/P6 全输出（即 CONFIG==0x9F）。
 *
 * 任何"我准备写 TCA"的代码路径，**第一句**就应该是这个检查；
 * 返回 false 就立刻放弃，不要"顺手把方向纠正过来"——纠正方向是
 * `tca9534_init_default()`（全工程唯一写 CONFIG 的地方）的职责。
 */
static inline bool tca_cfg_inputs_safe(uint8_t cfg)
{
    return ((cfg & (uint8_t)TCA_INPUT_MASK) == (uint8_t)TCA_INPUT_MASK) &&
           ((cfg & (uint8_t)TCA_OUTPUT_MASK) == 0u);
}

/**
 * @brief 这次要写的位里，是否夹带了 P5/P6（PICO 电源 / USB 路由）。
 * @return true = 会碰到真输出脚，必须与 power_mgr / calib_cli 同一把全局锁，
 *         并显式确认 P5/P6 的目标电平。
 */
static inline bool tca_mask_hits_outputs(uint8_t mask)
{
    return (mask & (uint8_t)TCA_OUTPUT_MASK) != 0u;
}

/* ══════════════════════════════════════════════════════════════════════════
 * 5. 万一将来真有人必须写 TCA（当前仓库里**一条写操作都没有**）
 * ══════════════════════════════════════════════════════════════════════════
 * 必须照这个顺序做，缺一步都不许合入：
 *   ① 读回 CONFIG → 必须 tca_cfg_inputs_safe(cfg) == true，否则放弃；
 *   ② 读回 OUTPUT → cur；
 *   ③ 只改目标位：next = (cur & ~mask) | (val & mask)；
 *   ④ 若 tca_mask_hits_outputs(mask)：与 power_mgr / calib_cli 在同一把全局锁
 *      （cpet_bus）里做，并显式核对 P5/P6 新值
 *      （P5 低有效=PICO 有电，P6 高=USB 接 S3 原生口 / 低=接 CH340X）；
 *   ⑤ 只写 REG_OUTPUT，**不要**写 REG_CONFIG。
 *
 * 反例（本次修掉的两个，别再写回来）：
 *   ✗ cfg &= ~BIT(4); write(REG_CONFIG, cfg);      // P4 变输出 ⇒ 唤醒风暴
 *   ✗ write(REG_OUTPUT, snapshot | BIT(4));        // 整端口写 ⇒ P5/P6 被回滚
 */
