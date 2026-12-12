#pragma once
/**
 * @file pmic_tg28.h
 * @brief TG28-ESP PMIC 驱动（**ESP-IDF 版**，S3 TP_I2C 400kHz，地址 0x34）
 *
 * 🔴🔴 **v0.10.31：硬件已把充电芯片换成 TG29，本文件按广播处于"暂停"状态。**
 *    见 **`pmic_tg29.h`** —— 那里是"**哪些寄存器已核对、哪些还是 TG28 的**"的单一真源。
 *
 *    广播 `BC-20261011-01`（架构级，P0）固件侧要求：
 *    > **暂停**基于 TG28 手册的寄存器实现（充电/输入限流/TS/JEITA/PWROK/UVP）
 *
 *    ⚠️ **已核对可复用的只有一条**：TG29 的 `REG 01H` 位定义与**本驱动的位解释一致**
 *       （充电状态 / 电流方向 / 系统状态），所以 `tg28_charging_status()` 的解释不必改。
 *    ⚠️ **已确认不同的是**：`0x10` · `0x18` · `0x22`（**长按关机兜底所在**）· `0x24`。
 *    ⚠️ TG29 的 **I2C 地址是 0x68/0x69，不是本文件的 0x34**。
 *
 *    器件：X-Powers TG28-ESP（LCSC C55650172，QFN-40 5×5）
 *    （TG29 为 C55650173，**QFN-52 6×6** —— 封装已变，PCB 需重布）
 * 能力：4×DCDC + 6×大LDO(ALDO1~4/BLDO1~2) + 2×小LDO(CPUSLDO/RTCLDO1)
 *       + 2×负载开关(DLDO1/DLDO2) + 开关 buck 充电(1.5A) + E-gauge 库仑计 + IRQ
 *
 * ⚠️ 与 AXP2101 寄存器映射兼容，但硬件不同：TG28 **无 DCDC5**、无 RSB、开关 buck 充电。
 *
 * 🔴 关键事实（驱动据此设计）：
 *  1. **所有 LDO/DCDC 的电压与使能默认值 = EFUSE**（手册不给数值）
 *     ⇒ **必须显式配置每一路**
 *  2. **`REG22H[1]`（PWRON>OFFLEVEL 关机）TG28 默认 = `1b` = 【已使能】**
 *     ⇒ 必须显式写 0 才能实现「禁止长按关机」（AI 编程界线的硬件兜底）
 *  3. **`REG23H[3:1]`（DCDC2/3/4 的 85% UVP）默认 = `1b` 全开**
 *     ⇒ 未用的 DCDC2/3/4 必须写 0，否则可能误触发整机断电
 *  4. **`REG24H[2:0]`（VSYS 欠压门限）默认 = EFUSE**（可能 2.6V）< 电池最低 3.0V
 *     ⇒ 必须写 `111`（3.3V）
 *  5. 地址 7 位 **0x34**
 */

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ══════════════ 寄存器地址 ══════════════ */
#define TG28_REG00_PMU_STATUS1   0x00  /* [5]VBUS在位 [4]BATFET [3]电池在位 [1]过温 [0]限流 */
/* ✅ v0.10.31 已对 TG29 手册核对（§6.15.2.2，p28-29）：本行位定义与 TG29 **一致**，
 *    所以充电状态/电流方向的解释在换芯片后**无需改动**。
 *    ⚠️ 而这是**唯一**已核对可复用的一条；见 pmic_tg29.h 的对照表。 */
#define TG28_REG01_PMU_STATUS2   0x01  /* [6:5]电流方向(00待机 01充电 10放电) [4]开机状态 [2:0]充电状态(000涓流 001预充 010恒流 011恒压 100充满 101未充) */
#define TG28_REG10_PMU_COMMON    0x10  /* [0]软关机 [1]重启 [2]16s强制 [3]PWROK拉低重启 [5]关断放电 */
#define TG28_REG16_INPUT_LIMIT   0x16  /* [2:0] 输入限流：000=100mA 001=500mA 010=900mA 011=1A 100=1.5A 101=2A（手册 reg16H）*/
#define TG28_REG18_CHG_GAUGE_WDT 0x18  /* [0]看门狗 [1]电芯充电 [2]纽扣充电 [3]电量计 */
#define TG28_REG22_PWROFF_EN     0x22  /* [1]长按关机 [2]过温关机 [0]关机后行为 */
#define TG28_REG23_DCDC_OVP_UVP  0x23  /* [5]120%高压 [3:1]DCDC4/3/2 的85%低压 */
#define TG28_REG24_VSYS_PWROFF   0x24  /* [2:0]欠压门限 2.6~3.3V,100mV/step */
#define TG28_REG25_PWROK_SEQ     0x25  /* [4]所有轨有效后128ms再查PWROK [3]延时4ms [2]时序 */
#define TG28_REG26_SLEEP_WAKE    0x26  /* [4]IRQ唤醒 [3]唤醒时PWROK低 [2]电压选择 [1]使能 [0]休眠 */
#define TG28_REG27_KEY_LEVELS    0x27  /* [5:4]IRQLEVEL [3:2]OFFLEVEL [1:0]ONLEVEL */
#define TG28_REG40_IRQ_EN0       0x40
#define TG28_REG41_IRQ_EN1       0x41
#define TG28_REG42_IRQ_EN2       0x42
#define TG28_REG48_IRQ_ST0       0x48  /* 读+写1清零 */
#define TG28_REG49_IRQ_ST1       0x49
#define TG28_REG4A_IRQ_ST2       0x4A

