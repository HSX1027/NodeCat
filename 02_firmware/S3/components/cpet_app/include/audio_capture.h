/**
 * @file audio_capture.h
 * @brief **采集通路里"不依赖硬件"的那一段**：把 I2S 每次读回来的零散样本，
 *        累积成**完整的多通道帧**再交给 `audio_pcm_downmix()`。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 缺口（本轮补的是哪一段）
 * ══════════════════════════════════════════════════════════════════════════
 * v0.8.40 之后这条链路的现状是：
 *
 * | 环节 | 状态 |
 * |---|---|
 * | 引脚定义（BCLK/LRCK/MCK/DIN）| ✅ `cpet_pins.h` |
 * | ES7210 的 I²C 配置 | ✅ `es7210_config_48k_2ch()` |
 * | **I2S 读取** | 🔴 不存在（全工程 `i2s_` 出现 0 次）|
 * | int32 交错 → int16 单声道 | ✅ `audio_pcm` |
 * | 电平 / 基线 / VAD | ✅ `audio_level`（宿主 57 项）|
 * | 主动性的音频触发 | ✅ `proactive_engine`（但**此前没有来源**）|
 *
 * 也就是说：**除了"真的去读 I2S"这一步，别的都写好了。**
 *
 * 本模块补的是那一步里**能与硬件分开**的部分：
 * `i2s_channel_read()` 读回来的是**任意字节数**（受 DMA 缓冲与超时影响），
 * 而 `audio_pcm_downmix()` 明确要求输入是**整帧**交错的
 * （它的注释写着"不足一帧的尾巴被丢弃，宁可丢半帧也不要让通道错位"）。
 *
 * 🔴 **直接逐块调用 downmix 会怎样**：每块尾部那半个帧被丢掉，
 *    于是**每块都错开一点** —— 下一次调用时"通道 0/1"的角色就反了。
 *    而 `audio_level` 只看电平：**它会继续输出看起来正常的数**，
 *    只是从此算的是另一个通道（通常是同一声道的延迟版本）。
 *    这类错**不会报错、不会静音、只是方向错了** —— 与本项目最怕的那类缺陷同形。
 *
 * ⇒ 所以需要一个**累积器**：把零散的样本拼成整帧，帧的边界在两次读之间保持。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * ⚠️ 三方接口（I2S / ES7210 / audio_pcm）的**单位混用**是本模块的另一个理由
 * ══════════════════════════════════════════════════════════════════════════
 * | 名字 | 单位 |
 * |---|---|
 * | `i2s_channel_read(..., size_t*bytes_read, ...)` | **字节** |
 * | `audio_pcm_downmix(..., src_n, ...)` | **样本数**（int32 个数）|
 * | `audio_level_feed(..., n, ...)` | **样本数**（int16 个数）|
 *
 * 本模块把这些单位在**一个地方**换算清楚（`AUDIO_CAPTURE_BYTES_PER_SAMPLE`），
 * 而不是散在调用点 —— 这类错（字节当样本）在真机上表现为"电平只有一半"
 * 或"读到一半就没了"，都不报错。
 */
#ifndef AUDIO_CAPTURE_H
#define AUDIO_CAPTURE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** I2S 每个样本占几个字节。
 *
 * ES7210 在 24 位模式下，**每个样本在 I2S 上占 32 位**（4 字节）。
 * 所以"字节数 = 样本数 × 4"，而**不是** × 2 或 × 3。
 * ⚠️ 这个常数写错是"读到一半"的经典原因，所以给它一个名字。 */
#define AUDIO_CAPTURE_BYTES_PER_SAMPLE 4u

/** 累积器里最多缓存多少 int32 样本。
 *
 * 取 4 帧 @ 2 通道 = 8 个样本的若干倍，留足余量；
 * 缓冲小到不会占内存，大到能吸收一次超长读取。
 * ⚠️ 满了之后本模块**丢弃最旧的**并计数，而不是覆盖一半 ——
 *    "覆盖一半"会让通道错位（本模块存在的全部理由）。 */
#define AUDIO_CAPTURE_MAX_SAMPLES 512u

/** 累积器状态。**调用方持有**（放设备侧就是一个静态）。 */
typedef struct {
  int32_t  buf[AUDIO_CAPTURE_MAX_SAMPLES];
  uint32_t len;            /**< `buf` 里已有的样本数（含所有通道）*/
  uint32_t pending;        /**< `len % channels`：等待凑齐的那几个样本 */
  uint8_t  channels;       /**< 每帧通道数；0 = 未配置 */
  /* ── 观测量（真机上"读得对不对"只能靠它）── */
  uint32_t reads;          /**< 调用 `feed` 的次数 */
  uint32_t frames_out;     /**< 累计交出的**完整帧**数 */
  uint32_t bytes_in;       /**< 累计吃进多少字节（用于与 I2S 计数对照）*/
  uint32_t odd_events;     /**< 有多少次"这次读进来的不是整帧" */
  uint32_t overflow_drops; /**< 因缓冲满而丢弃的样本数 */
} audio_capture_t;

/** 初始化（`channels` 通常为 2）。`channels == 0` 会让 `feed` 直接拒绝。 */
void audio_capture_init(audio_capture_t* c, uint8_t channels);

/** 重新配置通道数（会清空缓冲 —— 因为旧缓冲的帧边界不再有意义）。 */
void audio_capture_set_channels(audio_capture_t* c, uint8_t channels);

/** 清空累积内容与观测量（通道数保留）。 */
void audio_capture_reset(audio_capture_t* c);

/**
 * @brief 把一次 I2S 读到的**字节**喂进累积器，并交出所有**完整帧**。
 *
 * @param bytes      读到的原始字节（`i2s_channel_read` 的输出）
 * @param n_bytes    字节数（**不是**样本数）
 * @param out        输出：完整的交错 int32 样本（可传 nullptr = 只要计数）
 * @param out_cap    `out` 的**样本数**容量
 * @param out_n      写入的样本数（可传 nullptr）
 * @return 交出的**完整帧**数
 *
 * ⚠️ 返回的是**帧数**而不是样本数 —— 因为"交出整帧"正是本模块的契约，
 *    返回值与 `out_n`（样本数）是两件事，混起来会让调用方算错。
 *
 * ⚠️ `n_bytes` 不是 4 的倍数时，**尾部那几个字节被丢弃**：半个样本无法
 *    还原，猜一个值比丢更糟。这种情况计入 `odd_events`（真机上要能看见）。
 */
uint32_t audio_capture_feed(audio_capture_t* c,
                            const uint8_t* bytes, size_t n_bytes,
                            int32_t* out, uint32_t out_cap, uint32_t* out_n);

/** 还有几个样本在等凑帧（诊断用）。 */
uint32_t audio_capture_pending(const audio_capture_t* c);

/** 把累积器里**凑不满一帧**的残留丢掉，并返回丢掉的样本数。
 *
 * ⚠️ 什么时候该调：**一段话说完之后**。残留可能是坏数据；
 *    留着它会让**下一段**的第一个帧错位。
 *    （与 `audio_level` 的"只处理整帧"同一条理由。） */
uint32_t audio_capture_flush_partial(audio_capture_t* c);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_CAPTURE_H */
