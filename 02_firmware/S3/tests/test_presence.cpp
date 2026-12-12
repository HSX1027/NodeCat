/**
 * @file test_presence.cpp
 * @brief `presence`：在场与对话状态机。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这组用例守的是两条**安全约束**（v0.8.42 里它们是常量，等于失效）
 * ══════════════════════════════════════════════════════════════════════════
 *   · `user_present` 恒 1 ⇒ "不在场时只允许白日梦（不打扰）"失效
 *     ⇒ 家里没人时它对着空气说话。
 *   · `in_conversation` 恒 0 ⇒ **"正在对话时绝不插话"**失效
 *     ⇒ 你正跟它说话，它突然自己发起一个新话题。
 *     这条更糟：`in_conversation` 是引擎里**最硬的否决**（闸门 0），
 *     常量 0 等于把那道闸门**拆掉了**。
 *
 * §3、§4 分别把这两条钉死；§7 做端到端 —— 把状态机的输出真的喂给
 * `proactive_runtime`，证明"对话中不提案"在**接线之后**依然成立。
 */
#include <cstdio>
#include <cstring>
#include <vector>
#include "presence.h"
#include "proactive_runtime.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static int g_sink_calls = 0;
static int sink_fn(proactive_action_t a, proactive_trigger_t t, void* u) {
  (void)a; (void)t; (void)u; ++g_sink_calls; return 1;
}

