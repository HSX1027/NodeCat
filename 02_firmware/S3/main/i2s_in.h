/**
 * @file i2s_in.h
 * @brief I2S 采集的**设备侧**：把 ES7210 送来的字节喂进 `audio_capture` 流水线。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 分层：这里**只做**"与硬件打交道"的那一件事
 * ══════════════════════════════════════════════════════════════════════════
 * 整条采集链路的分工是刻意这样切的：
 *
 * | 层 | 文件 | 能否宿主测试 |
 * |---|---|---|
 * | 配置是否自洽（MCLK/槽位/通道/DMA 深度）| `i2s_in_config` | ✅ T54 |
 * | 字节 → 整帧累积 | `audio_capture` | ✅ T53 |
 * | 累积 → 降混 → 电平 | `audio_capture_pipeline` | ✅ T53 |
 * | **真的去读 I2S** | **本文件** | ❌ 只能真机 |
 *
 * ⇒ 本文件是整条链路上**唯一**不能宿主验证的一段，所以它被压到最薄：
 *    建通道、读字节、喂进去、关通道。**没有任何算法**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 GPIO47/48 的一个真实疑点（未在真机确认，如实记录）
 * ══════════════════════════════════════════════════════════════════════════
 * `cpet_pins.h` 把 MCK 放在 GPIO47、DIN 放在 GPIO48，并注明
 * "pin37 SPICLK_P → GPIO47，F0 名却是 SPICLK_N_DIFF；名称交叉，勿按名直连"。
 *
 * ⚠️ 需要核对的是：**这两脚能不能被 I2S 外设使用**。
 *    在 ESP32-S3 上 GPIO47/48 属于 SPI0/1 的 IO_MUX 组（接 flash/PSRAM 用），
 *    但本题的 flash/PSRAM 走的是别的脚，所以 47/48 作为**普通 GPIO** 是自由的。
 *
 *    I2S 的信号**几乎全部走 GPIO 交换矩阵**（只有部分 I/O 有直连的 IO_MUX
 *    通路）。MCLK 在 S3 上**没有 IO_MUX 直连**，本来就只能经矩阵输出 ⇒
 *    经矩阵是可用的，只是在矩阵里会多一级延迟（对 MCLK 这种
 *    "给 codec 当时钟源"的用途没有影响）。
 *
 *    ⇒ 结论：**应该可用**，但**我没有真机确认过**。
 *      本文件在 `i2s_in_start()` 里检查 `i2s_channel_init_std_mode()` 的
 *      返回值并**如实报错**，不把"能编译"当成"能用"。
 */
#ifndef I2S_IN_H
#define I2S_IN_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 注入采集流水线（由 `cpet_app_glue` 在 begin 时调用）。
 *
 * @param pipe 实际类型是 `audio_pipeline_t*`。
 *
 * ⚠️ 这里刻意声明成 `void*`：`i2s_in`（设备层）**不该依赖业务层的类型定义** ——
 *    它只需要一个"不透明指针"转交给 `audio_pipeline_step()`。
 *    写成 `audio_pipeline_t*` 要么把业务头文件拖进设备层，
 *    要么用前向声明 —— 而 `audio_pipeline_t` 是**匿名结构体的 typedef**，
 *    前向声明不出来（`struct audio_pipeline_s` 与它**不是同一个类型**）。
 *    这正是"分层"在这里的**具体代价**，写出来免得后人再撞一次。
 */
void i2s_in_bind_pipeline(void* pipe);

/**
 * @brief 建 I2S 接收通道（主模式，MCLK=12.288MHz，48k/32bit/2ch）。
 *
 * @return true = 通道已建立；false = 失败（已打印**具体原因**）
 *
 * ⚠️ 只建通道，**不动 ES7210 的寄存器** —— 那是 `es7210_config_48k_2ch()`
 *    的事。本函数假定**调用方已经先配好 ES7210**（从模式，需要 S3 给时钟）。
 *    顺序反了会得到"通道建好了但没有任何数据"，而两处都不报错。
 */
bool i2s_in_start(void);

/** 关闭通道（幂等）。 */
void i2s_in_stop(void);

/** 通道是否在跑。 */
bool i2s_in_running(void);

/**
 * @brief 读一次并把字节喂进流水线。
 *
 * @return 本次**新**处理掉的单声道样本数（0 = 没有数据或没凑够一帧）
 *
 * ⚠️ 本函数**不阻塞**：给 `i2s_channel_read` 的超时是 0，
 *    没数据就立刻返回 0。采集是主循环里的**一次机会**，
 *    不是"等数据的地方" —— 否则主循环会被麦克风拖住，
 *    表现为"触摸变卡、UI 掉帧"，而**没有任何一处报错**。
 */
uint32_t i2s_in_poll(void);

/**
 * @brief 录音态高频排空 DMA 缓冲（最多 max_blocks 块；首块最多等 first_wait_ms，后续非阻塞 timeout=0）。
 */
uint32_t i2s_in_poll_burst(uint32_t max_blocks, uint32_t first_wait_ms);

/** 观测量：累计读到的字节数（真机上用它判断"到底有没有数据"）。 */
uint32_t i2s_in_bytes_total(void);

/** 观测量：读失败的次数（超时不算失败；真正的错误才算）。 */
uint32_t i2s_in_error_count(void);

/** 观测量：读超时（无数据）的次数。 */
uint32_t i2s_in_timeout_count(void);

/** 原始 48kHz 32-bit 立体声 PCM 分流回调（供语音流式 ASR 使用）。 */
typedef void (*i2s_in_raw_tap_fn)(const uint8_t* bytes, size_t len, void* user_ctx);
void i2s_in_set_raw_tap(i2s_in_raw_tap_fn fn, void* user_ctx);

#ifdef __cplusplus
}
#endif

#endif /* I2S_IN_H */
