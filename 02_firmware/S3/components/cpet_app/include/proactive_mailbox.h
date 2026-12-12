#ifndef PROACTIVE_MAILBOX_H
#define PROACTIVE_MAILBOX_H

/**
 * @file proactive_mailbox.h
 * @brief **一个槽位的投递箱**：主循环投递，独立任务取走（纯逻辑，可宿主断言）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么是"一个槽位"而不是队列（这是本模块唯一的设计决定）
 * ══════════════════════════════════════════════════════════════════════════
 * 主动请求与"下载任务"不同：它**有保鲜期**。
 * "我听见周围有动静，想说句话"这条请求如果在队列里排了 30 秒才被处理，
 * 说出来的时候情境已经过去了 —— 而**过期的主动搭话比不说话更糟**：
 * 用户会觉得它莫名其妙、甚至有点吓人。
 *
 * ⇒ 采用**覆盖式单槽**：
 *   · 槽空 ⇒ 放进去；
 *   · 槽满 ⇒ **用新的覆盖旧的**，并把旧的那条记为 `superseded`；
 *   · 取走 ⇒ 清空槽。
 *
 * 于是"网络慢导致请求堆积"这件事在结构上**不可能发生**，
 * 而不是靠"记得给队列设上限"。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这段逻辑值得单独成模块并断言
 * ══════════════════════════════════════════════════════════════════════════
 * 这一段在真机上**极难观察**：投递与取走在两个任务里，
 * 出问题时表现为"偶尔不说话"或"偶尔说过期的话"，都很难复现。
 * 而它本身是纯状态转移（无锁需求由调用方保证：只允许
 * **一个生产者 + 一个消费者**，且本模块内部不做原子操作）。
 *
 * ⚠️ **这不是线程安全的**。设备侧必须保证只有一个任务写、一个任务读，
 *    并用临界区或队列语义包住（见 `cpet_app_glue.cpp` 的用法）。
 *    本模块只负责**状态转移的语义**，不负责并发原语 ——
 *    把并发与语义混在一起是"两边都测不了"的典型。
 */

#include <stdint.h>
#include "initiative.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ══════════════════════════════════════════════════════════════════════════
 * 🔴 v0.8.77：**反向槽** —— 独立任务把"要显示什么"交回主循环
 *
 * 缺口是 v0.8.76 我自己引入的：我给主动搭话加了动作与颜色，
 * 而那段代码在**主动性任务**里调 `ui_engine.set_face()` / `set_text()`。
 *
 * 而 `UICore` **没有任何并发保护**（全文件搜不到锁），
 * 主循环的 `ui_engine.tick()` 同时在**读**这些字段并据此算脏区。
 * ⇒ 两个任务**无同步地**读写同一个对象。
 *
 * 它是真机上最难查的那一类：平时看着正常，
 * 偶尔一次撕裂的脸/正文，且**无法复现**。
 *
 * ✅ 约定：**UI 状态只由主循环写。** 任务侧把结果放进这个槽，
 *    主循环在 `cpet_app_tick()` 里取走并应用。
 *
 * ⚠️ 为什么只有 UI 走反向槽，而**震动与灯保持立即调用**：
 *    那两个是 HAL 的"发出去就不管"的动作，不改任何共享状态，
 *    而且**立刻发生**才有意义 —— 隔 20ms 再震就是另一个手感。
 *    只有"改共享对象的字段"这件事需要回到主循环。
 *
 * ⚠️ 文本**由本槽自己存**（`text[]`），不借用调用方的指针：
 *    借用指针能省一次拷贝，却把"谁的生命周期更长"变成一条**隐含约定** ——
 *    而这一类约定正是最容易在改动中静默失效的东西。
 *    代价是 PROACTIVE_DISPLAY_TEXT_MAX 字节的固定占用，很便宜。
 *
 * ⚠️ 本槽同样**一个生产者 + 一个消费者**、**不做原子操作**，
 *    与正向槽同一约定（由调用方保证）。**新的直接盖掉旧的** ——
 *    攒下来的旧表情没有意义。
 * ══════════════════════════════════════════════════════════════════════════ */

