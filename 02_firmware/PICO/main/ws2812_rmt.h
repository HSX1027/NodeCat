#ifndef WS2812_RMT_H
#define WS2812_RMT_H

/**
 * @file ws2812_rmt.h
 * @brief WS2812B 的 RMT 发送层（**设备侧；本层需要真机才能验证**）。
 *
 * 分工（这是本模块唯一重要的事）：
 *   · `ws2812_encode.[ch]`  —— 纯逻辑：颜色 → GRB 字节 → RMT 符号序列。
 *                             **有宿主机用例**（`test_ws2812_encode`）。
 *   · `ws2812_rmt.c`        —— 只做三件事：建 RMT TX 通道、把符号数组发出去、
 *                             管理帧缓冲。**没有宿主机用例，也不可能有** ——
 *                             它做的事就是"和 RMT 外设说话"。
 *
 * 所以"灯效可用"这句话的边界是：**编码正确性已被测试守住，时序是否被
 * 外设正确发出只能靠真机**。不要把它读成"已经验证过灯了"。
 *
 * 为什么不用 `espressif/led_strip` 组件：本项目要求构建**不依赖网络**
 * （组件管理器首次构建需要联网拉包），而 WS2812B 的位编码就是上面那 4 个
 * tick 常量 —— 引一个外部组件换不来什么，却多一个版本与镜像源依赖。
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 初始化 WS2812 的 RMT TX 通道。
 * @param gpio 数据脚（本项目 = WS2812_PIN 27）
 * @param pixels 灯珠数量（决定内部帧缓冲大小）
 * @return ESP_OK 成功；ESP_ERR_INVALID_STATE 表示已初始化（重复调用安全）
 *
 * ⚠️ 灯珠数量只能在这里定，且**必须与硬件一致**：多写会把帧尾当成第 N+1 颗灯
 * 的数据发出去（多数模组会忽略，但个别会闪烁）。
 */
esp_err_t ws2812_init(int gpio, size_t pixels);

/** 是否已初始化。 */
bool ws2812_ready(void);

/** 灯珠数量（未初始化返回 0）。 */
size_t ws2812_pixel_count(void);

/**
 * 逐像素设置颜色（0xRRGGBB，与 DSL 的 `led_set(color[r,g,b])` 打包格式一致）。
 * 只写缓冲，不发送 —— 便于一次改多颗再发一帧。
 */
void ws2812_set_pixel(size_t index, uint32_t rgb);

/** 所有像素设为同一颜色。 */
void ws2812_set_all(uint32_t rgb);

/**
 * 把当前缓冲发送出去（阻塞等待发送完成）。
 * 未初始化时返回 ESP_ERR_INVALID_STATE。
 */
esp_err_t ws2812_show(void);

/** 全部熄灭并发一帧（上电/关灯用）。 */
esp_err_t ws2812_clear(void);

#ifdef __cplusplus
}
#endif

#endif /* WS2812_RMT_H */
