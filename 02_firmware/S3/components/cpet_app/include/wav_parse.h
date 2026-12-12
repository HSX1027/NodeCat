/**
 * @file wav_parse.h
 * @brief WAV（RIFF）头解析 —— **纯逻辑**，只算"PCM 数据在哪、什么规格"。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要它
 * ══════════════════════════════════════════════════════════════════════════
 * v0.8.88 把 `.wav` 从音频白名单里**移除**了，理由写在 `media_download_core.cpp`：
 *
 * > `.wav` 也移除了 —— 它字面上"只是 PCM 加个头"，而全工程搜 `RIFF` 零处，
 * > 没有东西解那个头 ⇒ 收下它等于承诺"能放 WAV"而实际放不出来。
 *
 * 本模块补的正是"解那个头"这一步。它与链路上其它解析器的分工一致：
 *
 * | 层 | 文件 | 能否宿主测试 |
 * |---|---|---|
 * | **头解析（PCM 在哪、什么规格）** | **本文件** | ✅ T59 |
 * | 逐帧读取 + 下行 | `wav_decoder`（待做，实现 `IAudioDecoder`）| ❌ 依赖文件 I/O |
 *
 * ⚠️ **本轮只交付解析器，`.wav` 仍然不进白名单。**
 *    理由是本项目已经摔过两次的那条：**"收了却放不出来"**。
 *    解析头 ≠ 能播放；把 `.wav` 加回白名单要等 `IAudioDecoder` 那条路真的通了。
 *    ⇒ 这条"未接线"如实记在 §未接线，而不是靠"解析器写好了"就宣布支持。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 解析 WAV 头最容易错的几处（都在下面用断言钉住）
 * ══════════════════════════════════════════════════════════════════════════
 * ① **`fmt ` 与 `data` 的顺序不保证**：规范允许任意顺序，真实文件里
 *    `LIST`/`fact`/`cue ` 等块会在 `data` 之前。**只认"第一个块是 fmt"会漏**。
 * ② **奇数长度的块后面有一个 padding 字节**，且**不计入**块长。
 *    忘了跳过它 ⇒ 之后所有块头都错位，而**偏移算出来的数据仍然是"看起来合法"的字节**。
 * ③ **`data` 长度可能是 0 或 0xFFFFFFFF**（流式写入/未知长度）⇒
 *    必须退化成"到文件尾"，而不是当成 0 字节数据。
 * ④ **`wFormatTag` 不是 1 就不是线性 PCM**（可能是 ADPCM/GSM/浮点）。
 *    按 PCM 放出来会是**噪声**，而**不会报错**。
 * ⑤ **`fmt ` 块长度可以是 16/18/40**（扩展格式）⇒ 只读前 16 字节是安全的，
 *    但**不能假定它就是 16**，否则会拿它去算下一个块的位置而错位。
 */
#ifndef WAV_PARSE_H
#define WAV_PARSE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  WAV_OK = 0,
  WAV_ERR_NULL,          /**< 参数为空 */
  WAV_ERR_NOT_RIFF,      /**< 开头不是 `RIFF` */
  WAV_ERR_NOT_WAVE,      /**< `RIFF` 之后不是 `WAVE` */
  WAV_ERR_TRUNCATED,     /**< 块头/块体超出缓冲 */
  WAV_ERR_NO_FMT,        /**< 没找到 `fmt ` 块 */
  WAV_ERR_NO_DATA,       /**< 没找到 `data` 块 */
  WAV_ERR_NOT_PCM,       /**< `wFormatTag != 1`（不是线性 PCM）*/
  WAV_ERR_BAD_FMT_SIZE,  /**< `fmt ` 块短于 16 字节 */
  WAV_ERR_BAD_CHANNELS,  /**< 通道数为 0 或过大 */
  WAV_ERR_BAD_RATE,      /**< 采样率为 0 */
  WAV_ERR_BAD_BITS       /**< 位深不是 8/16/24/32 */
} wav_status_t;

const char* wav_status_name(wav_status_t s);

typedef struct {
  uint16_t format_tag;    /**< 1 = 线性 PCM（其它一律拒绝）*/
  uint16_t channels;
  uint32_t sample_rate;
  uint32_t byte_rate;     /**< 头里声明的每秒字节数（可能是坏的，仅诊断用）*/
  uint16_t block_align;   /**< 每帧字节数（可能是坏的，仅诊断用）*/
  uint16_t bits;          /**< 位深 */

  size_t   data_offset;   /**< PCM 数据在缓冲里的偏移 */
  size_t   data_bytes;    /**< PCM 数据字节数（已按缓冲长度夹住）*/
  int      data_len_unknown;  /**< 1 = 头里写的长度不可信（0 或 0xFFFFFFFF）*/
  int      truncated_data;    /**< 1 = 头声明的长度超过缓冲（已夹住）*/
} wav_info_t;

