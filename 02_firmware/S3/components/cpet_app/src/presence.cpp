/**
 * @file presence.cpp
 * @brief 在场与对话状态机。三条易错点见头文件。
 */
#include "presence.h"
#include <string.h>

#define PRESENCE_TOUCH_HOLD_MS_DEFAULT 1000u   /* 按住期间至少算 1s 在场 */
#define PRESENCE_HOLD_MS_DEFAULT      30000u   /* 一次互动后算在场 30s */
#define PRESENCE_CONV_GRACE_MS_DEFAULT 12000u  /* 对话静默 12s 结束 */

/* 🔴 时间比较**一律**用有符号差值：
 *    `now - last` 在无符号下，一旦 now 比 last 小（重启、时钟源切换、
 *    或调用方传了个更小的值）就会下溢成一个**巨大**的数，
 *    于是"刚互动过"被算成"已经静默了 49 天"。
 *    用 int32_t 差值则负数自然表示"倒退"，可以直接判掉。 */
static int32_t since(uint32_t now, uint32_t then) {
  return (int32_t)(now - then);
}

void presence_init(presence_t* p, uint32_t now_ms) {
  if (!p) return;
  memset(p, 0, sizeof(*p));
  p->last_interaction_ms = now_ms;
  p->present_hold_ms     = PRESENCE_HOLD_MS_DEFAULT;
  p->conv_grace_ms       = PRESENCE_CONV_GRACE_MS_DEFAULT;
  p->present             = 1;      /* 刚开机：**当作有人在场**。
                                    * 理由：开机配网/看开机动画的时刻人一定在；
                                    * 而"当作没人"会让它开机就自顾自说话。 */
  p->in_conversation     = 0;
}

void presence_configure(presence_t* p, uint32_t present_hold_ms,
                        uint32_t touch_hold_ms, uint32_t conv_grace_ms) {
  if (!p) return;
  if (present_hold_ms) p->present_hold_ms = present_hold_ms;
  if (conv_grace_ms)   p->conv_grace_ms   = conv_grace_ms;
  (void)touch_hold_ms;      /* 触摸保持由 `presence_note_touch` 的 down 标志决定，
                             * 不需要单独阈值 —— 抬起就是抬起。保留参数是为了
                             * 调用方语义完整（且以后若要"防抖"有用）。 */
}

void presence_note_interaction(presence_t* p, uint32_t now_ms) {
  if (!p) return;
  p->last_interaction_ms = now_ms;
  p->present = 1;
  ++p->interactions;
}

void presence_note_touch(presence_t* p, uint32_t now_ms, int down) {
  if (!p) return;
  if (down) {
    if (!p->touch_down) {
      p->touch_down = 1;
      p->touch_down_ms = now_ms;
      presence_note_interaction(p, now_ms);
    }
    /* 按住期间每个周期都刷新互动时刻 —— 否则"按住不放"会在 hold 到期后
     * 变成"不在场"，而用户的手明明还在屏上。 */
    p->last_interaction_ms = now_ms;
    p->present = 1;
  } else {
    if (p->touch_down) {
      p->touch_down = 0;
      /* 🔴 这里**必须走 `presence_note_interaction()`**，不能只自己赋两个字段。
       *    我第一版写的就是"只刷 last_interaction_ms 和 present"，
       *    注释还写着"抬起也算一次互动" —— 而**计数没有加**。
       *    于是"按下/抬起 = 两次互动"这个契约在计数上不成立，
       *    调用方拿 `interactions` 做任何统计都会偏小一半。
       *    是 T35 的"抬起再算一次"断言把它抓出来的。 */
      presence_note_interaction(p, now_ms);
    }
  }
}

void presence_note_user_spoke(presence_t* p, uint32_t now_ms) {
  if (!p) return;
  p->last_interaction_ms = now_ms;
  p->last_activity_ms = now_ms;
  p->present = 1;
  if (!p->in_conversation) {
    p->in_conversation = 1;
    ++p->conv_enters;
  }
  ++p->interactions;
}

void presence_note_assistant_replied(presence_t* p, uint32_t now_ms) {
  if (!p) return;
  /* 它说话了 ⇒ 人肯定还在（不然它不会答）*/
  p->last_interaction_ms = now_ms;
  p->last_activity_ms = now_ms;
  p->present = 1;
  if (!p->in_conversation) {
    p->in_conversation = 1;
    ++p->conv_enters;
  }
}

void presence_note_conversation_end(presence_t* p) {
  if (!p) return;
  if (p->in_conversation) {
    p->in_conversation = 0;
    ++p->conv_exits;
  }
}

uint32_t presence_idle_ms(const presence_t* p, uint32_t now_ms) {
  if (!p) return 0;
  const int32_t d = since(now_ms, p->last_interaction_ms);
  return (d > 0) ? (uint32_t)d : 0;      /* 时间倒退 ⇒ 当作 0，不返回巨大值 */
}

int presence_tick(presence_t* p, uint32_t now_ms) {
  if (!p) return 0;

  /* ── 在场：按住 ⇒ 在场；否则看距上次互动多久 ── */
  if (p->touch_down) {
    p->present = 1;
  } else {
    const int32_t d = since(now_ms, p->last_interaction_ms);
    if (d < 0) {
      /* 时间倒退（重启/时钟源变化）：**不要把上一次互动当成很久以前**。
       * 保守地当作"刚刚互动过"，否则会瞬间变成"没人、可以随便说话"。 */
      p->last_interaction_ms = now_ms;
      p->present = 1;
    } else {
      /* 边界**含端**：说"按住 30s 算在场"，第 30s 那一刻就该还在场。
       * （`<` 与 `<=` 在真机上只差一帧，但断言必须说得清是哪一个。） */
      p->present = ((uint32_t)d <= p->present_hold_ms) ? 1 : 0;
    }
  }

  /* ── 对话：按**最后一次活动**判断（而不是进入时刻）──
   *    否则一次长对话会在进入后固定时间到点就"自动闭嘴"。 */
  if (p->in_conversation) {
    const int32_t d = since(now_ms, p->last_activity_ms);
    if (d < 0) {
      p->last_activity_ms = now_ms;
    } else if ((uint32_t)d > p->conv_grace_ms) {
      /* 同样含端：静默满 12s 的那一刻仍在对话，超过才结束。 */
      p->in_conversation = 0;
      ++p->conv_exits;
    }
  }

  return (p->present ? 1 : 0) | (p->in_conversation ? 2 : 0);
}
