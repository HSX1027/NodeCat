#ifndef AUDIO_PCM_H
#define AUDIO_PCM_H

/**
 * @file audio_pcm.h
 * @brief **ES7210 的 int32 交错帧 → 单声道 int16**（纯逻辑，可在宿主机逐条断言）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这是"采集通路"里最后一段**不依赖硬件**的环节
 * ══════════════════════════════════════════════════════════════════════════
 * 到 v0.8.40，音频链路的现状是：
 *
 * | 环节 | 状态 |
 * |---|---|
 * | 引脚定义（BCLK/LRCK/MCK/DIN） | ✅ `cpet_pins.h` |
 * | ES7210 的 I²C 配置（48k/2ch/从模式） | ✅ `es7210_config_48k_2ch()` |
 * | **I2S 外设读取** | 🔴 **不存在**（全工程 `i2s_` 出现 0 次） |
 * | int32 → int16 单声道 | 🔴 **不存在**（本模块补上） |
 * | 电平 / 基线 / VAD | ✅ `audio_level`（宿主 57 项） |
 * | 主动性的音频触发 | ✅ `proactive_engine`（但**此前没有来源**） |
 *
 * 也就是说：`audio_level` 期待 **int16**，而 ES7210 经 I2S 送来的是
 * **int32**（24 位有效数据，左对齐或右对齐取决于配置）。
 * 这一段转换是**纯算术**，不该与 `i2s_channel_read()` 混在一起 ——
 * 混在一起的结果就是"整条链路只有真机才能测"，而本项目已经因此吃过亏
 * （`media_store.cpp` 至今零宿主用例）。
 *
 * ⇒ 本模块只做转换，**不做任何 I2S 调用**；真机上由 `audio_in` 负责搬运。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 为什么必须**先削波再降位**（这条最容易写错）
 * ══════════════════════════════════════════════════════════════════════════
 * 直觉写法是 `(int16_t)(v >> shift)`。但 C 的右移是**算术右移**，
 * 而把 32 位截断成 16 位是**取低 16 位** —— 两者组合起来会**回绕**：
 *
 *   v = 0x0001_0000（即 65536，一个很响的正样本）>> 0 ⇒ 低 16 位 = 0x0000
 *   ⇒ 最响的样本变成 **0（静音）**，而不是饱和到最大。
 *
 * 后果不是"有噪声"，而是**响度被反向编码**：越响越接近 0。
 * 电平、VAD、主动性触发会全部**看起来在工作但判据相反** ——
 * 这正是本项目最怕的那类缺陷（不报错、方向错）。
 *
 * ⇒ 先按 int32 比较并**夹到 int16 值域**，再截断。
 */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief ES7210 数据的对齐方式。
 *
 * ES7210 在 24 位模式下经 I2S 送出的 32 位字里，有效位可能在**高处**或**低处**；
 * 两种都在真实硬件上出现过，所以做成显式参数，而**不是猜一个**。
 */
typedef enum {
  /** 有效数据在**高位**（32 位字里右移 `shift` 位后得到 16 位量级）。
   * 大多数 I2S 24-in-32 配置是这种。 */
  AUDIO_ALIGN_LEFT = 0,
  /** 有效数据在**低位**（值本身已是 16 位量级，只做夹取）。 */
  AUDIO_ALIGN_RIGHT = 1
} audio_align_t;

typedef struct {
  uint8_t channels;     /**< 每帧通道数（ES7210 配的是 2） */
  uint8_t channel;      /**< 取第几个通道（0 起）；`AUDIO_CHANNEL_MIX` = 下混全部 */
  uint8_t shift;        /**< 左对齐时的右移位数（24 位数据通常 8） */
  uint8_t align;        /**< `audio_align_t` */
} audio_pcm_config_t;

/** `channel` 传它表示"把所有通道平均下混"（降噪；声道更稳）。 */
#define AUDIO_CHANNEL_MIX 0xFF

/** 默认：2 通道、下混、左对齐、右移 8 位。 */
audio_pcm_config_t audio_pcm_config_default(void);

/** 夹到 int16 值域。导出以便单独断言（这是回绕防线的核心）。 */
int16_t audio_pcm_clamp16(int32_t v);

/** 把一个 int32 样本按其对齐方式转成 int16。 */
int16_t audio_pcm_convert_one(int32_t raw, const audio_pcm_config_t* cfg);

/**
 * @brief 把交错 int32 帧转成单声道 int16。
 *
 * @param dst     输出缓冲
 * @param dst_cap 输出**样本数**上限
 * @param src     输入（交错，`channels` 个一组）
 * @param src_n   输入**样本总数**（含所有通道）
 * @param cfg     参数
 * @return 写入的样本数；参数非法返回 0
 *
 * ⚠️ **只处理完整的帧**：`src_n` 不足一帧的尾巴被丢弃（返回值会体现）。
 *    宁可丢半帧，也不要让通道错位 —— 错位会让电平算的是另一个通道，
 *    而且**看起来仍然正常**（与 `audio_level_feed` 同一条理由）。
 */
uint32_t audio_pcm_downmix(int16_t* dst, uint32_t dst_cap,
                           const int32_t* src, uint32_t src_n,
                           const audio_pcm_config_t* cfg);

/** 交错 int32 里能取出多少个完整帧。 */
uint32_t audio_pcm_frame_count(uint32_t src_n, const audio_pcm_config_t* cfg);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_PCM_H */