/* REG 0x41 (IRQ Enable 1) / REG 0x49 (IRQ Status 1, RW1C) 的 PWRON 按键位（U4__TG28-ESP.pdf §6.13.2.42/.45） */
#define TG28_IRQ1_PWRON_POS      (1u << 0)  /* bit0: POWERON Positive Edge (松开/上升沿, REG41 默认 0) */
#define TG28_IRQ1_PWRON_NEG      (1u << 1)  /* bit1: POWERON Negative Edge (按下/下降沿, REG41 默认 0) */
#define TG28_IRQ1_PWRON_LONG     (1u << 2)  /* bit2: POWERON Long Press (长按, REG41 默认 1) */
#define TG28_IRQ1_PWRON_SHORT    (1u << 3)  /* bit3: POWERON Short Press (短按, REG41 默认 1) */
#define TG28_IRQ1_PWRON_MASK     0x0Fu      /* 低 4 位为 PWRON 中断位；[7:4] 为 VBUS/BAT，切勿误清 */
#define TG28_REG50_TS_CTRL       0x50  /* [4]TS功能 [3:2]恒流源使能 [1:0]电流档(10k↔50µA) */
#define TG28_REG54_VLTF_CHG      0x54  /* 默认 0x29 ≈0°C */
#define TG28_REG55_VHTF_CHG      0x55  /* 默认 0x58 ≈55°C */
#define TG28_REG61_IPRECHG       0x61  /* [3:0] 默认 0101=125mA */
#define TG28_REG62_ICHG          0x62  /* [4:0] N≤8:25N mA / N>8:200+100(N-8) mA，默认 300mA */
#define TG28_REG63_TERM          0x63
#define TG28_REG80_DCDC_EN       0x80  /* [6]强制CCM [5]DVM [3:0]DCDC4~1使能 */
#define TG28_REG82_DCDC1_VOLT    0x82  /* 1.5~3.4V,100mV/step,20步 */
#define TG28_REG83_DCDC2_VOLT    0x83
#define TG28_REG84_DCDC3_VOLT    0x84
#define TG28_REG85_DCDC4_VOLT    0x85
#define TG28_REG90_LDO_EN0       0x90  /* [7]dldo1 [6]cpusldo [5]bldo2 [4]bldo1 [3]aldo4 [2]aldo3 [1]aldo2 [0]aldo1 */
#define TG28_REG91_LDO_EN1       0x91  /* [0]dldo2 */
#define TG28_REG92_ALDO1_VOLT    0x92  /* 0.5~3.5V,100mV/step,31步 */
#define TG28_REG93_ALDO2_VOLT    0x93
#define TG28_REG94_ALDO3_VOLT    0x94
#define TG28_REG95_ALDO4_VOLT    0x95
#define TG28_REG96_BLDO1_VOLT    0x96
#define TG28_REG97_BLDO2_VOLT    0x97
#define TG28_REG98_CPUSLDO_VOLT  0x98
#define TG28_REG99_DLDO1_VOLT    0x99  /* 0.5~3.4V,100mV/step,29步 */
#define TG28_REG9A_DLDO2_VOLT    0x9A

#define TG28_I2C_ADDR            0x34

/* ══════════════ 受控轨（v29 实图接线）══════════════ */
typedef enum {
    TG28_RAIL_ALDO1 = 0,  /* QMI8658A IMU（VDD+VDDIO+CS）      —— 在 PICO 的 DPS_I2C 上 */
    TG28_RAIL_ALDO2,      /* DPS310 + QMC5883P + SHT40          —— 同上 */
    TG28_RAIL_ALDO3,      /* ATGM336H GNSS（主电 + VBAT 备份）   —— 走 UART，可单独关 ✅ */
    TG28_RAIL_ALDO4,      /* **屏电源**（见下） */
    TG28_RAIL_BLDO1,      /* 手电筒 4×LED + 68Ω（电压调光） */
    TG28_RAIL_BLDO2,      /* ES7210 音频（VDDP+VDDD）—— **L3 不可关！** */
    TG28_RAIL_DLDO1,      /* **震动电机**（负载开关，输出=DCDC1 3.3V；D2 续流） */
    TG28_RAIL_DLDO2,      /* 空闲 */
    TG28_RAIL_DCDC1,      /* 主轨 VCC_3V3_SYS（不可关，否则整机死） */
    TG28_RAIL_DCDC2,      /* 空闲（预留 P4 核压） */
    TG28_RAIL_DCDC3,      /* 空闲 */
    TG28_RAIL_DCDC4,      /* 空闲（DLDO2/CPUSLDO 的输入） */
    TG28_RAIL_COUNT
} tg28_rail_t;

