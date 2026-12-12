#pragma once
/**
 * @file amoled_co5300.h
 * @brief CO5300 AMOLED QSPI 驱动（ESP-IDF 版）
 *
 * 屏：`AM213Q410502LK`（2.13" LTPS AMOLED / 410×502）
 *    驱动 CO5300AF-51 · 屏载电源 BV6802 · 触摸 CST820
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 硬性时序（违反会导致白屏/花屏/初始化失败）
 * ══════════════════════════════════════════════════════════════════════════
 *   · **QSPI 像素时钟 ≤ 50MHz**（本驱动默认 40MHz 留 SI 裕量）
 *   · 复位低脉宽 **≥10µs**，释放后 **≥5ms** 才能发命令
 *   · **`SLPOUT`(0x11) 后必须等 ≥120ms**
 *   · `DISPON`(0x29) 后再等 ≥60ms
 *   · `TE`(撕裂输出) 使能命令 = **`0x35` + data `0x00`**（商家 PIN 表确认）
 *   · ⚠️ 本屏**不支持反扫** ⇒ `MADCTL` 方向必须与出厂一致
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 供电（商家 PIN 脚定义表，权威）
 * ══════════════════════════════════════════════════════════════════════════
 *   · `VBAT`(FPC 11/12)   ← `VSYS`（**3.3~5.5V**）✅
 *   · `VDD`(FPC 15)       ← **3.3V**（LCM 内部模拟电源）
 *   · `TP_VDD`(FPC 16)    ← **3.3V**（CTP 内部模拟电源）
 *   · `VCI_EN`(FPC 24)    ← PMIC **`ALDO4`**（**1.8V/3.3V** 使能输入）
 *     ⇒ **关 `ALDO4` 即关屏**（本驱动的 `amoled_power()` 即走这一路）
 *   · `TP_RST`(FPC 18)    ← `TCA9534.P4`
 *   · `TP_INT`(FPC 17)    ← S3 `U0RXD`(GPIO44)
 */

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* CO5300 命令 */
#define CO5300_SWRESET  0x01   /* 软件复位：之后 >=5ms 才能发命令（手册 7.5.2）*/
#define CO5300_SLPIN    0x10
#define CO5300_SLPOUT   0x11
#define CO5300_DISPOFF  0x28
#define CO5300_DISPON   0x29
#define CO5300_CASET    0x2A
#define CO5300_RASET    0x2B
#define CO5300_RAMWR    0x2C
#define CO5300_TEON     0x35   /* 撕裂输出使能：0x35 + data 0x00 */
#define CO5300_MADCTL   0x36
#define CO5300_RAMWRC   0x3C   /* 连续写 GRAM（续传同一窗口后续条带） */
#define CO5300_STESL    0x44   /* 撕裂扫描线设置：0x44 + 2B MSB-first (N) */
#define CO5300_WRDISBV  0x51   /* 写显示亮度：0x00~0xFF（0=最暗，非关屏）*/
#define CO5300_WRCTRLD  0x53   /* 写控制显示：bit5=BCTRL 亮度控制使能 */
#define CO5300_COLMOD   0x3A   /* RGB565 = 0x55 */

#define AMOLED_W 410
#define AMOLED_H 502
/* 默认 0：实测 CO5300 启动若在 0x35 TEON 前写非零 0x44=251(0x00FB) 会导致 GPIO5 TE 停振(te_hz=0)；
 * 不写非零 0x44、仅下发 0xFE=0x00 + 0x35=0x00 时板 1 实测 te_hz=52~59、te_alive=1。 */
#define CO5300_STESL_SCANLINE 0u

/* ══════════════ 面板偏移（GAP）—— 🔴 官方数据，不是草稿 ══════════════
 *
 * 来源：Gitee `osptek/amoled-2.13-410x502-qspi-co5300`
 *   `versions/AM213Q410502LK/examples/.../display.h`：
 *       #define EXAMPLE_LCD_X_GAP  22
 *       #define EXAMPLE_LCD_Y_GAP  0
 *   并由 `esp_lcd_panel_set_gap(X_GAP, Y_GAP)` 施加（4 处示例一致）。
 *
 * ✅ 与**厂商初始化简码**互相印证：
 *   `SPI_WriteComm(0x2A); 0x00 0x16 0x01 0xAF` ⇒ CASET 从 **0x0016 = 22** 起，
 *   到 0x01AF = 431 ⇒ 宽 **410** ✔ 与 X_GAP=22 完全吻合。
 *
 * 🔴 **本驱动此前没有这个偏移**（`set_window` 固定从 0 起）⇒
 *    **整幅画面会左移 22 px**，右侧 22 列不可见。这是实测必然会撞到的问题。
 */
#define AMOLED_X_GAP 22
#define AMOLED_Y_GAP 0

