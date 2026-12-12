/**
 * @file test_proactive_runtime.cpp
 * @brief `proactive_runtime`：让 `proactive_engine` **真正跑起来**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这组用例要证明的东西很具体
 * ══════════════════════════════════════════════════════════════════════════
 * `proactive_engine` 此前**设备侧零消费者** —— 实现完整、67 项用例全绿，
 * 而**"宠物会主动互动"从来没有运行过**。本文件第一次把它跑起来：
 * 喂真实形状的输入，断言**它真的会提案**，并断言派发到了回调。
 *
 * 光"不崩"是没用的断言 —— §4 专门证明**该提案的时候确实提案了**，
 * 而 §6 证明**不该提案的时候确实不提案**（否则"总在说话"比不主动更糟）。
 */
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include "proactive_runtime.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* ── 记录派发了什么的 sink ─────────────────────────────────────────────── */
static int g_sink_calls = 0;
static proactive_action_t g_last_action = PRO_ACT_NONE;
static proactive_trigger_t g_last_trigger = PRO_TRIG_NONE;
static int g_sink_accept = 1;
static int sink_fn(proactive_action_t a, proactive_trigger_t t, void* user) {
  (void)user;
  ++g_sink_calls;
  g_last_action = a;
  g_last_trigger = t;
  return g_sink_accept;
}

/* 造一份"正常在场、基线可信、电量充足"的输入基准 */
static proactive_runtime_input_t base_input(uint32_t now_ms) {
  proactive_runtime_input_t in;
  memset(&in, 0, sizeof(in));
  in.now_ms = now_ms;
  in.local_minute = 12 * 60;     /* 中午，非静音时段 */
  in.battery_pct = 80;
  in.user_present = 1;
  in.baseline_ready = 1;
  return in;
}

/* 把两个"防烦人"闸门调到测试尺度。
 * ⚠️ 默认 min_gap=180s / 心跳=150s：用默认值的话第一次心跳就占满整个
 *    min_gap 窗口，后面全程被压住，"没提案"就变成闸门在正常工作而不是
 *    控制器坏了 —— v0.8.41 的 T33 §9 已经实测确认过这一点。 */
static proactive_config_t test_cfg(void) {
  proactive_config_t c = proactive_config_default();
  c.min_gap_ms = 1000;
  c.boot_grace_ms = 0;
  c.heartbeat_period_ms = 2000;
  c.daily_max = 0;                  /* 本组用例不测配额 */
  return c;
}

