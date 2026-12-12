/**
 * @file pin_map.h
 * @brief 板级引脚知识表 —— **AI 的只读硬件地图**（v0.10.29）
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 为什么需要它：AI 此前**完全不知道**硬件拓扑
 * ══════════════════════════════════════════════════════════════════════════
 * 实测（v0.10.29 复核）：`ai_prompts.h` 对 `GPIO` / `引脚` / `pin` / `I2C` / `SPI` /
 * `I2S` / `总线` **零命中**。AI 知道**能读哪 15 路传感器**、知道**动作白名单**，
 * 但**不知道这些能力背后接在哪里**。
 *
 * ⇒ 于是它无法把"我想感应温度"与"温度计在 PICO 的 DPS_I2C 上（0x77）"联系起来，
 *    也无法理解"为什么某些能力会互相排斥"（本项目 `capability_gate` 里
 *    "录音与播放不能同时进行""USB 口充电与 USB 设备互斥"这类**物理事实**，
 *    根因都在总线与电源域上，而 AI 看不到那一层）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * ✅ 本表是**只读知识**，不是能力
 * ══════════════════════════════════════════════════════════════════════════
 * ⚠️ **本模块不提供任何"配置引脚"的入口**，这是**有意的**：
 *   · `cpet_pins.h` 全是**编译期 `#define`**，各总线在初始化期把引脚固定下来
 *     （I2S 6 处 · AMOLED 7 处 · I2C 3 处 · SD 8 处 · HSPI 8 处）；
 *   · 运行期改引脚需要**重建总线**（I2S/QSPI/SDMMC 都要重新 init）；
 *   · 而 GPIO47/48 属 SPI0/1 的 IO_MUX 组、GPIO44 已复用为触摸中断、
 *     多根 pad 带常开上拉 —— **配错即砖，且不可回滚**（程序有回滚，引脚没有）。
 *   ⇒ **"能对哪里说话"是板级边界，不是能力面。** 给 AI 地图，不给它改地形的权限。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 本表**与 `cpet_pins.h` 绑定**，靠 static_assert 保证不漂移
 * ══════════════════════════════════════════════════════════════════════════
 * 每条引脚记录都带 static_assert，把表里的**引脚号**与 `cpet_pins.h` 的**宏**钉在一起。
 * ⇒ 有人改了宏而没改表（或反之），**编译期就红**，不会出现"文档说 A、固件做 B"。
 *    `tests/test_pin_map.cpp` 另有一层核对：**每一根被产品引用的引脚宏都必须在表里出现**。
 */
#ifndef CPET_PIN_MAP_H
#define CPET_PIN_MAP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 引脚在哪颗芯片上（PICO 侧的引脚不在 S3 的 GPIO 空间里） */
typedef enum {
  PIN_CHIP_S3 = 0,
  PIN_CHIP_PICO = 1,
} pin_chip_t;

/** 引脚归属哪条总线／子系统 */
typedef enum {
  PIN_BUS_NONE = 0,
  PIN_BUS_TP_I2C,     /* S3 I2C0：触摸/PMIC/IO 扩展/音频编解码 */
  PIN_BUS_DPS_I2C,    /* **PICO 侧**：温湿/气压/IMU/磁力计 */
  PIN_BUS_QSPI_AMOLED,   /* CO5300 显示（SPI2_HOST，≤50MHz）*/
  PIN_BUS_I2S_IN,     /* ES7210 麦克风（I2S 输入）*/
  PIN_BUS_SDMMC,      /* TF 卡（4-bit，各串 22Ω）*/
  PIN_BUS_HSPI,       /* S3 → PICO 网关（SPI3_HOST，40MHz）*/
  PIN_BUS_TCA9534,    /* IO 扩展器 U15 的 8 个端口（不是 GPIO！）*/
  PIN_BUS_USB_OTG,    /* S3 原生 USB，经 U18 复用器 */
  PIN_BUS_UART0,      /* UART0 */
  PIN_BUS_SYS,        /* 中断线等系统信号 */
} pin_bus_t;

/** 方向：从**固件**视角 */
typedef enum {
  PIN_DIR_IN = 0,
  PIN_DIR_OUT = 1,
  PIN_DIR_IO = 2,      /* 双向 */
  PIN_DIR_RESERVED = 3,/* 不可用／已被片内占用 */
} pin_dir_t;

typedef struct {
  pin_chip_t  chip;
  int16_t     gpio;      /* S3: 真实 GPIO 号；TCA9534 端口用负数编码（见下）*/
  const char* name;      /* 产品宏名，便于与源码对照 */
  const char* function;  /* 人话：这根线干什么 */
  const char* protocol;  /* 电气/协议事实（含需要注意的约束）*/
  pin_bus_t   bus;
  pin_dir_t   dir;
} pin_entry_t;

/** TCA9534 U15 的端口在 gpio 字段里的编码：-1-P（P=端口号），以区别于真实 GPIO */
#define PIN_TCA_ENCODE(p)   (-1 - (p))
#define PIN_TCA_PORT(e)     (-1 - (e)->gpio)
#define PIN_IS_TCA(e)       ((e)->bus == PIN_BUS_TCA9534)

/**
 * @brief 取引脚知识表。
 * @param out_count 输出条目数（不可为 NULL）
 * @return 静态表首地址（生命周期为整个程序）
 *
 * ⚠️ 返回的是 `const` 表，**没有任何修改入口** —— 这正是"只读"的落实方式。
 */
const pin_entry_t* pin_map_all(size_t* out_count);

/** 总线名（人话），用于提示词与日志 */
const char* pin_bus_name(pin_bus_t b);
/** 方向名 */
const char* pin_dir_name(pin_dir_t d);
/** 芯片名 */
const char* pin_chip_name(pin_chip_t c);

/**
 * @brief 把引脚表渲染成**给 AI 看的紧凑文本**（每行一根）。
 *
 * ⚠️ 与 `pin_map_all()` 同一真源，**不是另一份手写清单** ——
 *    否则两张表迟早不一致，而"文档说 A、固件做 B"正是本项目反复修的缺陷形状。
 *
 * @param buf     输出缓冲
 * @param cap     缓冲容量
 * @return 写入的字节数（不含结尾 NUL）；**截断时返回所需长度**，调用方可据此判断
 */
size_t pin_map_render_for_prompt(char* buf, size_t cap);

/** 渲染所需的完整长度（传 0 可先问长度）*/
size_t pin_map_prompt_len(void);

/**
 * @brief 校验**表与 `cpet_pins.h` 一致**，返回不一致的条数（0 = 一致）。
 *
 * ⚠️ 为什么是函数而不是 `static_assert`：表是数组，**读数组元素不构成常量表达式**
 *    （实测：`static_assert(kPins[i].gpio == ...)` 报
 *     `non-constant condition for static assertion`）。
 *    ⇒ 改成可调用的校验，**并且它比 static_assert 更强**：
 *      还能报出"条目被删"这种**漏项**。
 *
 * @param out 可选，写入人可读的不一致明细（可为 NULL）
 * @param cap out 的容量
 * @return 不一致条数；测试与调用方应断言它为 0
 */
size_t pin_map_check_against_pins(char* out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif /* CPET_PIN_MAP_H */