int main() {
  printf("=== presence 单元测试 ===\n\n");

  /* ---- 1. 初始化 ---- */
  printf("[1] 初始化\n");
  {
    presence_t p;
    presence_init(&p, 1000);
    check(p.present == 1, "**刚开机当作有人在场**（配网/看动画时人一定在）");
    check(p.in_conversation == 0, "但不在对话中");
    check(p.last_interaction_ms == 1000, "互动基准 = 传入时刻");
    check(p.present_hold_ms == 30000, "默认在场保持 30s");
    check(p.conv_grace_ms == 12000, "默认对话静默 12s");
    check(p.interactions == 0 && p.conv_enters == 0, "计数从 0 开始");

    presence_init(nullptr, 0);
    check(true, "init(nullptr) 不崩");
  }

  /* ---- 2. 在场会衰减 ---- */
  printf("\n[2] 在场衰减\n");
  {
    presence_t p;
    presence_init(&p, 0);
    presence_configure(&p, 10000, 1000, 12000);   /* 在场保持 10s */

    presence_note_interaction(&p, 1000);
    check(presence_tick(&p, 2000) == 1, "1s 后仍算在场");
    check(presence_tick(&p, 11000) == 1,
          "**10s 边界上仍算在场**（`< hold` 而不是 `<=`）");
    check(presence_tick(&p, 11001) == 0, "**超过 10s 就不在场了**");
    check(p.interactions == 1, "互动计数 1");
    /* 再互动一次 -> 重新算 */
    presence_note_interaction(&p, 20000);
    check(presence_tick(&p, 25000) == 1, "**再互动一次就重新在场**");
  }

  /* ---- 3. 🔴 触摸按住期间必须一直算在场 ---- */
  printf("\n[3] 触摸按住\n");
  {
    presence_t p;
    presence_init(&p, 0);
    presence_configure(&p, 5000, 1000, 12000);   /* 在场只保持 5s */

    presence_note_touch(&p, 0, 1);               /* 按下 */
    check(p.present == 1, "按下即在场");
    /* 按住 20s（远超 5s 的 hold）—— 期间必须一直算在场 */
    int stayed = 1;
    for (uint32_t t = 1000; t <= 20000; t += 1000) {
      presence_note_touch(&p, t, 1);
      if (presence_tick(&p, t) != 1) { stayed = 0; break; }
    }
    check(stayed, "**按住 20s 期间一直算在场**（否则手还在屏上却当成没人）");

    presence_note_touch(&p, 20000, 0);           /* 抬起 */
    check(p.present == 1, "抬起后仍算在场（抬起本身是一次互动）");
    check(presence_tick(&p, 30000) == 0, "抬起 10s 后（>hold 5s）算不在场");

    /* 重复按下不重复计数 */
    presence_t q;
    presence_init(&q, 0);
    const uint32_t before = q.interactions;
    presence_note_touch(&q, 100, 1);
    presence_note_touch(&q, 200, 1);
    presence_note_touch(&q, 300, 1);
    check(q.interactions == before + 1,
          "**按住期间重复上报不重复计互动**（只算一次按下）");
    presence_note_touch(&q, 400, 0);
    check(q.interactions == before + 2, "抬起再算一次");
    presence_note_touch(&q, 500, 0);
    check(q.interactions == before + 2, "**重复抬起也不再计数**");
  }

  /* ---- 4. 🔴 对话中绝不插话（这是最硬的一条） ---- */
  printf("\n[4] 对话状态\n");
  {
    presence_t p;
    presence_init(&p, 0);
    presence_configure(&p, 30000, 1000, 12000);   /* 对话静默 12s 结束 */

    check(p.in_conversation == 0, "初始不在对话");
    presence_note_user_spoke(&p, 1000);
    check(p.in_conversation == 1, "**用户说话 -> 进入对话**");
    check(p.conv_enters == 1, "进入计数 1");

    check((presence_tick(&p, 5000) & 2) != 0, "5s 无活动仍在对话");
    check((presence_tick(&p, 13000) & 2) != 0, "12s 边界上仍在对话");
    check((presence_tick(&p, 13001) & 2) == 0,
          "**超过静默期 -> 对话结束**（闸门 0 随之解除）");
    check(p.conv_exits == 1, "退出计数 1");

    /* 🔴 长对话不能因为"进入时刻 + grace"就到点闭嘴 */
    presence_t q;
    presence_init(&q, 0);
    presence_configure(&q, 30000, 1000, 12000);
    presence_note_user_spoke(&q, 1000);
    /* 每 10s 来一次活动（小于 grace 12s），持续 100s */
    for (uint32_t t = 11000; t <= 101000; t += 10000) {
      presence_note_assistant_replied(&q, t);
      if ((presence_tick(&q, t + 5000) & 2) == 0) break;
    }
    check((presence_tick(&q, 103000) & 2) != 0,
          "**长对话中途不会自动结束**（按最后一次活动算，不是进入时刻）");
    check(q.conv_enters == 1, "整个过程只进入一次");

    /* 🔴 让两个时钟**分叉**，否则"用错时钟"这个错误测不出来。
     *
     *    `last_activity_ms` 与 `last_interaction_ms` 平时是同步更新的
     *    （说话/回答/触摸都会刷后者），所以**只有在"回答之后又发生了
     *    一次不进入对话的互动"时两者才分叉**。
     *    我第一版没造这个分叉，于是"对话退出改用 last_interaction_ms"
     *    这个扰动**照样通过** —— 断言看起来在守，其实够不到。 */
    {
      presence_t w;
      presence_init(&w, 0);
      presence_configure(&w, 30000, 1000, 12000);   /* 对话静默 12s */
      presence_note_user_spoke(&w, 0);
      presence_note_assistant_replied(&w, 10000);   /* 活动基准 = 10000 */
      presence_note_interaction(&w, 11000);         /* **分叉**：互动 11000，但活动仍是 10000 */

      check(w.last_activity_ms == 10000, "活动基准停在 10000（被分叉）");
      check(w.last_interaction_ms == 11000, "互动基准走到 11000");
      /* 活动后 12s（t=22000）——**仍在对话**；若误用互动时刻则会提前结束。 */
      check((presence_tick(&w, 22000) & 2) != 0,
            "**边界上仍在对话**（按活动 10000 算：22000-10000=12000，未超过）");
      /* 超过活动 grace 之后才结束 */
      check((presence_tick(&w, 22001) & 2) == 0, "超过后结束");
      check(w.conv_exits == 1, "退出计数 1");
    }

    /* 明确结束 */
    presence_note_conversation_end(&q);
    check(q.in_conversation == 0, "明确结束生效");
    check(q.conv_exits == 1, "退出计数 1");
    presence_note_conversation_end(&q);
    check(q.conv_exits == 1, "**重复结束不重复计数**");
  }

  /* ---- 5. 它回答也算活动（并保证人还在） ---- */
  printf("\n[5] 助手回答\n");
  {
    presence_t p;
    presence_init(&p, 0);
    presence_configure(&p, 20000, 1000, 5000);
    presence_note_user_spoke(&p, 1000);
    presence_tick(&p, 4000);
    presence_note_assistant_replied(&p, 4000);
    check(p.last_activity_ms == 4000, "刷新活动时刻");
    check(p.present == 1, "**回答时把在场也刷新**（不然它答完就被当成没人）");
    check((presence_tick(&p, 8000) & 2) != 0, "5s 静默边界内仍在对话");
    check((presence_tick(&p, 9001) & 2) == 0, "超过 5s 结束");
    /* 没有先 user_spoke，直接回答也能进入对话 */
    presence_t q;
    presence_init(&q, 0);
    presence_note_assistant_replied(&q, 100);
    check(q.in_conversation == 1, "**直接回答也能进入对话**（幂等进入）");
    presence_note_assistant_replied(&q, 200);
    check(q.conv_enters == 1, "重复回答不重复计入");
  }

  /* ---- 6. 🔴 时间倒退不能下溢 ---- */
  printf("\n[6] 时间倒退\n");
  {
    presence_t p;
    presence_init(&p, 100000);
    presence_configure(&p, 10000, 1000, 12000);

    /* 直接跳到一个更小的 now（重启/时钟源变化） */
    const int st = presence_tick(&p, 5000);
    printf("       [info] now 从 100000 退到 5000 -> present=%d conv=%d\n",
           st & 1, (st >> 1) & 1);
    check((st & 1) == 1,
          "**时间倒退时保守当作在场**（而不是下溢成'静默了 49 天')");
    check(presence_idle_ms(&p, 5000) == 0,
          "**idle_ms 时间倒退时返回 0**（不下溢成巨大值）");

    /* 对话同样 */
    presence_note_user_spoke(&p, 300000);
    check((presence_tick(&p, 100) & 2) != 0,
          "**对话在时间倒退时不会误判为结束**");
  }

  /* ---- 7. idle_ms 就是"距上次互动" ---- */
  printf("\n[7] idle_ms\n");
  {
    presence_t p;
    presence_init(&p, 0);
    presence_note_interaction(&p, 5000);
    check(presence_idle_ms(&p, 5000) == 0, "同一时刻 -> 0");
    check(presence_idle_ms(&p, 15000) == 10000, "10s 后 -> 10000");
    check(presence_idle_ms(nullptr, 15000) == 0, "nullptr -> 0");
  }

  /* ---- 8. 参数覆盖 ---- */
  printf("\n[8] 参数覆盖\n");
  {
    presence_t p;
    presence_init(&p, 0);
    presence_configure(&p, 1234, 999, 5678);
    check(p.present_hold_ms == 1234, "在场保持被覆盖");
    check(p.conv_grace_ms == 5678, "对话静默被覆盖");
    presence_configure(&p, 0, 0, 0);        /* 0 = 不改 */
    check(p.present_hold_ms == 1234 && p.conv_grace_ms == 5678,
          "**传 0 表示不修改**（避免误把阈值清成 0）");
    presence_configure(nullptr, 1, 1, 1);
    check(true, "configure(nullptr) 不崩");
  }

  /* ---- 9. 🔴 端到端：状态机真的接管了那两个常量 ---- */
  printf("\n[9] 接进 proactive_runtime\n");
  {
    presence_t pres;
    presence_init(&pres, 0);
    presence_configure(&pres, 30000, 1000, 12000);

    proactive_runtime_t rt;
    proactive_runtime_init(&rt, 0);
    proactive_config_t c = proactive_config_default();
    c.min_gap_ms = 0;                /* 不让闸门干扰本组 */
    c.boot_grace_ms = 0;
    c.heartbeat_period_ms = 1000;    /* 心跳频繁，确保"有候选" */
    c.daily_max = 0;
    proactive_runtime_configure(&rt, &c);
    proactive_runtime_set_sink(&rt, sink_fn, nullptr);

    /* ① 对话中：绝不提案 */
    presence_note_user_spoke(&pres, 1000);
    g_sink_calls = 0;
    {
      const int st = presence_tick(&pres, 2000);
      proactive_runtime_input_t in;
      memset(&in, 0, sizeof(in));
      in.now_ms = 2000;
      in.local_minute = 720;
      in.battery_pct = 80;
      in.user_present = (uint8_t)(st & 1);
      in.in_conversation = (uint8_t)((st >> 1) & 1);
      in.baseline_ready = 1;
      proactive_decision_t out;
      check(proactive_runtime_tick(&rt, &in, &out) == 0,
            "**对话中 -> 不提案**（闸门 0 生效）");
      check(strcmp(out.reason, "in_conversation") == 0, "原因是 in_conversation");
      check(g_sink_calls == 0, "没有派发");
    }

    /* ② 对话结束 + 用户不在场：仍会提案，但只能是白日梦（不打扰） */
    {
      const int st = presence_tick(&pres, 60000);   /* 静默早已超 12s，且超 30s hold */
      printf("       [info] 60s 后 present=%d conv=%d\n", st & 1, (st >> 1) & 1);
      check((st & 1) == 0, "**用户不在场**（超 30s 保持期）");
      proactive_runtime_input_t in;
      memset(&in, 0, sizeof(in));
      in.now_ms = 60000;
      in.local_minute = 720;
      in.battery_pct = 80;
      in.user_present = (uint8_t)(st & 1);
      in.in_conversation = (uint8_t)((st >> 1) & 1);
      in.baseline_ready = 1;
      proactive_decision_t out;
      check(proactive_runtime_tick(&rt, &in, &out) == 1,
            "不在场时**仍会主动**（不当哑巴）");
      check(out.action == PRO_ACT_DAYDREAM,
            "**但动作是白日梦**（不在场就不打扰 —— 这正是 user_present 的作用）");
    }

    /* ③ 对照：在场时同样的候选会升级为自言自语/找用户聊 */
    {
      presence_note_interaction(&pres, 100000);
      const int st = presence_tick(&pres, 101000);
      check((st & 1) == 1, "刚互动过 -> 在场");
      proactive_runtime_input_t in;
      memset(&in, 0, sizeof(in));
      in.now_ms = 101000;
      in.local_minute = 720;
      in.battery_pct = 80;
      in.user_present = 1;
      in.in_conversation = 0;
      in.user_present = (uint8_t)(st & 1);
      in.baseline_ready = 1;
      proactive_decision_t out;
      check(proactive_runtime_tick(&rt, &in, &out) == 1, "在场时提案");
      printf("       [info] 在场时动作 = %s\n", proactive_action_name(out.action));
      check(out.action != PRO_ACT_DAYDREAM,
            "**在场时不再是白日梦**（升级为自言自语/找用户聊）");
    }
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
