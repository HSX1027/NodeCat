#ifndef VOCALIZE_H
#define VOCALIZE_H

/**
 * @file vocalize.h
 * @brief **该不该出声、以及"声音赶不上表情"时怎么办**（纯逻辑，可宿主断言）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 硬件现实先摆清楚（决定了本模块的形状）
 * ══════════════════════════════════════════════════════════════════════════
 * 本设备**没有喇叭**：
 *   · S3 侧 `beep()` 驱动的是**马达**（蜂鸣器已取消），不是声音；
 *   · 全工程 **`tts` 出现 0 次** —— 没有任何语音合成通路；
 *   · 音频出去的路是 **S3 → HSPI → PICO → A2DP → 蓝牙耳机**，
 *     而且 A2DP 只在 `CPET_USE_A2DP` 且**耳机已连接**时才真的出声。
 *
 * 所以"让宠物说话"在本硬件上只有一条路：
 * **把文字送去云端合成 → 拿回 PCM → 经 PICO 播到蓝牙耳机**。
 * 也就是说：**说话至少要一次网络往返**，而且**耳机不一定连着**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 这个模块真正要解决的问题：**声音会迟到**
 * ══════════════════════════════════════════════════════════════════════════
 * 文字与表情是**立刻**显示的（本地），而语音要等一次网络往返。
 * 于是必然出现：
 *
 * ```
 *   t=0.0s  显示 [happy] 今天外面好热闹！  ← 用户已经看到了
 *   t=2.5s  语音"今天外面好热闹！"         ← 迟到的声音配着**新的**表情
 * ```
 *
 * **迟到的话比不说更糟**：用户会觉得它"反应迟钝、答非所问"。
 * 这与 `proactive_mailbox` 的保鲜期是同一条判断，只是这里的"情境"
 * 是**表情已经翻页**了。
 *
 * ⇒ 本模块给每条待说的话一个**年龄**，并让调用方在**说话前**确认
 *   "这句话是否还配得上当前的表情"。判断依据是**表情是否已经变过**：
 *   变了就说明语境已经过去，**放弃出声**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么"没接耳机也能正常工作"必须写进逻辑
 * ══════════════════════════════════════════════════════════════════════════
 * A2DP 未连接时如果**连请求都不发**，那么"宠物会说话"在大多数时候
 * 就是**静默**的；如果**照常发请求再丢弃音频**，那是浪费流量与电。
 * 两者都不对。正确做法是**分开判断**：
 *   · 值不值得合成（内容层面）→ `vocalize_should_speak()`
 *   · 现在能不能播（链路层面）→ `vocalize_can_play()`
 * 并且**明确报告"为什么没出声"**，否则用户只会看到"它不说话"。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 为什么不出声。**每一种都要能被区分**，否则用户无法判断问题在哪。 */
typedef enum {
  VOCALIZE_OK = 0,          /**< 会出声 */
  VOCALIZE_NO_TEXT,         /**< 没有可说的文本 */
  VOCALIZE_TOO_LONG,        /**< 太长（合成慢、流量大、而且不像宠物说的话）*/
  VOCALIZE_NO_LINK,         /**< 没有音频链路（A2DP 未连接 / 未编译）*/
  VOCALIZE_BUSY,            /**< 音频通路正被音乐等占用 */
  VOCALIZE_QUIET,           /**< 静音时段/用户不在场，不该出声打扰 */
  VOCALIZE_STALE,           /**< **已经过时**：表情已经翻页，声音会答非所问 */
  VOCALIZE_IN_CONVERSATION, /**< 正在对话（由对话方自己管语音，避免双重出声）*/
} vocalize_reason_t;

/** 决策输入。全部由调用方取好，本模块不读时钟、不碰硬件。 */
typedef struct {
  const char* text;        /**< 待说的文本（可空）*/
  uint8_t     has_link;    /**< 1 = 音频链路可用（A2DP 已连接）*/
  uint8_t     audio_busy;  /**< 1 = 音频通路被占用（例如正在放歌）*/
  uint8_t     quiet_time;  /**< 1 = 静音时段 */
  uint8_t     user_present;/**< 1 = 感知到用户在场 */
  uint8_t     in_conversation; /**< 1 = 正在对话 */
} vocalize_input_t;

/**
 * @brief 现在**值不值得**把这段文本送去合成。
 *
 * ⚠️ 本函数**不判断链路**（那是 `vocalize_can_play`）——
 *    分开判断是为了让"内容该说但链路不通"与"内容不该说"在日志里可区分。
 */
vocalize_reason_t vocalize_should_speak(const vocalize_input_t* in);

/** @brief 现在**能不能**真的播出来（链路层）。 */
vocalize_reason_t vocalize_can_play(const vocalize_input_t* in);

/**
 * @brief 一次待播的语音。**年龄**是本结构的核心字段。
 *
 * ⚠️ `face_generation` 记录"定这句话时的表情版本"。调用方在真正播出前
 *    把当前表情版本与它比较：**不等就说明表情已经翻页**，放弃出声。
 */
typedef struct {
  uint32_t face_generation;  /**< 定这句话时的表情版本号 */
  uint32_t born_ms;          /**< 合成请求发出的时刻 */
  uint16_t text_len;         /**< 文本长度（观测用）*/
} vocalize_ticket_t;

/** 默认最长可合成文本长度。**宠物说的话本来就短**，过长多半是模型跑偏。 */
#define VOCALIZE_TEXT_MAX 120
/** 默认保鲜期：**6 秒**。超过就认为语境已经过去。 */
#define VOCALIZE_TTL_MS_DEFAULT 6000u

/**
 * @brief 决定"这条语音还要不要播"。
 *
 * @param ticket       待播语音
 * @param now_ms       现在
 * @param face_gen_now 当前表情版本
 * @param ttl_ms       保鲜期（0 = 用默认）
 * @return `VOCALIZE_OK` = 可以播；否则是**具体原因**（`STALE` 两种情形都在内）
 *
 * 🔴 两种"过时"都要拦：
 *   ① **年龄超期**：网络太慢，音频回来时情境已经过去；
 *   ② **表情已翻页**：`face_generation` 不等 —— 即使年龄还小，
 *      声音也已经配不上画面了。
 *   第 ② 条容易被漏掉，而它正是"答非所问"的直接成因。
 */
vocalize_reason_t vocalize_check_ticket(const vocalize_ticket_t* ticket,
                                        uint32_t now_ms,
                                        uint32_t face_gen_now,
                                        uint32_t ttl_ms);

/** 原因的中文短名（给日志/UI，**不是**给 AI 的）。 */
const char* vocalize_reason_name(vocalize_reason_t r);

#ifdef __cplusplus
}
#endif

#endif /* VOCALIZE_H */
