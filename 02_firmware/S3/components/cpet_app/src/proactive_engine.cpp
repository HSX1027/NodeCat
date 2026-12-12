/**
 * @file proactive_engine.cpp
 * @brief 机械触发器 → 仲裁 → 主动行为提案（纯逻辑实现）。设计立场见头文件。
 */
#include "proactive_engine.h"

proactive_config_t proactive_config_default(void) {
  proactive_config_t c;
  /* 触发侧要**灵敏**（这是"高频"的来源），
   * 仲裁侧要**克制**（这是"不烦人"的保证）。两者故意拉开距离。 */
  c.min_gap_ms              = 180u * 1000u;      /* 3 分钟：两次主动之间至少隔这么久 */
  c.daily_max               = 40u;               /* 一天最多 40 次主动 */
  c.reach_out_min_idle_ms   = 40u * 60u * 1000u; /* 静置 40 分钟才允许"找用户聊" */
  c.heartbeat_period_ms     = 150u * 1000u;      /* 心跳 150s 一次 */
  c.boot_grace_ms           = 90u * 1000u;       /* 开机 90s 内不主动（让开机动画/配网走完） */
  c.quiet_start_min         = 22u * 60u;         /* 22:00 */
  c.quiet_end_min           = 7u * 60u;          /* 07:00 */
  c.audio_trigger_margin    = 800;               /* 高出基线这么多才算"有动静" */
  c.sensor_trigger_delta    = 60;                /* 传感器变化阈值 */
  return c;
}

void proactive_reset(proactive_state_t* st, uint32_t now_ms) {
  if (!st) return;
  st->last_fire_ms      = now_ms;   /* 视作"刚刚才主动过"，避免一开机就连发 */
  st->fired_today       = 0;
  st->day_index         = 0;
  st->last_heartbeat_ms = now_ms;
  st->quiet_runs        = 0;
}

const char* proactive_trigger_name(proactive_trigger_t t) {
  switch (t) {
    case PRO_TRIG_NONE:         return "none";
    case PRO_TRIG_HEARTBEAT:    return "heartbeat";
    case PRO_TRIG_IDLE:         return "idle";
    case PRO_TRIG_SENSOR_DELTA: return "sensor_delta";
    case PRO_TRIG_AUDIO:        return "audio";
    case PRO_TRIG_CLOCK:        return "clock";
    case PRO_TRIG_BOOT:         return "boot";
    case PRO_TRIG_CHARGE:       return "charge";
    default:                    return "?";
  }
}

const char* proactive_action_name(proactive_action_t a) {
  switch (a) {
    case PRO_ACT_NONE:      return "none";
    case PRO_ACT_DAYDREAM:  return "daydream";
    case PRO_ACT_SELF_TALK: return "self_talk";
    case PRO_ACT_REACH_OUT: return "reach_out";
    default:                return "?";
  }
}

int proactive_in_quiet_hours(const proactive_config_t* cfg, uint32_t local_minute) {
  if (!cfg) return 0;
  const uint32_t m = local_minute % 1440u;
  const uint32_t s = cfg->quiet_start_min % 1440u;
  const uint32_t e = cfg->quiet_end_min % 1440u;
  if (s == e) return 0;                    /* 起止相同 = 不设静音时段 */
  if (s < e) return (m >= s && m < e);
  /* 跨越午夜：22:00~07:00 ⇒ m >= 22:00 或 m < 07:00 */
  return (m >= s || m < e);
}

/* ── 内部：挑出本次的候选触发 ────────────────────────────────────────────
 * 返回 PRO_TRIG_NONE 表示"这个 tick 连候选都没有"。
 * 注意这里有**优先级**：越"确凿"的来源越优先，因为它更有信息量。 */
static proactive_trigger_t pick_candidate(const proactive_config_t* cfg,
                                          const proactive_input_t* in,
                                          proactive_state_t* st) {
  /* ① 音频：最直接的外部信号 —— "那边有动静" */
  if (in->audio_level - in->audio_baseline >= cfg->audio_trigger_margin) {
    return PRO_TRIG_AUDIO;
  }
  /* ② 传感器跳变：环境变了 */
  if (in->sensor_delta >= cfg->sensor_trigger_delta) {
    return PRO_TRIG_SENSOR_DELTA;
  }
  /* ③ 心跳：**兜底的高频源**。别的都没有时，靠它保证"总会想点事"。
   *    用差值比较而不是取模，这样 now_ms 跳变（唤醒）也不会漏。 */
  if ((uint32_t)(in->now_ms - st->last_heartbeat_ms) >= cfg->heartbeat_period_ms) {
    return PRO_TRIG_HEARTBEAT;
  }
  /* ④ 静置：用户很久没理它 */
  if (in->idle_ms >= cfg->reach_out_min_idle_ms) {
    return PRO_TRIG_IDLE;
  }
  return PRO_TRIG_NONE;
}

