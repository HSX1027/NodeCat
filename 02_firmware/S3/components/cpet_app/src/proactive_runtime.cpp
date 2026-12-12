/**
 * @file proactive_runtime.cpp
 * @brief 让 `proactive_engine` 真正跑起来。职责边界见头文件。
 */
#include "proactive_runtime.h"
#include <string.h>

void proactive_runtime_init(proactive_runtime_t* rt, uint32_t now_ms) {
  if (!rt) return;
  memset(rt, 0, sizeof(*rt));
  rt->cfg = proactive_config_default();
  proactive_reset(&rt->eng, now_ms);
}

void proactive_runtime_configure(proactive_runtime_t* rt, const proactive_config_t* cfg) {
  if (!rt || !cfg) return;
  rt->cfg = *cfg;      /* 只换参数，**不动** eng 的记账（last_fire/fired_today）——
                        * 否则在真机上调个参就把"今天已经主动过几次"清零了。 */
}

void proactive_runtime_set_sink(proactive_runtime_t* rt, proactive_sink_fn fn, void* user) {
  if (!rt) return;
  rt->sink = fn;
  rt->sink_user = user;
}

int proactive_runtime_tick(proactive_runtime_t* rt,
                           const proactive_runtime_input_t* in,
                           proactive_decision_t* out) {
  proactive_decision_t local;
  if (!out) out = &local;
  out->action = PRO_ACT_NONE;
  out->trigger = PRO_TRIG_NONE;
  out->reason = "bad_argument";
  out->suppressed_total = 0;
  if (!rt || !in) return 0;

  ++rt->ticks;

  proactive_input_t pin;
  memset(&pin, 0, sizeof(pin));
  pin.now_ms         = in->now_ms;
  pin.local_minute   = in->local_minute;
  pin.idle_ms        = in->idle_ms;
  pin.sensor_delta   = in->sensor_delta;
  pin.audio_level    = in->audio_level;
  pin.audio_baseline = in->audio_baseline;
  pin.battery_pct    = in->battery_pct;
  pin.charging       = in->charging ? 1 : 0;
  pin.user_present   = in->user_present ? 1 : 0;
  pin.in_conversation = in->in_conversation ? 1 : 0;

  /* 先让引擎评估（它自己会做 in_conversation / boot_grace / min_gap / 配额 四道闸门）。 */
  proactive_decision_t dec;
  const int fired = proactive_evaluate(&rt->eng, &rt->cfg, &pin, &dec);

  /* 🔴 额外的第五道闸门：**基线未可信时压掉"音频"这一条触发**。
   *    暖机期基线还在爬，`level - baseline` 会虚假地很大 ⇒ 刚开机就
   *    "听见动静"并主动说话，而那正是用户最容易被吓到的时刻。
   *    ⚠️ 只压音频：心跳/静置/传感器与基线无关，一并压掉会变成
   *       另一个 bug（"开机后一段时间完全没有主动性"）。 */
  if (fired && dec.trigger == PRO_TRIG_AUDIO && !in->baseline_ready) {
    ++rt->gated_baseline;
    /* ⚠️ 这里**已经把这次机会交还给引擎了**：引擎内部已经推进了
     *    `last_heartbeat_ms` 之类的状态（若 cand 是心跳）或计数。
     *    但音频候选本身不写 `last_fire_ms`（那只在成功路径上写），
     *    所以压掉它**不会**烧掉配额 —— 这是安全的。
     *    为了让"压掉"可观测，reason 换成明确的短标识。 */
    out->action = PRO_ACT_NONE;
    out->trigger = PRO_TRIG_AUDIO;
    out->reason = "baseline_not_ready";
    out->suppressed_total = dec.suppressed_total;
    return 0;
  }

  if (!fired) {
    *out = dec;
    return 0;
  }

  /* 到这里引擎已经记账（last_fire_ms / fired_today）。 */
  ++rt->proposals;

  int accepted = 1;
  if (rt->sink) {
    accepted = rt->sink(dec.action, dec.trigger, rt->sink_user) ? 1 : 0;
  }
  if (!accepted) ++rt->declined;

  /* ⚠️ 这里**不**再调 `proactive_note_interaction()`。
   *
   *    我原本写了它，注释还解释成"提案成功之后自动把'刚互动过'记上"。
   *    扰动测试证明**那一行是冗余的**：删掉它全部用例照样通过 ——
   *    因为 `proactive_evaluate()` 在成功路径上已经写过
   *    `st->last_fire_ms = in->now_ms`（见 proactive_engine.cpp 结尾），
   *    而 `proactive_note_interaction()` 做的也正是 `last_fire_ms = now_ms`
   *    （同一个 now_ms）。**同一个赋值写两遍，第二遍不改变任何东西。**
   *
   *    ⇒ 删掉。留着它除了让人以为"这里有额外作用"之外没有价值。
   *      （与 v0.8.39 那个"死的前缀检查"同一类：冗余不是错，
   *       但**以为它在守什么**是错的。）
   *
   *    真正需要 `proactive_note_interaction()` 的是**外部事件**
   *    （用户触摸/按键/说话）—— 那时 now_ms 与任何 fire 无关，
   *    由 `proactive_runtime_note_interaction()` 转发。 */

  *out = dec;
  return 1;
}

void proactive_runtime_note_interaction(proactive_runtime_t* rt, uint32_t now_ms) {
  if (!rt) return;
  proactive_note_interaction(&rt->eng, now_ms);
}
