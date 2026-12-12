/**
 * @file timer_slots.cpp
 * @brief 定时器槽位管理。三条静默失败与回绕判据见 timer_slots.h。
 */
#include "timer_slots.h"

#include <stdio.h>
#include <string.h>

void timer_table_reset(timer_table_t* t) {
  if (!t) return;
  memset(t, 0, sizeof(*t));
}

int timer_active_count(const timer_table_t* t) {
  if (!t) return 0;
  int n = 0;
  for (int i = 0; i < TIMER_SLOT_COUNT; ++i)
    if (t->slots[i].active) ++n;
  return n;
}

timer_slot_status_t timer_set_slot(timer_table_t* t,
                                   const char* name,
                                   uint32_t seconds,
                                   uint32_t now_ms,
                                   uint32_t* out_flags) {
  if (out_flags) *out_flags = 0;
  if (!t) return TIMER_SLOT_FULL;

  for (int i = 0; i < TIMER_SLOT_COUNT; ++i) {
    timer_slot_t* s = &t->slots[i];
    if (s->active) continue;

    /* ── 名字：**明确报告截断**（原实现静默丢弃 24 字节之后的部分）──────
     * 名字是 AI 用来标识定时器的；截断后两个长名字可能**前缀相同** ⇒
     * 变成同一个 ⇒ 取消/查询会命中另一个。 */
    const char* src = name ? name : "";
    const size_t n = strlen(src);
    if (n >= TIMER_NAME_CAP) {
      if (out_flags) *out_flags |= TIMER_NAME_TRUNCATED;
      memcpy(s->name, src, TIMER_NAME_CAP - 1);
      s->name[TIMER_NAME_CAP - 1] = '\0';
    } else {
      memcpy(s->name, src, n + 1);
    }

    s->deadline_ms = now_ms + seconds * 1000UL;
    s->active = 1;
    return TIMER_SLOT_OK;
  }

  /* 槽位全满。**原实现从这里直接返回 void，请求静默消失。** */
  return TIMER_SLOT_FULL;
}

/** 回绕安全的有符号差值：`now` 是否已达到或越过 `deadline`。
 *
 * ⚠️ 这**不是** `now >= deadline`。绝对比较在 32 位时间回绕时会**变假**
 *    （约 49.7 天一次），定时器于是**卡住**直到时钟绕过一整圈。
 *    有符号差值在回绕处自然正确。
 *
 * ⚠️ 单独立成函数是有意的：这样 T75 可以直接对着**回绕样例**断言，
 *    而不必等真机跑 49.7 天。 */
static int deadline_reached(uint32_t now_ms, uint32_t deadline_ms) {
  return (int32_t)(now_ms - deadline_ms) >= 0;
}

int timer_take_expired(timer_table_t* t, uint32_t now_ms,
                       char (*out_names)[TIMER_NAME_CAP], int out_cap) {
  if (!t) return 0;
  int fired = 0;
  for (int i = 0; i < TIMER_SLOT_COUNT; ++i) {
    timer_slot_t* s = &t->slots[i];
    if (!s->active) continue;
    if (!deadline_reached(now_ms, s->deadline_ms)) continue;

    /* 先**消费**再写输出：即使输出缓冲放不下，这个定时器也确实到期了，
     * 不能留在表里下一轮再"到期"一次 —— 那会变成**重复触发**。 */
    s->active = 0;
    if (out_names && fired < out_cap) {
      memcpy(out_names[fired], s->name, TIMER_NAME_CAP);
    }
    ++fired;
  }
  /* ⚠️ 返回值是**到期总数**，可能大于 out_cap。
   *    调用方据此知道"还有更多没拿到"，而不是以为只有这些。 */
  return fired;
}
