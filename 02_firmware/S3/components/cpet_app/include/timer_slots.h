#ifndef TIMER_SLOTS_H
#define TIMER_SLOTS_H

/**
 * @file timer_slots.h
 * @brief 定时器槽位管理 —— 纯逻辑，宿主可测。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么抽它：三条**静默失败**，每一条都会让 AI 以为自己做成了
 * ══════════════════════════════════════════════════════════════════════════
 * 这段原本是 `S3HalIdf::timer_set()` 与 `S3HalIdf::poll()` 里两个小循环。
 * 它喂的是规则引擎的 `timer` 触发器 —— **AI 产物里"等 30 秒再做某事"的唯一手段**。
 *
 * **① 槽位满时 `timer_set` 静默失败。**
 *    原实现 `for (...) { if (!t.active) { ...; return; } }` —— 循环结束就**什么都没做**，
 *    **不返回任何状态**。于是第 9 个定时器请求**消失**，而调用方（AI 契约）
 *    认为自己设好了。⇒ 表现为"**这条规则有时候触发有时候不触发**"。
 *    本模块把结果**报出来**（`TIMER_SLOT_FULL`），让调用方有机会说清楚。
 *
 * **② 名字超长会被静默截断。**
 *    原实现 `strncpy(..., sizeof(t.name) - 1)` —— 24 字节之后**丢掉**，
 *    没有任何提示。名字是 AI 用来**标识**定时器的（`timer_set("cook", 60)`），
 *    截断后两个不同的长名字可能**变成同一个**（前缀相同），
 *    于是"取消/查询某个定时器"会命中**另一个**。
 *    ⇒ 本模块**明确报告截断**（`TIMER_NAME_TRUNCATED` 位）。
 *
 * **③ 到期判定用无符号时间差，回绕安全但**容易写反**。**
 *    原实现是 `now_ms >= t.deadline_ms` —— 这是**绝对比较**，
 *    而 `hal_now_ms()` 会回绕（`esp_timer_get_time()/1000` 截断到 32 位，
 *    约 49.7 天）。回绕瞬间 `now_ms` 变小 ⇒ `now_ms >= deadline` 变假 ⇒
 *    **定时器卡住直到时钟绕过一整圈**。
 *    ⚠️ 正确的判据是**有符号差值** `(int32_t)(now - deadline) >= 0`，
 *    它在回绕处**自然正确**（这也是本项目"静默错"清单里的一类）。
 *    ⇒ 本模块用差值判据，并在 T75 里**专门用回绕样例钉住**。
 */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 槽位数（与原 `timers_[8]` 一致）。 */
#define TIMER_SLOT_COUNT   8
/** 名字缓冲区（与原 `char name[24]` 一致）。 */
#define TIMER_NAME_CAP     24

/** 一次 `timer_set` 的结果。 */
typedef enum {
  TIMER_SLOT_OK = 0,     /**< 已排入 */
  TIMER_SLOT_FULL,       /**< **槽位全满 —— 请求被丢弃**（原实现静默丢弃） */
} timer_slot_status_t;

/** 结果附加信息位。 */
#define TIMER_NAME_TRUNCATED  (1u << 0)   /**< 名字被截断 */

typedef struct {
  char     name[TIMER_NAME_CAP];
  uint32_t deadline_ms;
  int      active;
} timer_slot_t;

typedef struct {
  timer_slot_t slots[TIMER_SLOT_COUNT];
} timer_table_t;

/** 清空（供测试与初始化用）。 */
void timer_table_reset(timer_table_t* t);

/**
 * @brief 排入一个定时器。
 *
 * @param seconds 秒数；**0 是合法的**（下一轮轮询即到期）。
 * @param out_flags 可为 NULL；置 `TIMER_NAME_TRUNCATED` 表示名字被截断。
 * @return `TIMER_SLOT_OK` 或 `TIMER_SLOT_FULL`。
 */
timer_slot_status_t timer_set_slot(timer_table_t* t,
                                   const char* name,
                                   uint32_t seconds,
                                   uint32_t now_ms,
                                   uint32_t* out_flags);

/**
 * @brief 取出所有**已到期**的定时器名字（并标记为非活动）。
 *
 * @param out_names 接收名字的缓冲（每个至少 `TIMER_NAME_CAP` 字节）
 * @param out_cap   `out_names` 能容纳多少个名字
 * @return 到期的个数（**可能大于 `out_cap`**，此时多出的会被丢弃 ——
 *         调用方据此知道"还有更多"，而不是以为只有这些）。
 */
int timer_take_expired(timer_table_t* t, uint32_t now_ms,
                       char (*out_names)[TIMER_NAME_CAP], int out_cap);

/** 当前活动槽位数（供断言与诊断）。 */
int timer_active_count(const timer_table_t* t);

#ifdef __cplusplus
}
#endif

#endif /* TIMER_SLOTS_H */
