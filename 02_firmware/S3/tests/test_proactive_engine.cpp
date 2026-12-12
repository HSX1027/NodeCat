/**
 * @file test_proactive_engine.cpp
 * @brief 主动行为引擎单元测试（**纯逻辑，无模型、无网络、无硬件**）。
 *
 * 这组用例守的是用户那句要求的**可判定部分**：
 *   "ai 必须要有主动互动的意识 … 因此需要设置一个**机械 trigger**
 *    （…必须**高频**）触发白日梦、自言自语或向用户发起聊天等。"
 *
 * 拆成三条可断言的性质：
 *   ① **机械**：触发只看设备量（计数/传感器/音频/时刻），不含任何语义判断；
 *   ② **高频**：候选**经常**产生 —— 用例直接数"喂了很多 tick，有多少次产生候选"；
 *   ③ **不扰民**：提案**很少** —— 同一批 tick 里提案远少于候选。
 *      ②与③必须**同时**成立，否则就是"要么不主动、要么烦死人"。
 */
#include <cstdio>
#include <cstring>
#include "proactive_engine.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static proactive_config_t C;
static proactive_state_t  S;
static proactive_input_t  IN;
static proactive_decision_t D;

static void reset_all(uint32_t now = 200000) {   /* 默认已过开机静默期 */
  C = proactive_config_default();
  proactive_reset(&S, now);
  memset(&IN, 0, sizeof(IN));
  IN.now_ms = now;
  IN.local_minute = 12 * 60;      /* 正午，不在静音时段 */
  IN.battery_pct = 80;
  IN.user_present = 1;
  IN.audio_baseline = 100;
}

static int ev(uint32_t now) { IN.now_ms = now; return proactive_evaluate(&S, &C, &IN, &D); }