esp_err_t amoled_init(void);
bool      amoled_ready(void);

/**
 * @brief 等待屏 TE（GPIO5）上升沿进入 V-Blank 消隐期，消除整帧刷屏撕裂。
 * @param timeout_ms 超时保护（内部钳位 <= 18ms，防止无 TE 信号时卡死）。
 * @return true 捕获到 TE 上升沿；false 超时或屏处于睡眠/未就绪态。
 */
bool      amoled_wait_te(uint32_t timeout_ms);
uint32_t  amoled_get_te_hz(void);

/** 运行期诊断开关（REPL `DISP` 用，不持久化、不修改板级默认宏） */
esp_err_t amoled_diag_set_te_scanline(uint16_t scanline);
uint16_t  amoled_diag_get_te_scanline(void);
uint32_t  amoled_diag_get_qspi_hz(void);

/** 屏总电源（PMIC ALDO4 = 屏 `VCI_EN`）。关它 = 关屏 */
esp_err_t amoled_power(bool on);

/** 屏复位（经 TCA9534.P4；低 10ms + 释放后 5ms） */
esp_err_t amoled_reset(void);

/** 初始化序列：复位 → SLPOUT(≥120ms) → COLMOD → MADCTL → TEON → DISPON(≥60ms) */
esp_err_t amoled_init_sequence(void);

/** 省电：`true` 进 SLPIN（**保留电源**），`false` SLPOUT（含 ≥120ms 等待） */
esp_err_t amoled_sleep(bool sleep);

/**
 * 背光亮度（CO5300 `0x51` Write Display Brightness）。
 * @param level 0~255。**0 = 最暗但屏仍点亮**；要关屏用 `amoled_sleep(true)`。
 * @note 依赖 `amoled_init_sequence()` 已置 `0x53` 的 BCTRL 位。
 *       🔴 不可用「关 ALDO4/VCI_EN」代替 —— 会与 TP_I2C 常开上拉冲突（倒灌）。
 */
esp_err_t amoled_set_brightness(uint8_t level);

/** 校准透传（仅 `amoled_calib.c` 使用）—— 见 `amoled_calib.h` 的理由说明。
 *  ⚠️ 不做合法性检查（校准需能发任意值）；未初始化时返回 ESP_ERR_INVALID_STATE。 */
esp_err_t amoled_raw_cmd(uint8_t cmd);
esp_err_t amoled_read_cmd(uint8_t cmd, uint8_t* out, size_t n);
esp_err_t amoled_set_bus(int mode, int hz);
esp_err_t amoled_demo_run(int qspi);
esp_err_t amoled_raw_cmd_data(uint8_t cmd, const uint8_t* data, size_t n);

/** 绘图基元 */
esp_err_t amoled_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);
esp_err_t amoled_fill(uint16_t rgb565, size_t pixels);
esp_err_t amoled_draw_bitmap(const uint16_t* px, size_t n);

/**
 * 推送一块**带行距**的位图（源缓冲是更大画布的子区域）。
 *
 * 为什么必须有它：`ui_render` 的脏区是画布的子矩形，行与行之间隔着画布其余
 * 部分（stride = 画布宽，通常 410），而矩形宽通常远小于它。
 * 用 `amoled_draw_bitmap(px, w*h)` 连续读会把**下一行的左边部分**当成本行右半 ——
 * 现象是画面斜切。本函数逐行取起点，源与目标都只处理 w 列。
 *
 * @return ESP_OK；参数非法 / 未初始化时返回对应错误
 */
esp_err_t amoled_draw_bitmap_strided(const uint16_t* px, size_t stride,
                                  uint16_t x, uint16_t y, uint16_t w, uint16_t h);

/**
 * @brief 非阻塞流水线版本（供 LVGL 双缓冲端口层使用）：
 *        将条带数据经 32-bit LE->BE 打包进内部 DMA 乒乓缓冲并提交 QSPI DMA 后即刻返回，
 *        使 CPU 可立即渲染下一条带，不再在函数尾阻塞等待最后一条 DMA 排空。
 */
esp_err_t amoled_draw_bitmap_strided_async(const uint16_t* px, size_t stride,
                                        uint16_t x, uint16_t y, uint16_t w, uint16_t h);

/** 排空全部在途 QSPI DMA 事务（阻塞让出 CPU） */
void amoled_flush_wait(void);

/**
 * @brief 查询异步 QSPI DMA 推屏统计（任一参数可空）。
 * @param frames     累计完成推屏次数
 * @param last_us    最近一次推屏耗时（微秒）
 * @param bands      累计发送的 DMA 条带数
 * @param async_dma  当前是否启用双缓冲异步 DMA 乒乓
 */
void amoled_get_dma_stats(uint32_t* frames, uint32_t* last_us,
                          uint32_t* bands, bool* async_dma);

#ifdef __cplusplus
}
#endif
