#ifndef CPET_FACTORY_MENU_H
#define CPET_FACTORY_MENU_H

/**
 * @file factory_menu.h
 * @brief 实机固件内建「到货自检菜单」（开机按住 KEY4 ≥1.5s 或从设置页进入）—— 纯逻辑与渲染接口。
 *
 * 覆盖一屏 7 行核心硬件状态汇总 + 2 个交互动作：
 *   1. I2C 8 芯片在位（S3 侧 4 颗: CST820/TCA9534/TG28/ES7210 + PICO 侧 4 颗: QMI/DPS/QMC/SHT40）
 *   2. 存储容量（Flash 32MB / PSRAM 8MB / TF 卡）
 *   3. 电源与充电（VBUS / 充电状态 / 长按关机已禁用）
 *   4. 屏幕与触控（最近触摸坐标 X,Y + 按键掩码）
 *   5. 麦克风电平（左/右声道峰值 VU）
 *   6. 网关与射频（HSPI 连通 / Wi-Fi 状态 / BLE A2DP 状态）
 *   7. 快捷动作：[KEY2: 切换 USB 到 PICO 烧录 (P5=0,P6=0)]  [KEY4: 退出自检进入系统]
 */

#include <stdint.h>
#include <stdbool.h>
#include "ui_render.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 开机按住 KEY4 触发自检菜单的最短持续时间（毫秒） */
#define FACTORY_BOOT_HOLD_MS 1500u

typedef struct {
  /* S3 I2C0 4 颗从设备 */
  bool i2c_cst820;
  bool i2c_tca9534;
  bool i2c_tg28;
  bool i2c_es7210;
  /* PICO DPS_I2C 4 颗从设备（经 HSPI 遥测判定） */
  bool pico_hspi_ok;
  bool pico_sensors_ok;
  /* 存储 */
  uint32_t flash_mb;
  uint32_t psram_kb;
  uint32_t sdcard_mb;
  /* 电源 */
  uint8_t  charging_status;   /* bit0=charging, bit1=full */
  bool     pwroff_disabled;   /* REG22H bit1 == 0 */
  /* 触控与按键 */
  uint16_t touch_x;
  uint16_t touch_y;
  uint8_t  key_mask;          /* bit0..3 = KEY1..4 */
  /* 麦克风 */
  uint16_t mic_peak;
  /* 射频 */
  uint8_t  wifi_state;        /* 0=未配 1=已配未连 2=在线 */
  uint8_t  ble_status;        /* 0=空闲 2=耳机已连 */
  bool     usb_routed_to_pico;/* true = P5=0, P6=0 (CH340X 烧录模式) */
} factory_status_t;

#define FACTORY_MENU_ROWS 8

typedef struct {
  char     line[FACTORY_MENU_ROWS][40];
  uint16_t color[FACTORY_MENU_ROWS];
  int      row_y[FACTORY_MENU_ROWS];
  int      count;
} factory_menu_view_t;

/**
 * @brief 判定开机阶段是否应进入工厂自检菜单。
 * @param key4_pressed  当前 KEY4 是否按下
 * @param held_ms       已连续按下的毫秒数
 */
bool factory_should_enter_on_boot(bool key4_pressed, uint32_t held_ms);

/**
 * @brief 根据硬件实时状态生成一屏自检视图（纯函数，宿主机可断言）。
 */
void factory_menu_format(const factory_status_t* st, factory_menu_view_t* out);

/**
 * @brief 将自检菜单视图渲染到 ui_render_t 画布（410×502）。
 */
void factory_menu_render(ui_render_t* r, const factory_menu_view_t* view);

#ifdef __cplusplus
}
#endif

#endif /* CPET_FACTORY_MENU_H */
