/**
 * @file i2s_in_config.h
 * @brief I2S 采集的**配置契约**：一串"配错了就不该开始"的约束，纯逻辑、可宿主断言。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么把"检查配置"单独做成一个模块
 * ══════════════════════════════════════════════════════════════════════════
 * 本项目的 I2S 采集在这之前**完全不存在**（全工程 `i2s_` 出现 0 次）。
 * 而这条链路上有一类错误：**编译器不会报、程序不会崩、日志看起来正常**，
 * 只是**数据是错的或根本没有数据**：
 *
 * | 配错的地方 | 现象 |
 * |---|---|
 * | MCLK 倍数与 ES7210 的 LRCK 分频不一致 | 数据率不对 ⇒ 声音变调/全噪声 |
 * | 槽位宽与 `audio_capture` 的 4 字节/样本不一致 | 每次读回都"少一半" |
 * | 通道数与 `audio_pcm` 期望不一致 | 通道错位（电平算的是另一个通道）|
 * | DMA 帧数 × 槽位字节 < 一次 `read` 的量 | 每次读都在掉数据 |
 *
 * ⇒ 把这几条写成**返回错误的纯函数**，于是：
 *   · 宿主上就能断言（不必等真机）；
 *   · 设备侧**开机时**检查一次，不合法就不启动采集并**说明原因**，
 *     而不是"安静地采到垃圾"。
 *
 * ⚠️ 这与 `audio_pcm` / `audio_level` 的取舍完全一致：**能与硬件分开的判断，
 *    就搬进纯逻辑里**，让宿主能证明它。真机上只剩"把这些数交给 IDF"。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 MCLK 是这条链路上最容易错的一环
 * ══════════════════════════════════════════════════════════════════════════
 * `es7210.c` 里写死的是 **从模式 + LRCK = MCLK / 256**
 * （寄存器 `LRCK_DIVH/L` = 0x0100，注释按实测 MCLK 12.288 MHz 核定）。
 *
 * 而 ESP-IDF 的 I2S 驱动器用 **`mclk_multiple`** 描述"我给多少 MCLK"。
 * 两者必须**相等**：`mclk_multiple == 256` 才让 ES7210 内部
 * `MCLK/256` 恰好等于 48 kHz。
 *
 * ⚠️ 若有人把 `mclk_multiple` 改成 384（"24 位更兼容"的常见建议），
 *    MCLK 变成 18.432 MHz，而 ES7210 仍按 /256 分频
 *    ⇒ LRCK 变成 **72 kHz**，采样率整体偏高 1.5 倍。
 *    现象是"声音快而尖"，**而没有任何一处报错**。
 *    ⇒ 所以这条约束要**机器检查**，不能只写在注释里。
 */
#ifndef I2S_IN_CONFIG_H
#define I2S_IN_CONFIG_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 目标采样率。与 `es7210_config_48k_2ch()` 的寄存器表一致。 */
#define I2S_IN_SAMPLE_RATE_HZ 48000u

/** 每样本在 I2S 上的**槽位位数**。
 *
 * ES7210 在 24 位模式下把有效数据放在 32 位槽里（左对齐），
 * 所以槽位是 **32**，而 `AUDIO_CAPTURE_BYTES_PER_SAMPLE` 是 **4**。
 * ⚠️ 两者必须自洽：写 16 会让每次读回只拿到一半的样本。 */
#define I2S_IN_SLOT_BITS 32u

/** 每帧通道数（ES7210 配的是 2 通道）。 */
#define I2S_IN_CHANNELS 2u

/** MCLK 相对采样率的倍数。**必须等于 ES7210 的 LRCK 分频（256）**。 */
#define I2S_IN_MCLK_MULTIPLE 256u

