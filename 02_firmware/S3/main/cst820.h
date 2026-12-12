#pragma once
/**
 * @file cst820.h
 * @brief CST820 电容触摸驱动（I²C，AM213Q410502LK 屏自带触摸）
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 硬件连接（v29 权威）
 * ══════════════════════════════════════════════════════════════════════════
 *   TP_SDA / TP_SCL   → S3 GPIO1 / GPIO2   （TP_I2C 域，上拉 2.2k → VCC_3V3_SYS）
 *   TP_INT            → S3 **GPIO44（U0RXD）**  ⚠️ 占用了 UART0 的 RX
 *   TP_RST            → **TCA9534.P4**（output，高=释放）
 *   TP_VDD (FPC16)    → 3.3V
 *   TP_GND (FPC21)    → 专用触摸地
 *   I²C 地址          → **0x15**（7 位）
 *
 * ⚠️ TP_INT 落在 U0RXD 的后果：
 *    UART0 只剩 TX ⇒ 串口 REPL 的输入需走调试焊盘或 S3 原生 USB。
 *    触摸中断配置为**下降沿**触发（触摸时拉低）。
 *
 * ⚠️ 电源域：TP_I2C 的上拉电阻挂在**常开的** VCC_3V3_SYS 上，CST820 本身
 *    由 3.3V 供电。省电时**不可单独断 CST820 的轨**（否则 1.18mA/线的倒灌）。
 *    正确做法：保持供电，用软件进入低功耗（见 cst820_sleep）。
 */

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 触摸点 */
typedef struct {
    uint16_t x;
    uint16_t y;
    uint8_t  pressure;   /**< 0~255，越大越重 */
} cst820_point_t;

/** 事件类型 */
typedef enum {
    CST820_EV_NONE = 0,
    CST820_EV_DOWN,
    CST820_EV_UP,
    CST820_EV_MOVE,
} cst820_event_t;

/**
 * 初始化：复位（经 TCA9534.P4）→ 配置 INT 引脚 → 探测地址。
 * 需在 cpet_i2c_init() 与 tca9534_init() 之后调用。
 */
esp_err_t cst820_init(void);

/** 是否检测到芯片（0x15 应答） */
bool cst820_present(void);

/**
 * 非阻塞读取当前触摸状态。
 * @param pts  输出缓冲（至少 max 个）
 * @param max  缓冲容量（本屏支持 1 点，给 2 即可）
 * @param n    实际触点数（0 = 无触摸）
 * @return 事件类型（DOWN/UP/MOVE/NONE）
 */
cst820_event_t cst820_read(cst820_point_t* pts, uint8_t max, uint8_t* n);

/** 软件低功耗（省电层 L2 用；保持供电，只让芯片进 sleep） */
esp_err_t cst820_sleep(void);

/** 从低功耗唤醒 */
esp_err_t cst820_wake(void);

#ifdef __cplusplus
}
#endif