/**
 * @brief 解析 WAV 头。
 *
 * @param buf 文件开头若干字节（**不必是整个文件**，只要覆盖到头与 `data` 块头）
 * @param len `buf` 的字节数
 * @param out 解析结果
 *
 * ⚠️ 本函数**不做 I/O、不分配内存**；`data_offset`/`data_bytes` 是 `buf` 内的区间。
 *    真正的读取由调用方（或将来的 `wav_decoder`）负责。
 */
wav_status_t wav_parse(const uint8_t* buf, size_t len, wav_info_t* out);

/**
 * @brief 由此头算出的每帧字节数（= 通道 × 位深/8）。
 *
 * ⚠️ **不用头里的 `block_align`**：那个字段在真实文件里被写坏是常见的，
 *    而 `block_align` 错了 ⇒ 帧边界错 ⇒ **整条音轨变成噪声而不报错**。
 *    用通道与位深算出来的值只依赖两个已校验的字段。
 *
 * 参数不合法（位深不是 8 的倍数等）返回 0。
 */
uint32_t wav_frame_bytes(const wav_info_t* info);

/**
 * @brief 头里的 `block_align` 是否与算出来的帧长一致。
 *
 * @return 1 = 一致；0 = 不一致（**可以播**，但要在日志里说出来）
 *
 * ⚠️ 与 `wav_frame_bytes()` 分开是有意的：不一致**不是致命错误**
 *    （很多编码器写得马虎），但它是一个**值得报出来的异常**。
 *    静默忽略会让"偶发噪声"这种问题永远查不出原因。
 */
int wav_block_align_agrees(const wav_info_t* info);

/** 由头算出的播放时长（毫秒）；参数非法或未知长度返回 0。 */
uint32_t wav_duration_ms(const wav_info_t* info);

/* ══════════════════════════════════════════════════════════════════════════
 * 🔴 v0.8.90：**A2DP 契约检查** —— 这是"能不能放"的判据，不是"能不能解析"
 * ══════════════════════════════════════════════════════════════════════════
 * 下行固定 **44.1kHz / 2ch / 16bit**（见 `a2dp_source.h`），而 WAV 头里可以
 * 是**任意**采样率/位深/声道数。
 *
 * ⚠️ 不检查的后果**不是报错，而是"听起来不对"**：
 *    · 8 kHz 单声道 WAV 按 44.1 kHz 送 ⇒ **慢 5.5 倍**、且像被拉长；
 *    · 24-bit 样本按 16-bit 解释 ⇒ **全是噪声**；
 *    · 单声道不复制则只有一只耳朵响。
 *
 * 三种都不报错 ⇒ 用户以为"文件坏了"或"AI 写错了"，
 * 而这正是本项目反复修的那类缺陷（入口收、下游用不上）。
 *
 * ⚠️ **本函数只判断，不转换。** 重采样与位深转换是**真 DSP**：
 *    做一半（比如只对 8k 做线性插值）会把"明显不对"变成"稍有瑕疵"，
 *    反而更难发现。⇒ 现阶段**只放行已经符合契约的**，
 *    其余给出**可读的具体原因**。
 */
typedef enum {
  WAV_PLAY_OK = 0,
  WAV_PLAY_ERR_RATE,      /**< 采样率不是 44100 */
  WAV_PLAY_ERR_BITS,      /**< 位深不是 16 */
  WAV_PLAY_ERR_CHANNELS,  /**< 声道数不是 1 或 2 */
  WAV_PLAY_ERR_LENGTH,    /**< 长度未知（无法判断/无法报进度）*/
  WAV_PLAY_ERR_NO_DATA    /**< 没有任何 PCM 数据 */
} wav_play_status_t;

const char* wav_play_status_name(wav_play_status_t s);

/** A2DP 下行**必须**的采样率。 */
#define WAV_PLAY_RATE   44100u
/** A2DP 下行**必须**的位深。 */
#define WAV_PLAY_BITS   16u

/**
 * @brief 这份 WAV 是否满足 A2DP 下行契约。
 *
 * @param info 已解析的头
 * @param out_reason 失败原因（可为 nullptr）；成功时写空串
 * @param reason_cap `out_reason` 容量
 *
 * ⚠️ **长度未知也拒绝**：`data` 长度 0/0xFFFFFFFF 的流式 WAV 无法报进度，
 *    而播放器的状态机依赖长度。宁可说"不支持"而不是放到一半卡住。
 */
wav_play_status_t wav_check_playable(const wav_info_t* info,
                                    char* out_reason, size_t reason_cap);

#ifdef __cplusplus
}
#endif

#endif /* WAV_PARSE_H */