/** 反向槽里文本的容量。**含结尾 0**；超出即截断（并如实反映在返回值里）。 */
#define PROACTIVE_DISPLAY_TEXT_MAX 192

typedef struct {
  int  pending;        /**< 1 = 槽里有待显示的答复 */
  int  face;           /**< `Face` 的整数值（本头文件刻意不依赖 io_engine）*/
  int  truncated;      /**< 1 = 文本因放不下被截断了（诊断用）*/
  char text[PROACTIVE_DISPLAY_TEXT_MAX];
} proactive_display_t;

typedef struct {
  initiative_req_t slot;      /**< 待投递的请求；`pending == 0` 时无效 */
  uint8_t  pending;           /**< 1 = 槽里有东西 */
  uint32_t post_ms;           /**< 投递时刻（用于保鲜期判断）*/
  uint32_t ttl_ms;            /**< 保鲜期（默认 8s）*/

  uint32_t posted;            /**< 累计投递次数（观测）*/
  uint32_t taken;             /**< 累计取走次数（观测）*/
  uint32_t superseded;        /**< 被新请求覆盖掉的旧请求数（观测）*/
  uint32_t stale_dropped;     /**< 取走时已过保鲜期而被丢弃的次数（观测）*/
  /* v0.8.77：反向槽（任务 -> 主循环的显示请求）。见文件末尾的说明。 */
  proactive_display_t display;
} proactive_mailbox_t;

/** 默认保鲜期：**8 秒**。超过这个时间还没被取走，就认为情境已过。 */
#define PROACTIVE_MAILBOX_TTL_MS_DEFAULT 8000u

void proactive_mailbox_init(proactive_mailbox_t* mb);

/**
 * @brief 投递一条请求（生产者侧，主循环里调）。
 *
 * @return 1 = 放进空槽；2 = **覆盖了槽里旧的那条**；0 = 参数非法
 *
 * ⚠️ 覆盖是**有意的**（见头文件），并把计数记在 `superseded` 上 ——
 *    这样"网络慢导致丢了多少条主动搭话"是**可观测**的，而不是静默发生。
 */
int proactive_mailbox_post(proactive_mailbox_t* mb, const initiative_req_t* req,
                           uint32_t now_ms);

/**
 * @brief 取走一条请求（消费者侧，独立任务里调）。
 *
 * @param out        取到的请求（可传 nullptr = 只查询并消费）
 * @param out_post_ms 投递时刻（可空）；用于日志"这条等了多久"
 * @return 1 = 取到且**仍在保鲜期内**；0 = 没有可取（空槽，或已过期被丢）
 *
 * 🔴 **过期的请求会被丢弃并返回 0**，而不是交给调用方去判断 ——
 *    因为"过期了还去说"比"不说"更糟，这个判断不该由每个调用点重复做。
 */
int proactive_mailbox_take(proactive_mailbox_t* mb, initiative_req_t* out,
                           uint32_t now_ms, uint32_t* out_post_ms);

/** 槽里现在有东西吗（不消费）。 */
int proactive_mailbox_has(const proactive_mailbox_t* mb);

void proactive_mailbox_set_ttl(proactive_mailbox_t* mb, uint32_t ttl_ms);
/**
 * @brief 投递一条"待显示"的答复（**消费者任务侧**调用）。
 *
 * @param face `Face` 的整数值
 * @param text 正文；可为 nullptr/空串（表示只换表情、不动正文）
 * @return 1 = 投递成功；0 = 参数非法
 *
 * ⚠️ 文本**被拷贝进槽里**（必要时截断并把 `truncated` 置 1）——
 *    所以调用方的缓冲可以立刻复用。
 */
int proactive_mailbox_post_display(proactive_mailbox_t* mb, int face, const char* text);

/**
 * @brief 取走待显示的答复（**主循环侧**调用），**取走即清空**。
 * @return 1 = 取到；0 = 没有
 */
int proactive_mailbox_take_display(proactive_mailbox_t* mb, proactive_display_t* out);


#ifdef __cplusplus
}
#endif

#endif /* PROACTIVE_MAILBOX_H */