int proactive_evaluate(proactive_state_t* st, const proactive_config_t* cfg,
                       const proactive_input_t* in, proactive_decision_t* out) {
  if (!st || !cfg || !in || !out) return 0;

  out->action  = PRO_ACT_NONE;
  out->trigger = PRO_TRIG_NONE;
  out->reason  = "no_candidate";

  /* 跨天：清零当日计数（用天数索引变化判断，不依赖 RTC 绝对日期） */
  const uint32_t day = in->now_ms / (24u * 3600u * 1000u);
  if (day != st->day_index) {
    st->day_index   = day;
    st->fired_today = 0;
  }

  const proactive_trigger_t cand = pick_candidate(cfg, in, st);
  if (cand == PRO_TRIG_NONE) {
    out->suppressed_total = st->quiet_runs;
    return 0;
  }
  if (cand == PRO_TRIG_HEARTBEAT) st->last_heartbeat_ms = in->now_ms;

  /* ── 仲裁闸门。顺序**故意**是"最硬的否决放最前"，便于日志一眼看出原因 ── */

  /* 闸门 0：正在对话中 —— 绝不主动插话（最硬的否决） */
  if (in->in_conversation) {
    st->quiet_runs++;
    out->suppressed_total = st->quiet_runs;
    out->reason = "in_conversation";
    return 0;
  }

  /* 闸门 1：开机静默期（给开机动画/配网让路） */
  if (in->now_ms < cfg->boot_grace_ms) {
    st->quiet_runs++;
    out->suppressed_total = st->quiet_runs;
    out->reason = "boot_grace";
    return 0;
  }

  /* 闸门 2：最小间隔 —— 这条是"不烦人"的主力 */
  if ((uint32_t)(in->now_ms - st->last_fire_ms) < cfg->min_gap_ms) {
    st->quiet_runs++;
    out->suppressed_total = st->quiet_runs;
    out->reason = "min_gap";
    return 0;
  }

  /* 闸门 3：当日配额 */
  if (cfg->daily_max != 0 && st->fired_today >= cfg->daily_max) {
    st->quiet_runs++;
    out->suppressed_total = st->quiet_runs;
    out->reason = "daily_max";
    return 0;
  }

  /* ── 到这里才决定**做哪一种**。动作的"轻重"按场合收敛： ──
   *   · 静音时段 或 用户不在场 ⇒ 只允许白日梦（不打扰）
   *   · 静置够久           ⇒ 才允许"找用户聊"（最重）
   *   · 其余               ⇒ 自言自语 */
  proactive_action_t act = PRO_ACT_SELF_TALK;
  if (proactive_in_quiet_hours(cfg, in->local_minute) || !in->user_present) {
    act = PRO_ACT_DAYDREAM;
  } else if (in->idle_ms >= cfg->reach_out_min_idle_ms) {
    act = PRO_ACT_REACH_OUT;
  }

  /* 电量过低时不主动出声（省电，且它自己没精神） */
  if (in->battery_pct <= 5 && act != PRO_ACT_DAYDREAM) {
    act = PRO_ACT_DAYDREAM;
  }
  /* 充电时"找用户聊"降级为自言自语：用户多半不在旁边盯着 */
  if (in->charging && act == PRO_ACT_REACH_OUT) {
    act = PRO_ACT_SELF_TALK;
  }

  st->last_fire_ms = in->now_ms;
  st->fired_today++;
  out->action  = act;
  out->trigger = cand;
  out->reason  = "ok";
  out->suppressed_total = st->quiet_runs;
  return 1;
}

void proactive_note_interaction(proactive_state_t* st, uint32_t now_ms) {
  /* 用户刚理过它 ⇒ **把下一次主动行为往后推**。
   *
   * ⚠️ 这里绝不能写成"记录互动时刻、然后判断是否够久" —— 那是**反的**：
   *    刚聊完恰恰是最不该马上又主动说话的时候。
   *    所以直接 `last_fire_ms = now_ms`，让最小间隔从**此刻**重新计时；
   *    效果是"每次用户互动都把下一次主动行为顺延 min_gap"。
   *
   * `idle_ms` 是**输入**（由调用方维护），不在本模块里累加 ——
   * 模块保持"没有自己的时钟"，才能在宿主机上逐条断言。 */
  if (!st) return;
  st->last_fire_ms = now_ms;
}
