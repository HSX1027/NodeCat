#ifndef TTS_CACHE_H
#define TTS_CACHE_H

/**
 * @file tts_cache.h
 * @brief **把要说的文字变成"不会重复合成"的语音单元**（纯逻辑，可宿主断言）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 硬件现实决定的三件事（承接 v0.8.48）
 * ══════════════════════════════════════════════════════════════════════════
 * 本设备没有喇叭，说话必须**云端合成**，而合成意味着一次网络往返 + 一笔流量。
 * 由此有三个必须处理的问题：
 *
 * **① 重复合成。** 宠物的话**高度重复** —— "我困了""摸摸我""今天好热闹"
 *    这类短句一天可能出现几十次。若每次都重新合成，
 *    流量与延迟都被浪费在**一模一样**的内容上。
 *    ⇒ 需要**以（文本 + 音色）为键的缓存**。
 *
 * **② 失败的字符串会被无限重试。** 某段文本如果合成**总是失败**
 *    （含模型不会念的字符、服务端拒绝），而失败**不被记住**，
 *    那么每次主动搭话都会再花一次完整的超时。
 *    在"高频主动"这个前提下，那是**每次都卡一下**。
 *    ⇒ 失败**也要进缓存**（带过期），与"资源被硬件占用"同样处理：
 *      记住它，而不是反复撞。
 *
 * **③ 语音数据很大。** 一段 3 秒 16kHz 单声道 PCM 就是约 96 KB。
 *    缓存不能无界 ⇒ 必须有**字节预算**，且**淘汰是可观测的**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 与 `proactive_mailbox` 的分工（不要混）
 * ══════════════════════════════════════════════════════════════════════════
 * | 模块 | 管的生命周期 |
 * |---|---|
 * | `proactive_mailbox` | **这一次提案**（还没发出的请求，8 秒保鲜）|
 * | `tts_cache`（本模块） | **这句话本身**（合成过一次就长期可用）|
 *
 * 两者不是一件事：请求会过期，而"这句话怎么念"可以留着。
 *
 * ⚠️ 本模块**不存音频字节** —— 它只记"哪个键、什么状态、多大"。
 *    真实字节由调用方存放（SD 卡 / PSRAM），因为那涉及真实的存储介质，
 *    而**把存储介质混进状态机是最容易把两边都测糊的做法**。
 */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 缓存条目状态。 */
typedef enum {
  TTS_SLOT_EMPTY = 0,   /**< 空槽 */
  TTS_SLOT_PENDING,     /**< **正在合成**（防止同一句被并发请求两次）*/
  TTS_SLOT_READY,       /**< 已合成，可播 */
  TTS_SLOT_FAILED,      /**< 合成失败，**记住它**（带过期）*/
  /**
   * **本固件不支持合成** —— 与 `EMPTY`/`FAILED` 都不同，必须单列。
   *
   * 🔴 为什么不能借用 `FAILED`：`FAILED` 的语义是"试过了，这句不行"，
   *    它带过期、**过期后会重试**。而"合成能力不存在"不会因为等待而变好 ——
   *    借用 `FAILED` 会让日志说"这句刚失败过"，把一个**能力缺口**
   *    说成一次**偶发失败**，读日志的人会去查网络，而不是查构建配置。
   *
   * 🔴 更不能像 v0.8.49 的接线那样**直接进 `PENDING`**：
   *    那条路径**没有任何东西会把它推进到 READY/FAILED** ——
   *    槽会被"正在合成"永久占住，日志还会显示"新句需合成"，
   *    让人以为合成正在路上。**这是我在 v0.8.49 犯的错，本轮修掉。**
   */
  TTS_SLOT_UNAVAILABLE,
} tts_slot_state_t;

/** 默认槽数。**刻意小**：宠物的话重复率高，少量槽就能覆盖大部分重复。 */
#define TTS_CACHE_SLOTS_DEFAULT 8
/** 默认字节预算：**384 KB**（约 4 秒音频 × 若干条，够覆盖常用短句）。 */
#define TTS_CACHE_BUDGET_DEFAULT (384u * 1024u)
/** 失败条目的保鲜期：**5 分钟**。之后允许再试（服务端可能已经好了）。 */
#define TTS_FAIL_TTL_MS_DEFAULT (5u * 60u * 1000u)