int main() {
  printf("=== proactive_engine 单元测试 ===\n\n");

  /* ---- 1. 默认参数与静音时段 ---- */
  printf("[1] 参数与时段的机械判定\n");
  {
    reset_all();
    check(C.min_gap_ms == 180000u, "默认最小间隔 3 分钟");
    check(C.heartbeat_period_ms > 0, "心跳周期非零（高频源必须有）");
    check(C.reach_out_min_idle_ms > C.min_gap_ms,
          "找用户聊的门槛**高于**最小间隔（最重的动作门槛最高）");

    /* 跨午夜 22:00~07:00 */
    check(proactive_in_quiet_hours(&C, 22 * 60) == 1, "22:00 在静音时段内（含起点）");
    check(proactive_in_quiet_hours(&C, 23 * 60 + 59) == 1, "23:59 在内");
    check(proactive_in_quiet_hours(&C, 0) == 1, "00:00 在内（**跨午夜**）");
    check(proactive_in_quiet_hours(&C, 6 * 60 + 59) == 1, "06:59 在内");
    check(proactive_in_quiet_hours(&C, 7 * 60) == 0, "07:00 不在（不含终点）");
    check(proactive_in_quiet_hours(&C, 12 * 60) == 0, "12:00 不在");
    check(proactive_in_quiet_hours(&C, 21 * 60 + 59) == 0, "21:59 不在");
    /* 起止相同 = 不设静音 */
    C.quiet_start_min = 100; C.quiet_end_min = 100;
    check(proactive_in_quiet_hours(&C, 100) == 0, "起止相同 -> 等于不设静音时段");
    /* 不跨午夜的区间 */
    C.quiet_start_min = 60; C.quiet_end_min = 120;
    check(proactive_in_quiet_hours(&C, 90) == 1, "同日内区间：区间内");
    check(proactive_in_quiet_hours(&C, 30) == 0, "同日内区间：区间外");
    /* 越界分钟数被归一 */
    C.quiet_start_min = 22 * 60; C.quiet_end_min = 7 * 60;
    check(proactive_in_quiet_hours(&C, 1440 + 30) == 1, "分钟数越界被归一（1440+30 = 00:30）");
  }

  /* ---- 2. 开机静默期 ---- */
  printf("\n[2] 开机静默期（给开机动画/配网让路）\n");
  {
    reset_all(0);
    IN.now_ms = 0; IN.local_minute = 12 * 60; IN.user_present = 1;
    IN.audio_level = 99999;                    /* 故意给一个强触发 */
    check(ev(0) == 0, "开机瞬间不主动");
    check(strcmp(D.reason, "boot_grace") == 0, "原因 = boot_grace");
    IN.audio_level = 99999;
    check(ev(C.boot_grace_ms - 1) == 0, "静默期内仍不主动");
    IN.audio_level = 99999;
    check(ev(C.boot_grace_ms + 1) == 0,
          "静默期刚过，但**最小间隔**仍未到 -> 还是不主动（两道闸门叠加）");
  }

  /* ---- 3. 正在对话中绝不插话 ---- */
  printf("\n[3] 对话中不插话\n");
  {
    reset_all();
    S.last_fire_ms = 0;                       /* 让最小间隔不再是障碍 */
    IN.in_conversation = 1;
    IN.audio_level = 99999;
    check(ev(500000) == 0, "对话中不提案");
    check(strcmp(D.reason, "in_conversation") == 0, "原因 = in_conversation");
    check(D.trigger == PRO_TRIG_NONE, "连触发来源都不上报（整条被否）");
  }

  /* ---- 4. 各来源的高频触发都能成为候选 ---- */
  printf("\n[4] 触发来源\n");
  {
    /* 音频 */
    reset_all(); S.last_fire_ms = 0;
    IN.audio_level = IN.audio_baseline + C.audio_trigger_margin;
    check(ev(500000) == 1, "音频越过基线 -> 提案");
    check(D.trigger == PRO_TRIG_AUDIO, "来源 = audio");

    /* 传感器 */
    reset_all(); S.last_fire_ms = 0;
    IN.sensor_delta = C.sensor_trigger_delta;
    check(ev(500000) == 1, "传感器变化达阈值 -> 提案");
    check(D.trigger == PRO_TRIG_SENSOR_DELTA, "来源 = sensor_delta");

    /* 心跳（别的都没有时兜底） */
    reset_all(); S.last_fire_ms = 0;
    S.last_heartbeat_ms = 0;
    /* ⚠️ 时间必须取 max(心跳周期, 最小间隔) 之后：心跳周期(150s) **小于**
     *    最小间隔(180s)，若只在心跳到点时评估，它会被 min_gap 闸门压掉 ——
     *    那不是缺陷，是两道闸门叠加。第一版我正好踩了这个，报"心跳到点 -> 提案"失败。 */
    const uint32_t t_hb = (C.heartbeat_period_ms > C.min_gap_ms)
                        ? C.heartbeat_period_ms : C.min_gap_ms;
    check(ev(t_hb) == 1, "心跳到点 -> 提案");
    check(D.trigger == PRO_TRIG_HEARTBEAT, "来源 = heartbeat");

    /* 静置（注意：心跳优先级更高，所以要把心跳推到够远才测得到 idle） */
    reset_all(); S.last_fire_ms = 0;
    S.last_heartbeat_ms = 0;
    IN.idle_ms = C.reach_out_min_idle_ms;
    IN.now_ms = 500000;
    S.last_heartbeat_ms = 500000;      /* 本 tick 心跳不到点，隔离出 idle */
    check(proactive_evaluate(&S, &C, &IN, &D) == 1, "静置够久 -> 提案");
    check(D.trigger == PRO_TRIG_IDLE, "来源 = idle");

    /* 优先级：音频 > 传感器 > 心跳 > 静置 */
    reset_all(); S.last_fire_ms = 0; S.last_heartbeat_ms = 0;
    IN.audio_level = IN.audio_baseline + C.audio_trigger_margin;
    IN.sensor_delta = C.sensor_trigger_delta;
    IN.idle_ms = C.reach_out_min_idle_ms;
    check(ev(500000) == 1 && D.trigger == PRO_TRIG_AUDIO,
          "同时成立时取**最确凿**的来源（audio）");
  }

  /* ---- 5. 动作轻重按场合收敛 ---- */
  printf("\n[5] 动作的轻重\n");
  {
    /* 静置够久 + 在场 + 非静音 -> 找用户聊（最重） */
    reset_all(); S.last_fire_ms = 0;
    IN.idle_ms = C.reach_out_min_idle_ms;
    check(ev(500000) == 1 && D.action == PRO_ACT_REACH_OUT,
          "静置够久且在场 -> reach_out");

    /* 静音时段 -> 只允许白日梦 */
    reset_all(); S.last_fire_ms = 0;
    IN.local_minute = 23 * 60;
    IN.idle_ms = C.reach_out_min_idle_ms;
    check(ev(500000) == 1 && D.action == PRO_ACT_DAYDREAM,
          "静音时段 -> 降级为 daydream（不打扰）");

    /* 用户不在场 -> 只允许白日梦 */
    reset_all(); S.last_fire_ms = 0;
    IN.user_present = 0;
    IN.idle_ms = C.reach_out_min_idle_ms;
    check(ev(500000) == 1 && D.action == PRO_ACT_DAYDREAM,
          "用户不在场 -> 降级为 daydream");

    /* 低电量 -> 不出声 */
    reset_all(); S.last_fire_ms = 0;
    IN.battery_pct = 3;
    IN.idle_ms = C.reach_out_min_idle_ms;
    check(ev(500000) == 1 && D.action == PRO_ACT_DAYDREAM,
          "电量 <= 5% -> 降级为 daydream（省电，也没精神）");

    /* 充电中 + 本该 reach_out -> 降为 self_talk */
    reset_all(); S.last_fire_ms = 0;
    IN.charging = 1;
    IN.idle_ms = C.reach_out_min_idle_ms;
    check(ev(500000) == 1 && D.action == PRO_ACT_SELF_TALK,
          "充电中 -> reach_out 降为 self_talk（用户多半不在旁边）");
  }

  /* ---- 6. 🔴 核心性质：高频触发 **且** 低频提案（同时成立）----
   * 这是本模块存在的理由。只测其中一条都会漏掉真正的失败模式：
   *   · 只测"会触发"  -> 一个每 tick 都提案的实现也能过
   *   · 只测"不频繁"  -> 一个永不提案的实现也能过 */
  printf("\n[6] 高频触发 vs 低频提案（**必须同时成立**）\n");
  {
    reset_all(0);                       /* 从 0 开始，跨过静默期 */
    /* 模拟 1 小时的 tick：每 100ms 一次 = 36000 次评估 */
    const uint32_t TICK = 100;
    const uint32_t TOTAL = 3600u * 1000u;
    uint32_t candidates = 0;            /* 产生了候选的次数 */
    uint32_t proposals  = 0;
    uint32_t prev_suppressed = 0;

    for (uint32_t t = 0; t <= TOTAL; t += TICK) {
      IN.now_ms = t;
      IN.local_minute = 12 * 60;
      IN.user_present = 1;
      IN.idle_ms = 45u * 60u * 1000u;   /* 一直静置 */
      IN.battery_pct = 80;
      IN.audio_level = IN.audio_baseline;   /* 无音频事件 */
      IN.sensor_delta = 0;
      const int r = proactive_evaluate(&S, &C, &IN, &D);
      if (r) proposals++;
      /* 候选数 = 提案数 + 被闸门压掉的次数。
       * ⚠️ 必须把**提案当次**的抑制增量也计入，否则每次提案都会被漏算一次
       *    （提案时 suppressed_total 不变，但那次确实是一个候选）。
       *    第一版漏了这一步，数出 36001 而不是 36000。 */
      const uint32_t inc = D.suppressed_total - prev_suppressed;
      candidates += inc;
      prev_suppressed = D.suppressed_total;
      candidates += (r ? 1u : 0u);
    }

    printf("       [info] 1 小时内：评估 36000 次，候选 %u 次，提案 %u 次\n",
           (unsigned)candidates, (unsigned)proposals);

    check(proposals > 0, "**会主动**（提案数 > 0）");
    check(candidates > 100, "候选**高频**（1 小时 > 100 次）—— 机械触发确实在响");
    check(proposals < candidates / 10,
          "提案**远少于**候选（< 1/10）—— 高频没有变成骚扰");
    /* 3 分钟最小间隔 => 1 小时最多 20 次；配额 40 次/天 不构成额外限制 */
    check(proposals <= 20 + 1, "提案数被最小间隔压住（1 小时 <= 20 次左右）");
    check(S.fired_today == proposals, "fired_today 与实际提案次数一致");
  }

  /* ---- 6b. 🔴 心跳的**真实**作用域（我一开始说错了，用扰动才发现）----
   *
   * 我原本写"心跳是**兜底的高频源**"，并在 §6 里暗示高频靠它。
   * 但把那句心跳判断删掉之后，§6 的候选数**一个都没少** ——
   * 因为那个场景 idle 一直是 45 分钟，**静置源自己就够高频**。
   *
   * 所以心跳真正的作用域是：**用户没静置、又没有音频/传感器事件**的时候。
   * 换句话说它保证的是"**刚聊完、环境安静**时，pet 依然会时不时想点事"。
   * 下面这条用例把那个作用域**钉住** —— 它才是"删掉心跳就红"的地方。 */
  printf("\n[6b] 心跳的作用域：静置不足时仍保证高频\n");
  {
    reset_all(0);
    const uint32_t TICK = 100;
    const uint32_t TOTAL = 3600u * 1000u;
    uint32_t proposals = 0, candidates = 0, prev = 0;

    for (uint32_t t = 0; t <= TOTAL; t += TICK) {
      IN.now_ms = t;
      IN.local_minute = 12 * 60;
      IN.user_present = 1;
      IN.idle_ms = 60u * 1000u;      /* **只有 1 分钟** —— 远不到静置门槛 */
      IN.battery_pct = 80;
      IN.audio_level = IN.audio_baseline;   /* 无音频事件 */
      IN.sensor_delta = 0;
      const int r = proactive_evaluate(&S, &C, &IN, &D);
      if (r) proposals++;
      candidates += (D.suppressed_total - prev);
      prev = D.suppressed_total;
      candidates += (r ? 1u : 0u);
    }
    printf("       [info] 静置不足时：候选 %u 次，提案 %u 次\n",
           (unsigned)candidates, (unsigned)proposals);
    check(candidates > 10,
          "静置不足 + 无外部事件时，**心跳仍产生候选**（这才是心跳的作用）");
    check(proposals > 0, "并且确实会主动（不是只产生候选）");
  }

  /* ---- 7. 最小间隔与日配额 ---- */
  printf("\n[7] 最小间隔与日配额\n");
  {
    /* ⚠️ 基线必须**超过开机静默期**（默认 90s），否则每一步都被 boot_grace 压掉。
     *    第一版我用了 now=1000（1 秒），于是配额看起来"完全没生效" ——
     *    实际是静默期还没过。两道闸门叠加时，先看清是哪一道。 */
    const uint32_t BASE = 200000;      /* 仍在第 0 天内 */

    reset_all(BASE); S.last_fire_ms = BASE;
    IN.audio_level = 99999;
    check(ev(BASE + C.min_gap_ms) == 1, "第一次提案成功");
    const uint32_t t1 = BASE + C.min_gap_ms;
    IN.audio_level = 99999;
    check(ev(t1 + C.min_gap_ms - 1) == 0, "间隔差 1ms -> 不提案");
    check(strcmp(D.reason, "min_gap") == 0, "原因 = min_gap");
    IN.audio_level = 99999;
    check(ev(t1 + C.min_gap_ms) == 1, "间隔刚好到 -> 提案（>= 语义）");

    /* 日配额（全程留在第 0 天） */
    reset_all(BASE); S.last_fire_ms = BASE;
    C.min_gap_ms = 0;                   /* 去掉间隔，单独测配额 */
    C.daily_max = 3;
    uint32_t now = BASE;
    int fired = 0;
    for (int i = 0; i < 6; ++i) {
      IN.audio_level = 99999;
      IN.now_ms = now;
      if (proactive_evaluate(&S, &C, &IN, &D)) fired++;
      now += 1000;
    }
    check(fired == 3, "日配额 3 -> 只提案 3 次");
    check(S.fired_today == 3, "fired_today 停在配额上");

    /* 配额为 0 = 不限 */
    reset_all(BASE); S.last_fire_ms = BASE;
    C.min_gap_ms = 0; C.daily_max = 0;
    now = BASE; fired = 0;
    for (int i = 0; i < 10; ++i) {
      IN.audio_level = 99999; IN.now_ms = now;
      if (proactive_evaluate(&S, &C, &IN, &D)) fired++;
      now += 1000;
    }
    check(fired == 10, "daily_max = 0 -> 不限次数");
  }

  /* ---- 8. 用户互动会把下一次主动往后推 ---- */
  printf("\n[8] 互动顺延\n");
  {
    reset_all(); S.last_fire_ms = 0;
    IN.audio_level = 99999;
    check(ev(500000) == 1, "先提案一次");
    /* 用户马上理了它 */
    proactive_note_interaction(&S, 500000 + 1000);
    IN.audio_level = 99999;
    check(ev(500000 + 1000 + C.min_gap_ms - 1) == 0,
          "互动之后，间隔从**互动时刻**重新计时（不是从上次提案）");
    IN.audio_level = 99999;
    check(ev(500000 + 1000 + C.min_gap_ms) == 1, "从互动时刻起算满间隔 -> 才提案");
  }

  /* ---- 9. 稳健性与边界 ---- */
  printf("\n[9] 稳健性\n");
  {
    reset_all();
    check(proactive_evaluate(nullptr, &C, &IN, &D) == 0, "st=nullptr -> 0（不崩）");
    check(proactive_evaluate(&S, nullptr, &IN, &D) == 0, "cfg=nullptr -> 0（不崩）");
    check(proactive_evaluate(&S, &C, nullptr, &D) == 0, "in=nullptr -> 0（不崩）");
    check(proactive_evaluate(&S, &C, &IN, nullptr) == 0, "out=nullptr -> 0（不崩）");
    proactive_reset(nullptr, 0);
    proactive_note_interaction(nullptr, 0);

    /* 无任何事件时既不提案也不崩 */
    reset_all(); S.last_fire_ms = 0; S.last_heartbeat_ms = 1000000;
    IN.audio_level = IN.audio_baseline;
    IN.sensor_delta = 0;
    IN.idle_ms = 0;
    check(ev(1000000) == 0, "一片安静 -> 不提案");
    check(strcmp(D.reason, "no_candidate") == 0, "原因 = no_candidate");

    check(strcmp(proactive_action_name(PRO_ACT_DAYDREAM), "daydream") == 0, "名字 daydream");
    check(strcmp(proactive_action_name(PRO_ACT_SELF_TALK), "self_talk") == 0, "名字 self_talk");
    check(strcmp(proactive_action_name(PRO_ACT_REACH_OUT), "reach_out") == 0, "名字 reach_out");
    check(strcmp(proactive_trigger_name(PRO_TRIG_HEARTBEAT), "heartbeat") == 0, "名字 heartbeat");
    check(strcmp(proactive_trigger_name(PRO_TRIG_AUDIO), "audio") == 0, "名字 audio");

    /* 跨天清零
     * ⚠️ 基线同样要**超过开机静默期**：第一版我用 now=1000，
     *    于是"配额 1：第一次成功"根本没轮到配额闸门，是 boot_grace 否掉的。 */
    const uint32_t DAY1 = 100000;              /* 仍在第 0 天内，且已过静默期 */
    reset_all(DAY1); S.last_fire_ms = DAY1;
    C.min_gap_ms = 0; C.daily_max = 1;
    IN.now_ms = DAY1 + 1000; IN.audio_level = 99999;
    check(proactive_evaluate(&S, &C, &IN, &D) == 1, "配额 1：第一次成功");
    IN.now_ms = DAY1 + 2000; IN.audio_level = 99999;
    check(proactive_evaluate(&S, &C, &IN, &D) == 0, "配额用完 -> 不提案");
    IN.now_ms = 24u * 3600u * 1000u + 5000;   /* 次日 */
    IN.audio_level = 99999;
    check(proactive_evaluate(&S, &C, &IN, &D) == 1, "**跨天后配额重置**");
    check(S.fired_today == 1, "新的一天计数从 1 开始");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
