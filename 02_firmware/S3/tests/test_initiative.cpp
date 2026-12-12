/**
 * @file test_initiative.cpp
 * @brief `initiative`：把一次提案变成一次具体的 AI 请求。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这组用例要守的三件事
 * ══════════════════════════════════════════════════════════════════════════
 * ① **三种动作都走 `chat`，不是 DSL** —— 白日梦/自言自语/找用户聊都是"说话"。
 *    走 DSL 会落一堆只有一句话的小程序，把"我的程序列表"变成噪声。
 *    §4 把这一点钉住（**这条是取舍，不是遗漏**，所以要断言而不是靠注释）。
 * ② **请求里必须带上"为什么"** —— 不说原因，模型只会给泛泛的话。
 *    §3 逐条断言每种触发来源都出现在文本里。
 * ③ **不把内部状态当指令** —— 心情/电量只是语气参考，
 *    与"不返回内部状态给 AI"那条约束一致。§5 断言它们出现但**不是命令形式**。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include "initiative.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static bool has(const char* hay, const char* needle) {
  return hay && needle && strstr(hay, needle) != nullptr;
}

int main() {
  printf("=== initiative 单元测试 ===\n\n");

  /* ---- 1. 时段名 ---- */
  printf("[1] 时段名\n");
  {
    check(strcmp(initiative_period_name(0), "深夜") == 0, "0:00 -> 深夜");
    check(strcmp(initiative_period_name(6 * 60), "清晨") == 0, "6:00 -> 清晨");
    check(strcmp(initiative_period_name(9 * 60), "上午") == 0, "9:00 -> 上午");
    check(strcmp(initiative_period_name(12 * 60), "中午") == 0, "12:00 -> 中午");
    check(strcmp(initiative_period_name(15 * 60), "下午") == 0, "15:00 -> 下午");
    check(strcmp(initiative_period_name(20 * 60), "晚上") == 0, "20:00 -> 晚上");
    check(strcmp(initiative_period_name(23 * 60), "深夜") == 0, "23:00 -> 深夜");
    /* 边界：5:00 起算清晨，22:00 起算深夜 */
    check(strcmp(initiative_period_name(5 * 60), "清晨") == 0, "5:00 边界 -> 清晨");
    check(strcmp(initiative_period_name(4 * 60 + 59), "深夜") == 0, "4:59 仍是深夜");
    check(strcmp(initiative_period_name(22 * 60), "深夜") == 0, "22:00 边界 -> 深夜");
    check(strcmp(initiative_period_name(21 * 60 + 59), "晚上") == 0, "21:59 仍是晚上");
    /* 越界不崩 */
    check(strcmp(initiative_period_name(1440), "某时") == 0, "1440 -> 某时（越界）");
    check(strcmp(initiative_period_name(99999), "某时") == 0, "极大值 -> 某时");
    /* 七个时段名互不重复（否则时段信息没有区分力） */
    const uint32_t probes[] = { 0, 6*60, 9*60, 12*60, 15*60, 20*60 };
    int dup = 0;
    for (size_t i = 0; i < sizeof(probes)/sizeof(probes[0]); ++i)
      for (size_t j = i + 1; j < sizeof(probes)/sizeof(probes[0]); ++j)
        if (strcmp(initiative_period_name(probes[i]),
                   initiative_period_name(probes[j])) == 0) ++dup;
    check(dup == 0, "各时段名互不重复");
  }

  /* ---- 2. 参数校验 ---- */
  printf("\n[2] 参数校验\n");
  {
    initiative_req_t r;
    check(initiative_build(PRO_ACT_SELF_TALK, PRO_TRIG_HEARTBEAT, nullptr, nullptr) == 0,
          "req=nullptr -> 0");
    check(initiative_build(PRO_ACT_NONE, PRO_TRIG_HEARTBEAT, nullptr, &r) == 0,
          "**action=NONE -> 拒绝**（没有提案时不该产生请求）");
    check(initiative_build((proactive_action_t)99, PRO_TRIG_HEARTBEAT, nullptr, &r) == 0,
          "未知动作 -> 拒绝");
    /* ctx 可空：只有动作与触发也要能构造 */
    check(initiative_build(PRO_ACT_SELF_TALK, PRO_TRIG_HEARTBEAT, nullptr, &r) == 1,
          "**ctx=nullptr 也能构造**（状态是可选装饰）");
    check(r.message[0] != 0, "并且文本非空");
  }

  /* ---- 3. 🔴 必须带上"为什么"（每种触发来源都要出现） ---- */
  printf("\n[3] 触发来源出现在文本里\n");
  {
    struct Case { proactive_trigger_t t; const char* frag; };
    const Case cases[] = {
      { PRO_TRIG_AUDIO,        "动静" },
      { PRO_TRIG_SENSOR_DELTA, "环境" },
      { PRO_TRIG_HEARTBEAT,    "习惯" },
      { PRO_TRIG_IDLE,         "安静" },
      { PRO_TRIG_CLOCK,        "时刻" },
      { PRO_TRIG_BOOT,         "醒来" },
      { PRO_TRIG_CHARGE,       "充电" },
    };
    initiative_req_t r;
    for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
      check(initiative_build(PRO_ACT_SELF_TALK, cases[i].t, nullptr, &r) == 1,
            "构造成功");
      char what[96];
      snprintf(what, sizeof(what), "**触发来源写进了文本**：%s",
               proactive_trigger_name(cases[i].t));
      check(has(r.message, cases[i].frag), what);
    }
    /* 未知触发来源也要能构造（只是少一句"为什么"），不能拒绝 */
    check(initiative_build(PRO_ACT_SELF_TALK, PRO_TRIG_NONE, nullptr, &r) == 1,
          "**未知/无触发来源仍能构造**（不因为缺一句就拒绝）");
    check(r.message[0] != 0, "文本仍非空");
  }

  /* ---- 4. 🔴 三种动作都走 chat，不申请程序 ---- */
  printf("\n[4] 动作与 system_type\n");
  {
    const proactive_action_t acts[] = { PRO_ACT_DAYDREAM, PRO_ACT_SELF_TALK, PRO_ACT_REACH_OUT };
    initiative_req_t r;
    for (size_t i = 0; i < sizeof(acts)/sizeof(acts[0]); ++i) {
      check(initiative_build(acts[i], PRO_TRIG_HEARTBEAT, nullptr, &r) == 1, "构造成功");
      char what[110];
      snprintf(what, sizeof(what), "**%s 走 chat（不是 DSL）**",
               proactive_action_name(acts[i]));
      check(strcmp(r.system_type, "chat") == 0, what);
      check(r.action == acts[i], "动作被记录在请求里");
    }
    /* 三种动作的文本**必须不同** —— 否则"走哪个动作"没有意义 */
    initiative_req_t a, b, c;
    initiative_build(PRO_ACT_DAYDREAM, PRO_TRIG_HEARTBEAT, nullptr, &a);
    initiative_build(PRO_ACT_SELF_TALK, PRO_TRIG_HEARTBEAT, nullptr, &b);
    initiative_build(PRO_ACT_REACH_OUT, PRO_TRIG_HEARTBEAT, nullptr, &c);
    check(strcmp(a.message, b.message) != 0, "白日梦与自言自语文本不同");
    check(strcmp(b.message, c.message) != 0, "自言自语与找用户聊文本不同");
    check(strcmp(a.message, c.message) != 0, "白日梦与找用户聊文本不同");
    check(has(c.message, "很久"), "找用户聊点明了【很久没理】这个前因");
    /* 收尾必须点明"不要写程序" —— 否则模型可能去生成一个程序 */
    check(has(a.message, "不要写程序"), "**明确要求不要写程序**");
    check(has(a.message, "不要问用户需要什么"), "也明确不要反问需求（那不是主动互动）");
  }

  /* ---- 5. 内部状态只作语气参考 ---- */
  printf("\n[5] 内部状态\n");
  {
    initiative_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.mood_name = "无聊";
    ctx.battery_pct = 80;
    ctx.charging = 0;
    ctx.local_minute = 15 * 60;

    initiative_req_t r;
    check(initiative_build(PRO_ACT_SELF_TALK, PRO_TRIG_IDLE, &ctx, &r) == 1, "构造成功");
    printf("       [info] 完整文本：%s\n", r.message);
    check(has(r.message, "无聊"), "**心情写进了文本**");
    check(has(r.message, "下午"), "时段写进了文本");
    check(has(r.message, "安静"), "触发来源也在");
    /* 心情是"参考"不是"指令"：不出现命令式措辞 */
    check(!has(r.message, "你必须"), "不是命令式");
    check(!has(r.message, "查询"), "不暗示它可以查询内部状态");

    /* 充电：说出来 */
    ctx.charging = 1;
    check(initiative_build(PRO_ACT_SELF_TALK, PRO_TRIG_IDLE, &ctx, &r) == 1, "充电时构造成功");
    check(has(r.message, "充电"), "充电状态写进了文本");

    /* 低电量：说出来（它自己"没精神"是有意义的语气信息） */
    ctx.charging = 0;
    ctx.battery_pct = 8;
    check(initiative_build(PRO_ACT_SELF_TALK, PRO_TRIG_IDLE, &ctx, &r) == 1, "低电量构造成功");
    check(has(r.message, "8%"), "低电量写进了文本");

    /* 电量正常且没充电：**不提**（避免无信息的话占字数） */
    ctx.battery_pct = 60;
    check(initiative_build(PRO_ACT_SELF_TALK, PRO_TRIG_IDLE, &ctx, &r) == 1, "正常电量构造成功");
    check(!has(r.message, "%"), "正常电量时**不提**电量");

    /* 心情为空：不提 */
    ctx.mood_name = nullptr;
    check(initiative_build(PRO_ACT_SELF_TALK, PRO_TRIG_IDLE, &ctx, &r) == 1, "无心情构造成功");
    check(!has(r.message, "心情"), "心情为空时**不提**心情");
    ctx.mood_name = "";
    check(initiative_build(PRO_ACT_SELF_TALK, PRO_TRIG_IDLE, &ctx, &r) == 1, "空心情串构造成功");
    check(!has(r.message, "心情"), "空串同样不提");

    /* 时段越界：不提"某时" */
    ctx.local_minute = 99999;
    check(initiative_build(PRO_ACT_SELF_TALK, PRO_TRIG_IDLE, &ctx, &r) == 1, "越界时段构造成功");
    check(!has(r.message, "某时"), "**越界时段不写成【某时】占字数**");
  }

  /* ---- 6. 缓冲边界：长输入不能溢出 ---- */
  printf("\n[6] 缓冲边界\n");
  {
    /* 极长的心情名：必须被截断而不是溢出 */
    std::string long_mood(600, 'x');
    initiative_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.mood_name = long_mood.c_str();
    ctx.battery_pct = 100;
    ctx.local_minute = 12 * 60;
    initiative_req_t r;
    check(initiative_build(PRO_ACT_REACH_OUT, PRO_TRIG_IDLE, &ctx, &r) == 1,
          "极长心情名仍构造成功（不崩）");
    check(strlen(r.message) < sizeof(r.message), "**长度没超过缓冲**（没有溢出）");
    check(r.message[sizeof(r.message) - 1] == 0, "**末尾有终止符**");
    printf("       [info] 截断后长度 = %u / %u\n",
           (unsigned)strlen(r.message), (unsigned)sizeof(r.message));
    check(has(r.message, "很久"), "前半段（动作原因）仍然完整");
  }

  /* ---- 7. 确定性：同样的输入得到同样的文本 ---- */
  printf("\n[7] 确定性\n");
  {
    initiative_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.mood_name = "平静";
    ctx.battery_pct = 50;
    ctx.local_minute = 9 * 60;
    initiative_req_t r1, r2;
    initiative_build(PRO_ACT_DAYDREAM, PRO_TRIG_AUDIO, &ctx, &r1);
    initiative_build(PRO_ACT_DAYDREAM, PRO_TRIG_AUDIO, &ctx, &r2);
    check(strcmp(r1.message, r2.message) == 0,
          "**同样输入 -> 同样文本**（可复现，随机性不该在这里）");
    check(r1.action == r2.action && r1.trigger == r2.trigger, "动作/触发也一致");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