typedef struct {
  uint32_t key;           /**< 文本+音色的哈希（0 = 空槽）*/
  tts_slot_state_t state;
  uint32_t born_ms;       /**< 进入当前状态的时刻（失败过期用）*/
  uint32_t bytes;         /**< 音频字节数（仅 READY 有效；PENDING/FAILED 为 0）*/
} tts_slot_t;

typedef struct {
  tts_slot_t slot[TTS_CACHE_SLOTS_DEFAULT];
  uint32_t used_bytes;    /**< READY 条目占用的总字节 */
  uint32_t budget_bytes;  /**< 字节预算 */
  uint32_t fail_ttl_ms;   /**< 失败保鲜期 */

  /* 观测：这些数字决定了"缓存到底有没有用"。没有它们，
   * 一个恒不命中的缓存看起来和"没有缓存"一模一样。 */
  uint32_t lookups;       /**< 查询次数 */
  uint32_t hits_ready;    /**< 命中可用音频 */
  uint32_t hits_pending;  /**< 命中"正在合成"（**避免重复请求**）*/
  uint32_t hits_failed;   /**< 命中"刚失败过"（避免反复撞）*/
  uint32_t misses;        /**< 未命中 */
  uint32_t evictions;     /**< 因预算淘汰的次数 */
} tts_cache_t;

void tts_cache_init(tts_cache_t* c);
void tts_cache_set_budget(tts_cache_t* c, uint32_t bytes);

/**
 * @brief **本固件是否具备合成能力**。
 *
 * ⚠️ 这是一个**编译期/配置期**的属性，不是运行期状态：
 *    置为 1 需要同时具备
 *      · 云端 TTS 接口（URL + 鉴权 + 请求格式已确定）
 *      · 音频回传通路（二进制，不能走 JSON 文本回应）
 *      · 音频字节的真实存放（TF 卡 / PSRAM）
 *    三者齐备之前，**如实报 `0`**，而不是让上层以为它在工作。
 */
int tts_cache_available(void);

/** 状态的中文短名（给日志，**不是**给 AI 的）。 */
const char* tts_cache_reason_name(tts_slot_state_t s);

/** 允许调用方显式声明能力（用于测试与将来的配置开关）。 */
void tts_cache_set_available(int on);

/**
 * @brief 算缓存键（文本 + 音色）。
 *
 * ⚠️ **必须把音色算进键里**：同一句话换个音色就是**另一段音频**，
 *    只按文本做键会把 A 音色的音频当成 B 音色的播放出来。
 */
uint32_t tts_cache_key(const char* text, const char* voice);

/** 查询结果（一次查询同时告诉调用方"是什么状态"与"槽在哪"）。 */
typedef struct {
  tts_slot_state_t state; /**< `EMPTY` = 未命中 */
  int              index; /**< 槽下标；未命中为 -1 */
} tts_cache_lookup_t;

/**
 * @brief 查一句话。
 *
 * @param now_ms 用于判断 `FAILED` 是否已过期（过期则当**未命中**）
 *
 * ⚠️ 过期的失败**当未命中**（允许重试），
 *    但**必须真的清掉那个槽** —— 否则它一直占着位置，
 *    新条目无处可放，表现为"缓存明明很小却总是淘汰"。
 */
tts_cache_lookup_t tts_cache_lookup(tts_cache_t* c, uint32_t key, uint32_t now_ms);

/**
 * @brief 开始合成：占一个槽并置为 `PENDING`。
 *
 * @return 槽下标（>=0）；失败返回 -1
 *
 * 之所以要单独的 `begin`：**同一句话可能在两次主动搭话里同时被需要**。
 * 没有 `PENDING` 状态就会发出两次合成请求，而网络是最贵的资源。
 */
int tts_cache_begin(tts_cache_t* c, uint32_t key, uint32_t now_ms);

/** 合成成功：置 `READY` 并记账字节数。 */
void tts_cache_mark_ready(tts_cache_t* c, int index, uint32_t bytes);

/** 合成失败：置 `FAILED`（**记住它**，避免高频重试同一段）。 */
void tts_cache_mark_failed(tts_cache_t* c, int index, uint32_t now_ms);

/** 当前 READY 占用字节。 */
uint32_t tts_cache_used_bytes(const tts_cache_t* c);

/** 命中率（0..100）；没有任何查询时返回 0。 */
uint32_t tts_cache_hit_rate_pct(const tts_cache_t* c);

#ifdef __cplusplus
}
#endif

#endif /* TTS_CACHE_H */
