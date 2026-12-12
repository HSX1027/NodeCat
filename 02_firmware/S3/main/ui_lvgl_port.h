/**
 * @file ui_lvgl_port.h
 * @brief LVGL 8.4 移植层接口（AMOLED CO5300 410x502 + CST820 触摸缓存 + PSRAM 绘制缓冲）
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 初始化 LVGL 核心、在 PSRAM 分配整帧双缓冲 (2 × 410x502x2 B)，
 *        注册 CO5300 偶数对齐显示驱动与 CST820 指针输入驱动。
 * @return true 初始化成功；false PSRAM 缓冲分配失败
 */
bool ui_lvgl_port_init(void);

/**
 * @brief 由 hal_bridge 触摸轮询馈入最新 CST820 状态，零 I2C 重复访问。
 */
void ui_lvgl_port_feed_touch(bool pressed, int16_t x, int16_t y);

/**
 * @brief 查询当前是否处于触摸按下态或近期触摸活跃窗口内（供主循环动态切 1ms 节拍）。
 */
bool ui_lvgl_port_is_touch_active(uint32_t window_ms);
bool ui_lvgl_port_is_touch_pressed(void);

/**
 * @brief 推进 LVGL 心跳与渲染定时器（主循环 16ms 节拍调用）。
 */
void ui_lvgl_port_tick(uint32_t dt_ms);

#ifdef __cplusplus
}
#endif