int main() {
  printf("=== proactive_runtime 单元测试 ===\n\n");

  /* ---- 1. 初始化与参数 ---- */
  printf("[1] 初始化\n");
  {
    proactive_runtime_t rt;
    proactive_runtime_init(&rt, 0);
    check(rt.ticks == 0 && rt.proposals == 0, "计数从 0 开始");
    check(rt.sink == nullptr, "默认没有 sink（只评估不派发）");
    const proactive_config_t d = proactive_config_default();
    check(rt.cfg.min_gap_ms == d.min_gap_ms, "默认参数来自 proactive_config_default()");

    proactive_config_t tc = test_cfg();
    proactive_runtime_configure(&rt, &tc);
    check(rt.cfg.min_gap_ms == 1000, "configure 生效");
    /* 调参不能重置记账 */
    proactive_runtime_note_interaction(&rt, 5000);
    proactive_runtime_configure(&rt, &tc);
    check(rt.eng.last_fire_ms == 5000, "**调参不重置 last_fire_ms**");
  }

  /* ---- 2. 参数校验 ---- */
  printf("\n[2] 参数校验\n");
  {
    proactive_runtime_t rt;
    proactive_runtime_init(&rt, 0);
    proactive_runtime_input_t in = base_input(1000);
    proactive_decision_t out;

    check(proactive_runtime_tick(nullptr, &in, &out) == 0, "rt=nullptr -> 0");
    check(proactive_runtime_tick(&rt, nullptr, &out) == 0, "in=nullptr -> 0");
    check(strcmp(out.reason, "bad_argument") == 0, "给出原因");
    /* out 可空 */
    check(proactive_runtime_tick(&rt, nullptr, nullptr) == 0, "out=nullptr 不崩");
    proactive_runtime_init(nullptr, 0);
    proactive_runtime_configure(nullptr, nullptr);
    proactive_runtime_set_sink(nullptr, nullptr, nullptr);
    proactive_runtime_note_interaction(nullptr, 0);
    check(true, "空指针调用全部不崩");
  }

  /* ---- 3. 基线未可信 ⇒ **压掉音频触发**（只压这一条）---- */
  printf("\n[3] 基线未可信时压掉音频\n");
  {
    proactive_runtime_t rt;
    proactive_runtime_init(&rt, 0);
    proactive_config_t c = test_cfg();
    c.min_gap_ms = 0;                 /* 让 min_gap 不干扰本组 */
    c.heartbeat_period_ms = 3600000;  /* 心跳不抢跑，确保候选就是音频 */
    proactive_runtime_configure(&rt, &c);
    proactive_runtime_set_sink(&rt, sink_fn, nullptr);
    g_sink_calls = 0;

    proactive_runtime_input_t in = base_input(10000);
    in.audio_level = 5000;
    in.audio_baseline = 100;
    c.audio_trigger_margin = 800;
    proactive_runtime_configure(&rt, &c);

    /* ① 基线未可信：音频条件成立，但必须被压掉 */
    in.baseline_ready = 0;
    proactive_decision_t out;
    check(proactive_runtime_tick(&rt, &in, &out) == 0, "**基线未可信 -> 不提案**");
    check(out.trigger == PRO_TRIG_AUDIO, "触发来源仍报 AUDIO（可观测）");
    check(strcmp(out.reason, "baseline_not_ready") == 0, "原因是 baseline_not_ready");
    check(g_sink_calls == 0, "**没派发到回调**");
    check(rt.gated_baseline == 1, "计数 gated_baseline = 1");

    /* ② 基线可信之后：同一条输入应当提案 */
    in.baseline_ready = 1;
    in.now_ms = 11000;
    check(proactive_runtime_tick(&rt, &in, &out) == 1, "**基线可信后 -> 提案**");
    check(out.trigger == PRO_TRIG_AUDIO, "来源 = 音频");
    check(g_sink_calls == 1, "派发到回调一次");
    check(rt.proposals == 1, "proposals = 1");

    /* ③ 关键：压掉音频**不能**连带压掉心跳/静置
     *    （否则会变成"开机后一段时间完全没有主动性"）。 */
    proactive_runtime_t rt2;
    proactive_runtime_init(&rt2, 0);
    c.heartbeat_period_ms = 1000;
    c.min_gap_ms = 0;
    proactive_runtime_configure(&rt2, &c);
    proactive_runtime_set_sink(&rt2, sink_fn, nullptr);
    g_sink_calls = 0;
    proactive_runtime_input_t in2 = base_input(5000);
    in2.baseline_ready = 0;          /* 基线不可信 */
    in2.audio_level = 0; in2.audio_baseline = 0;   /* 没有音频动静 */
    check(proactive_runtime_tick(&rt2, &in2, &out) == 1,
          "**基线不可信时心跳仍能提案**（只压音频那一条）");
    check(out.trigger == PRO_TRIG_HEARTBEAT, "来源 = 心跳");
    check(g_sink_calls == 1, "且真的派发了");
  }

  /* ---- 4. 🔴 该提案的时候确实提案（这是"跑起来了"的正面证据）---- */
  printf("\n[4] 真的会提案\n");
  {
    proactive_runtime_t rt;
    proactive_runtime_init(&rt, 0);
    proactive_config_t c = test_cfg();
    proactive_runtime_configure(&rt, &c);
    proactive_runtime_set_sink(&rt, sink_fn, nullptr);

    /* 逐秒跑 20 秒，全程"在场、可信、有音频动静" */
    int fired = 0;
    std::vector<std::string> triggers;
    for (int i = 0; i < 20; ++i) {
      proactive_runtime_input_t in = base_input((uint32_t)(5000 + i * 1000));
      in.audio_level = 4000;
      in.audio_baseline = 500;
      in.idle_ms = 60000;
      proactive_decision_t out;
      g_sink_calls = 0;
      if (proactive_runtime_tick(&rt, &in, &out)) {
        ++fired;
        triggers.push_back(proactive_trigger_name(out.trigger));
      }
    }
    printf("       [info] 20 秒内提案 %d 次；触发来源样例：%s\n",
           fired, triggers.empty() ? "(无)" : triggers[0].c_str());
    check(fired > 0, "**20 秒内确实提出了主动行为**（此前设备侧从未运行过）");
    check(rt.ticks == 20, "tick 计数 = 20");
    check(rt.proposals == (uint32_t)fired, "proposals 与观察到的次数一致");
    check((int)rt.declined == 0, "回调没有拒收");

    /* 记录的动作必须是三个之一，不能是 NONE */
    check(g_last_action != PRO_ACT_NONE, "回调收到的动作不是 NONE");
  }

  /* ---- 5. 派发失败也要记账（不让"做不了"烧光配额）---- */
  printf("\n[5] 回调拒收\n");
  {
    proactive_runtime_t rt;
    proactive_runtime_init(&rt, 0);
    proactive_config_t c = test_cfg();
    proactive_runtime_configure(&rt, &c);
    proactive_runtime_set_sink(&rt, sink_fn, nullptr);
    g_sink_accept = 0;              /* 回调总是拒收 */
    g_sink_calls = 0;

    proactive_runtime_input_t in = base_input(5000);
    in.audio_level = 4000; in.audio_baseline = 500;
    proactive_decision_t out;
    check(proactive_runtime_tick(&rt, &in, &out) == 1,
          "**回调拒收时 tick 仍返回 1**（引擎已记账，这次机会已用掉）");
    check(g_sink_calls == 1, "回调被调用过");
    check(rt.declined == 1, "declined = 1");
    check(rt.eng.last_fire_ms == 5000,
          "**并且记账了**（否则每个周期都会重试同一件做不成的事，把配额烧光）");
    g_sink_accept = 1;
  }

  /* ---- 6. 🔴 不该提案的时候确实不提案 ---- */
  printf("\n[6] 不该提案时不提案\n");
  {
    proactive_runtime_t rt;
    proactive_runtime_init(&rt, 0);
    proactive_config_t c = test_cfg();
    proactive_runtime_configure(&rt, &c);
    proactive_runtime_set_sink(&rt, sink_fn, nullptr);

    /* 6a: 正在对话中 —— **绝不**插话 */
    {
      proactive_runtime_input_t in = base_input(20000);
      in.audio_level = 9000; in.audio_baseline = 100;
      in.idle_ms = 60000;
      in.in_conversation = 1;
      proactive_decision_t out;
      g_sink_calls = 0;
      check(proactive_runtime_tick(&rt, &in, &out) == 0, "**对话中 -> 不提案**");
      check(strcmp(out.reason, "in_conversation") == 0, "原因是 in_conversation");
      check(g_sink_calls == 0, "没有派发");
    }

    /* 6b: 静音时段 + 用户不在场 -> 只允许白日梦（不打扰），
     *     但仍然是"提案"，所以这里验的是"动作被降级"而不是"不提案"。 */
    {
      proactive_runtime_t rt3;
      proactive_runtime_init(&rt3, 0);
      proactive_config_t c3 = test_cfg();
      c3.quiet_start_min = 0; c3.quiet_end_min = 1439;   /* 全天静音 */
      proactive_runtime_configure(&rt3, &c3);
      proactive_runtime_set_sink(&rt3, sink_fn, nullptr);
      proactive_runtime_input_t in = base_input(30000);
      in.audio_level = 9000; in.audio_baseline = 100;
      in.user_present = 0;
      proactive_decision_t out;
      g_last_action = PRO_ACT_NONE;
      check(proactive_runtime_tick(&rt3, &in, &out) == 1, "静音时段仍会提案");
      check(g_last_action == PRO_ACT_DAYDREAM,
            "**但动作降级为白日梦**（静音/不在场时不打扰用户）");
    }

    /* 6c: 最小间隔之内不重复提案 */
    {
      proactive_runtime_t rt4;
      proactive_runtime_init(&rt4, 0);
      proactive_config_t c4 = test_cfg();
      c4.min_gap_ms = 10000;
      c4.heartbeat_period_ms = 100;
      proactive_runtime_configure(&rt4, &c4);
      proactive_runtime_set_sink(&rt4, sink_fn, nullptr);

      proactive_runtime_input_t in = base_input(100000);
      proactive_decision_t out;
      check(proactive_runtime_tick(&rt4, &in, &out) == 1, "第一次提案");
      in.now_ms = 105000;            /* 5 秒后，小于 min_gap */
      check(proactive_runtime_tick(&rt4, &in, &out) == 0, "**间隔不足 -> 不提案**");
      check(strcmp(out.reason, "min_gap") == 0, "原因是 min_gap");
      in.now_ms = 120000;            /* 20 秒后，超过 min_gap */
      check(proactive_runtime_tick(&rt4, &in, &out) == 1, "**间隔够了 -> 又能提案**");
    }
  }

  /* ---- 7. 心跳是"兜底的高频源"（用户要的高频触发保证）---- */
  printf("\n[7] 心跳兜底\n");
  {
    proactive_runtime_t rt;
    proactive_runtime_init(&rt, 0);
    proactive_config_t c = test_cfg();
    c.min_gap_ms = 1000;
    c.heartbeat_period_ms = 2000;
    c.reach_out_min_idle_ms = 999999;   /* 排除静置 */
    proactive_runtime_configure(&rt, &c);
    proactive_runtime_set_sink(&rt, sink_fn, nullptr);

    /* 完全没有外部信号：只有时间在走 */
    int fired = 0;
    for (int i = 1; i <= 20; ++i) {
      proactive_runtime_input_t in = base_input((uint32_t)(10000 + i * 1000));
      in.audio_level = 0; in.audio_baseline = 0;
      in.sensor_delta = 0;
      in.user_present = 1;
      proactive_decision_t out;
      if (proactive_runtime_tick(&rt, &in, &out)) {
        ++fired;
        check(out.trigger == PRO_TRIG_HEARTBEAT || out.trigger == PRO_TRIG_AUDIO,
              "兜底触发来源是心跳");
      }
    }
    printf("       [info] 无任何外部信号时，20 秒内仍提案 %d 次\n", fired);
    check(fired > 0,
          "**没有任何外部信号时仍会主动**（这是用户要的【必须有主动互动意识】）");
  }

  /* ---- 8. 没有 sink 时只评估不派发 ---- */
  printf("\n[8] 无回调\n");
  {
    proactive_runtime_t rt;
    proactive_runtime_init(&rt, 0);
    proactive_config_t c = test_cfg();
    proactive_runtime_configure(&rt, &c);
    /* 不装 sink */
    proactive_runtime_input_t in = base_input(5000);
    in.audio_level = 4000; in.audio_baseline = 500;
    proactive_decision_t out;
    check(proactive_runtime_tick(&rt, &in, &out) == 1,
          "没有 sink 也返回 1（评估发生了）");
    check(rt.proposals == 1, "proposals 记账");
    check(rt.declined == 0, "没有 sink 不算拒收");
  }

  /* ---- 9. 与 audio_pcm/audio_level 的真实链接（采集→电平→主动性）---- */
  printf("\n[9] 采集 → 电平 → 主动性（控制器视角）\n");
  {
    proactive_runtime_t rt;
    proactive_runtime_init(&rt, 0);
    proactive_config_t c = test_cfg();
    c.min_gap_ms = 500;
    c.heartbeat_period_ms = 3600000;   /* 只留音频这条来源 */
    c.boot_grace_ms = 0;
    c.audio_trigger_margin = 800;
    proactive_runtime_configure(&rt, &c);
    proactive_runtime_set_sink(&rt, sink_fn, nullptr);

    int fired_loud = 0;
    for (int i = 0; i < 12; ++i) {
      proactive_runtime_input_t in = base_input((uint32_t)(300000 + i * 1000));
      /* 模拟 audio_level 的输出：安静时相等，响亮时高出一截 */
      const bool loud = (i % 2 == 1);
      in.audio_level    = loud ? (int32_t)(3000 + i * 100) : 500;
      in.audio_baseline = 500;
      proactive_decision_t out;
      if (proactive_runtime_tick(&rt, &in, &out) && out.trigger == PRO_TRIG_AUDIO) {
        ++fired_loud;
      }
    }
    printf("       [info] 交替响/静 12 秒，音频触发 %d 次\n", fired_loud);
    check(fired_loud > 0, "**音频条件真的驱动了主动性**");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