/** DMA 描述符个数与每个的帧数。
 *
 * 每个描述符 = `frame_num × 槽位字节 × 通道` 字节。
 * 32 位 × 2 通道 = 8 字节/帧 ⇒ 240 帧/描述符 = 1920 字节/描述符，
 * 6 个描述符共 11520 字节（≈30 ms @48k）。
 *
 * ⚠️ **描述符深度决定"能容忍多久不读"**：太浅（例如 2 个 × 64 帧 = 256 帧
 *    ≈5.3 ms）时，任何一次稍长的阻塞都会**溢出**，而 I2S 溢出在
 *    IDF 里表现为"读回来的数据是旧的/跳变的"，**不会报错**。
 *    30 ms 与主循环 20 ms 的节拍相配。 */
#define I2S_IN_DMA_DESC_NUM 6u
#define I2S_IN_DMA_FRAME_NUM 240u

/** 一次 `read` 最多取多少字节（= 一个描述符的量）。 */
#define I2S_IN_READ_BYTES_MAX (I2S_IN_DMA_FRAME_NUM * (I2S_IN_SLOT_BITS / 8u) * I2S_IN_CHANNELS)

/** 配置检查的结果。**每一个都不是"意外"**，而是"某人配错了"。 */
typedef enum {
  I2S_IN_CFG_OK = 0,
  I2S_IN_CFG_BAD_SLOT_BITS,      /**< 槽位位数不是 8 的整数倍，或为 0 */
  I2S_IN_CFG_SLOT_BYTES_MISMATCH,/**< 槽位字节数 != `AUDIO_CAPTURE_BYTES_PER_SAMPLE` */
  I2S_IN_CFG_BAD_CHANNELS,       /**< 通道数 0，或与消费侧不一致 */
  I2S_IN_CFG_MCLK_MISMATCH,      /**< MCLK 倍数与 ES7210 的 LRCK 分频不一致 */
  I2S_IN_CFG_BAD_SAMPLE_RATE,    /**< 采样率 0 */
  I2S_IN_CFG_DMA_TOO_SHALLOW,    /**< DMA 总深度不足以覆盖一次主循环节拍 */
  I2S_IN_CFG_BAD_FRAME_NUM       /**< 每描述符帧数为 0 或过大 */
} i2s_in_cfg_status_t;

const char* i2s_in_cfg_status_name(i2s_in_cfg_status_t s);

/** 一组 I2S 采集参数（设备侧由宏填，宿主侧可任意构造以测检查逻辑）。 */
typedef struct {
  uint32_t sample_rate_hz;
  uint32_t slot_bits;
  uint32_t channels;
  uint32_t mclk_multiple;
  uint32_t dma_desc_num;
  uint32_t dma_frame_num;
} i2s_in_cfg_t;

/** 用上面那组宏填出**发布配置**。 */
i2s_in_cfg_t i2s_in_cfg_default(void);

/**
 * @brief 检查一组参数是否合法。返回第一个不满足的约束（`OK` = 全过）。
 *
 * @param cosumer_channels 消费侧（`audio_capture`）配置的通道数，用于对照
 *
 * ⚠️ **返回第一个**而不是"全部"：调用方要的是一条可执行的修复指令，
 *    而不是一份报告。真机上开机检查一次，失败就**明说是哪一条**。
 */
i2s_in_cfg_status_t i2s_in_cfg_check(const i2s_in_cfg_t* cfg, uint32_t consumer_channels);

/** 由这组参数算出的 MCLK 频率（Hz）；参数非法返回 0。 */
uint32_t i2s_in_mclk_hz(const i2s_in_cfg_t* cfg);

/** 由这组参数算出的 BCLK 频率（Hz）= 采样率 × 槽位 × 通道；非法返回 0。 */
uint32_t i2s_in_bclk_hz(const i2s_in_cfg_t* cfg);

/** 一个 DMA 描述符能装多少**帧**；非法返回 0。 */
uint32_t i2s_in_desc_frames(const i2s_in_cfg_t* cfg);

/** DMA 总深度能覆盖多少**毫秒**（用整数毫秒，避免引入浮点）。 */
uint32_t i2s_in_dma_span_ms(const i2s_in_cfg_t* cfg);

#ifdef __cplusplus
}
#endif

#endif /* I2S_IN_CONFIG_H */