/* 🔴 ALDO4 的用途 —— **已确认（商家产品页 PIN脚定义表）**
 *   屏 `VCI_EN`(FPC 24) = "VCI Enable Input Voltage **1.8V/3.3V** (Power IC Enable pin)"
 *   ⇒ **`ALDO4`(3.3V) 合规** ✅ 且恰好实现「**用 I²C 控制屏开关**」的设计意图 ✅✅
 *   ⚠️ 另注：屏 `VDD`(15, LCM 内部模拟) 与 `TP_VDD`(16, CTP 内部模拟) **要求 3.3V**
 *     —— 它们**不归 PMIC 的可控轨管**（接 `VCC_3V3_SYS` 常开域），
 *     屏的总开关由 `VCI_EN` 承担 ⇒ 关 `ALDO4` 即可关屏 ✅
 *   ⚠️ 屏 VBAT(11/12) 要求 **3.3~5.5V**，接 `VSYS`（电池域）正确 ✅
 */
#define TG28_RAIL_PANEL_EN   TG28_RAIL_ALDO4

/* ══════════════ API ══════════════ */
esp_err_t tg28_init(void);
bool      tg28_present(void);

/** 🔴 安全默认配置 —— **开机后必须首先调用**（依据见文件头 1~4 条） */
esp_err_t tg28_apply_safe_defaults(void);

/** 轨控制 */
esp_err_t tg28_set_rail(tg28_rail_t rail, bool on);
esp_err_t tg28_set_rail_mv(tg28_rail_t rail, uint16_t mv);

/** 轨全局软件禁能锁（核心/主I2C轨 DCDC1/BLDO2 永远禁关；ALDO1/2 属 PICO I2C 钳位受控轨） */
typedef void (*tg28_rail_disable_cb_t)(tg28_rail_t rail);
void        tg28_set_rail_disable_cb(tg28_rail_disable_cb_t cb);
const char* tg28_rail_name(tg28_rail_t rail);
bool        tg28_rail_from_name(const char* name, tg28_rail_t* out);
bool        tg28_rail_is_core(tg28_rail_t rail);
bool        tg28_rail_has_pico_i2c_clamp(tg28_rail_t rail);
bool        tg28_rail_is_safe_all_ext(tg28_rail_t rail);
bool        tg28_is_rail_disabled(tg28_rail_t rail);
esp_err_t   tg28_set_rail_disabled(tg28_rail_t rail, bool disabled);
esp_err_t   tg28_get_rail_info(tg28_rail_t rail, uint16_t* out_mv, bool* out_on, bool* out_locked_off);

/** 系统动作 */
esp_err_t tg28_poweroff(void);        /* REG10H[0]=1（软关机，RTCLDO1 保活） */
esp_err_t tg28_restart(void);         /* REG10H[1]=1 */
esp_err_t tg28_sleep(bool on);        /* REG26H[0] */

/** IRQ 状态（读后自动写 1 清零） */
esp_err_t tg28_read_irq(uint8_t* st0, uint8_t* st1, uint8_t* st2);

/** 使能 REG 0x41[3:0] PWRON 中断（POS/NEG/LONG/SHORT）并写 REG 0x49=0x0F 清一次残留旧中断 */
esp_err_t pmic_tg28_pwron_irq_init(void);

/** 轮询 REG 0x49 的 PWRON 中断位（仅对低 4 位非零比特 W1C），维护并返回按下状态 */
esp_err_t pmic_tg28_poll_pwron(uint8_t *irq49_out, bool *pressed_out);

/** 读取 PWRON 诊断统计（最近一次非零低 4 位中断掩码、累计捕获按下次数） */
void pmic_tg28_get_pwron_stats(uint8_t *last_irq49_out, uint32_t *press_cnt_out);

/** 充电状态：bit0=充电中 bit1=已充满（读 PMIC IRQ，取代 v27 的 TP4056 开漏） */
uint8_t tg28_charging_status(void);

/** 打印各轨实际 ON/OFF（读回 REG90H/91H，调试用） */
void tg28_dump(void);

/** TS 脚电压 → NTC 阻值（I_TS = 50µA @ 10kΩ 档） */
static inline float tg28_ts_volt_to_ohm(float v_ts) { return v_ts / 50e-6f; }

#ifdef __cplusplus
}
#endif
