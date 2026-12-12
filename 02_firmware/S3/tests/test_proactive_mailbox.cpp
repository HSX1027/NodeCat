/**
 * @file test_proactive_mailbox.cpp
 * @brief `proactive_mailbox`：单槽投递箱。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这组用例守的是"过期的主动搭话比不说话更糟"这一条判断
 * ══════════════════════════════════════════════════════════════════════════
 * 主动请求**有保鲜期**：把"我听见周围有动静"这条请求排 30 秒才处理，
 * 说出来时情境早就过去了，用户会觉得它莫名其妙、甚至有点吓人。
 *
 * 所以设计成**覆盖式单槽**，让"堆积"在结构上不可能发生，
 * 并让"丢了多少条"变成**可观测**的计数，而不是静默丢弃。
 *
 * ⚠️ 这段逻辑在真机上**极难观察**（投递与取走在两个任务里，
 * 出问题表现为"偶尔不说话"或"偶尔说过期的话"），所以值得在宿主机上钉死。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include "proactive_mailbox.h"
#include "initiative.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static initiative_req_t mkreq(proactive_action_t a, const char* tag) {
  initiative_req_t r;
  memset(&r, 0, sizeof(r));
  r.system_type = "chat";
  r.action = a;
  r.trigger = PRO_TRIG_HEARTBEAT;
  snprintf(r.message, sizeof(r.message), "%s", tag ? tag : "");
  return r;
}

int main() {
  printf("=== proactive_mailbox 单元测试 ===\n\n");

  /* ---- 1. 初始化 ---- */
  printf("[1] 初始化\n");
  {
    proactive_mailbox_t mb;
    proactive_mailbox_init(&mb);
    check(!proactive_mailbox_has(&mb), "初始化后槽是空的");
    check(mb.posted == 0 && mb.taken == 0, "计数从 0 开始");
    /* 🔴 默认 TTL 必须是**非零**值。
     *    若靠 memset 得到 0，每一条请求会在投递的同一毫秒就过期，
     *    表现为"主动性彻底不说话"，而代码里看不出哪里错。 */
    check(mb.ttl_ms != 0, "**默认 TTL 非零**");
    check(mb.ttl_ms == PROACTIVE_MAILBOX_TTL_MS_DEFAULT, "默认 TTL = 8000ms");

    proactive_mailbox_init(nullptr);
    check(true, "init(nullptr) 不崩");
  }

  /* ---- 2. 基本投递与取走 ---- */
  printf("\n[2] 投递与取走\n");
  {
    proactive_mailbox_t mb;
    proactive_mailbox_init(&mb);
    initiative_req_t r = mkreq(PRO_ACT_SELF_TALK, "hello");

    check(proactive_mailbox_post(&mb, &r, 1000) == 1, "**投进空槽 -> 1**");
    check(proactive_mailbox_has(&mb), "槽里有东西");
    check(mb.posted == 1 && mb.superseded == 0, "posted=1, superseded=0");

    initiative_req_t got;
    uint32_t t0 = 0;
    check(proactive_mailbox_take(&mb, &got, 2000, &t0) == 1, "保鲜期内取到 -> 1");
    check(strcmp(got.message, "hello") == 0, "内容正确");
    check(got.action == PRO_ACT_SELF_TALK, "动作正确");
    check(t0 == 1000, "**取回了投递时刻**（用于日志【等了多久】）");
    check(!proactive_mailbox_has(&mb), "取走后槽空");
    check(mb.taken == 1, "taken=1");

    /* 空槽取走 */
    check(proactive_mailbox_take(&mb, &got, 3000, &t0) == 0, "空槽 -> 0");
    check(mb.taken == 1, "**空槽不增加 taken**");
    check(mb.stale_dropped == 0, "也不算过期丢弃");
  }

  /* ---- 3. 🔴 覆盖语义（不是队列） ---- */
  printf("\n[3] 覆盖而不是堆积\n");
  {
    proactive_mailbox_t mb;
    proactive_mailbox_init(&mb);

    initiative_req_t first = mkreq(PRO_ACT_DAYDREAM, "first");
    check(proactive_mailbox_post(&mb, &first, 1000) == 1, "第一条放进空槽");
    initiative_req_t old = mkreq(PRO_ACT_DAYDREAM, "second");
    check(proactive_mailbox_post(&mb, &old, 1100) == 2,
          "**第二条覆盖 -> 返回 2**");
    check(mb.superseded == 1, "**旧的那条记为 superseded**（丢了多少是可观测的）");
    check(mb.posted == 2, "posted=2");

    initiative_req_t got;
    check(proactive_mailbox_take(&mb, &got, 1200, nullptr) == 1, "取到的是新的那条");
    check(strcmp(got.message, "second") == 0, "**内容是新请求，不是旧的**");

    /* 连续覆盖很多次：只留最后一条，且计数如实 */
    for (int i = 0; i < 5; ++i) {
      initiative_req_t r = mkreq(PRO_ACT_REACH_OUT, "burst");
      proactive_mailbox_post(&mb, &r, (uint32_t)(2000 + i * 10));
    }
    /* ⚠️ 我第一版写的是 6，**算错了**：5 次连续投递里，**第一次进的是空槽**
     *    （上一步已经取走），所以只发生 **4** 次覆盖 ⇒ 累计 1 + 4 = 5。
     *    边界算错的是断言，不是实现。 */
    check(mb.superseded == 5, "**4 次覆盖全部计数**（累计 5：先前 1 次 + 本次 4 次）");
    check(proactive_mailbox_take(&mb, &got, 2100, nullptr) == 1, "仍能取到最后一条");
    check(!proactive_mailbox_has(&mb), "取走后清空");
  }

  /* ---- 4. 🔴 过期即丢（这是本模块存在的理由） ---- */
  printf("\n[4] 保鲜期\n");
  {
    proactive_mailbox_t mb;
    proactive_mailbox_init(&mb);
    initiative_req_t r = mkreq(PRO_ACT_SELF_TALK, "stale");

    proactive_mailbox_post(&mb, &r, 1000);
    /* 边界：恰好等于 TTL 时**仍可取**（与 presence 的含端一致） */
    initiative_req_t got;
    check(proactive_mailbox_take(&mb, &got, 1000 + PROACTIVE_MAILBOX_TTL_MS_DEFAULT,
                                 nullptr) == 1,
          "**恰好等于 TTL -> 仍可取**（含端）");

    proactive_mailbox_post(&mb, &r, 1000);
    check(proactive_mailbox_take(&mb, &got, 1000 + PROACTIVE_MAILBOX_TTL_MS_DEFAULT + 1,
                                 nullptr) == 0,
          "**超过 TTL 1ms -> 丢弃**");
    check(mb.stale_dropped == 1, "**过期丢弃被计数**（不是静默丢掉）");
    check(!proactive_mailbox_has(&mb), "丢弃后槽空");
    check(mb.taken == 1, "过期丢弃**不算取走**");

    /* 自定义 TTL */
    proactive_mailbox_set_ttl(&mb, 100);
    proactive_mailbox_post(&mb, &r, 5000);
    check(proactive_mailbox_take(&mb, &got, 5099, nullptr) == 1, "自定义 TTL 内可取");
    proactive_mailbox_post(&mb, &r, 5000);
    check(proactive_mailbox_take(&mb, &got, 5101, nullptr) == 0, "超过自定义 TTL 丢弃");
    /* 传 0 恢复默认，而不是把 TTL 设成 0（那会让一切都过期） */
    proactive_mailbox_set_ttl(&mb, 0);
    check(mb.ttl_ms == PROACTIVE_MAILBOX_TTL_MS_DEFAULT,
          "**set_ttl(0) 恢复默认，而不是设成 0**（否则一切都过期）");
    proactive_mailbox_set_ttl(nullptr, 100);
    check(true, "set_ttl(nullptr) 不崩");
  }

  /* ---- 5. 🔴 时间倒退 ---- */
  printf("\n[5] 时间倒退\n");
  {
    proactive_mailbox_t mb;
    proactive_mailbox_init(&mb);
    initiative_req_t r = mkreq(PRO_ACT_SELF_TALK, "t");
    proactive_mailbox_post(&mb, &r, 100000);
    initiative_req_t got;
    /* now 比投递时刻小：不能负着算，也不能当"刚投递"就放行。
     * 保守丢掉 —— "说不合时宜的话"比"不说"更糟。 */
    check(proactive_mailbox_take(&mb, &got, 5000, nullptr) == 0,
          "**时间倒退 -> 丢弃**（保守：宁可不说话）");
    check(mb.stale_dropped == 1, "并计入过期丢弃");
    check(!proactive_mailbox_has(&mb), "槽已清空");
  }

  /* ---- 6. 参数校验 ---- */
  printf("\n[6] 参数校验\n");
  {
    proactive_mailbox_t mb;
    proactive_mailbox_init(&mb);
    initiative_req_t r = mkreq(PRO_ACT_SELF_TALK, "x");
    check(proactive_mailbox_post(nullptr, &r, 0) == 0, "mb=nullptr -> 0");
    check(proactive_mailbox_post(&mb, nullptr, 0) == 0, "req=nullptr -> 0");
    check(!proactive_mailbox_has(&mb), "非法投递没有留下东西");
    check(!proactive_mailbox_has(nullptr), "has(nullptr) -> 0");
    check(proactive_mailbox_take(nullptr, &r, 0, nullptr) == 0, "take(nullptr) -> 0");
    /* out 可空（只消费不取内容） */
    proactive_mailbox_post(&mb, &r, 100);
    check(proactive_mailbox_take(&mb, nullptr, 200, nullptr) == 1,
          "**out=nullptr 也能消费**（只丢弃/推进）");
    check(!proactive_mailbox_has(&mb), "已被消费");
  }

  /* ---- 7. 与 initiative 的真实衔接 ---- */
  printf("\n[7] 接进 initiative 的产出\n");
  {
    proactive_mailbox_t mb;
    proactive_mailbox_init(&mb);
    initiative_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.mood_name = "无聊";
    ctx.battery_pct = 70;
    ctx.local_minute = 15 * 60;

    initiative_req_t req;
    check(initiative_build(PRO_ACT_REACH_OUT, PRO_TRIG_IDLE, &ctx, &req) == 1,
          "构造一条真实请求");
    check(strcmp(req.system_type, "chat") == 0, "system_type = chat");
    check(proactive_mailbox_post(&mb, &req, 1000) == 1, "投递成功");

    initiative_req_t got;
    check(proactive_mailbox_take(&mb, &got, 1500, nullptr) == 1, "取到");
    check(strcmp(got.system_type, "chat") == 0,
          "**经过投递箱之后 system_type 没丢**（结构体整体拷贝）");
    check(strcmp(got.message, req.message) == 0, "文本完整");
    check(got.action == PRO_ACT_REACH_OUT && got.trigger == PRO_TRIG_IDLE,
          "**动作与触发来源都保留**（独立任务才知道该说什么）");
  }


  /* ---- v0.8.77：反向槽（任务 -> 主循环的显示请求）----
   *
   * 为什么需要它：v0.8.76 让主动性任务直接调 `ui_engine.set_face()/set_text()`，
   * 而 `ui_engine.tick()` 在主循环里读同一批字段算脏区 ——
   * `UICore` 没有任何并发保护 ⇒ 两个任务无同步读写同一对象。
   * 真机上表现为"偶尔一次撕裂的脸/正文"，且**无法复现**。
   *
   * 下面钉住反向槽的四条性质。 */
  printf("\n[reverse slot]\n");
  {
    proactive_mailbox_t rmb;
    proactive_mailbox_init(&rmb);

    /* ① 初值为空 */
    proactive_display_t d;
    check(proactive_mailbox_take_display(&rmb, &d) == 0,
          "**初始为空**（主循环第一次取应当什么都没拿到）");

    /* ② 投递 -> 取到，内容与表情都对 */
    check(proactive_mailbox_post_display(&rmb, 3, "今天外面好热闹！") == 1, "投递成功");
    check(proactive_mailbox_take_display(&rmb, &d) == 1, "取到");
    check(d.face == 3, "**表情值原样带回**（调用方据此 set_face）");
    check(strcmp(d.text, "今天外面好热闹！") == 0, "**正文完整**");
    check(d.truncated == 0, "没截断");

    /* ③ 取走即清空 —— 否则主循环会**每 20ms 重放同一句话** */
    check(proactive_mailbox_take_display(&rmb, &d) == 0,
          "**取走即清空**（不清会让主循环每帧重放同一句）");

    /* ④ 空文本合法（只换表情、不动正文） */
    check(proactive_mailbox_post_display(&rmb, 0, "") == 1, "空正文可以投递");
    check(proactive_mailbox_take_display(&rmb, &d) == 1, "取到");
    check(d.text[0] == 0, "空正文仍是空串（不是垃圾）");
    check(proactive_mailbox_post_display(&rmb, 0, nullptr) == 1, "nullptr 正文也接受");
    (void)proactive_mailbox_take_display(&rmb, &d);

    /* ⑤ 🔴 覆盖语义 + `truncated` 必须**每次重置** */
    {
      /* 先投一条**超长**的，让 truncated 置位 */
      char big[PROACTIVE_DISPLAY_TEXT_MAX + 64];
      memset(big, 'x', sizeof(big) - 1);
      big[sizeof(big) - 1] = 0;
      check(proactive_mailbox_post_display(&rmb, 1, big) == 1, "超长正文投递成功");
      check(proactive_mailbox_take_display(&rmb, &d) == 1, "取到");
      check(d.truncated == 1, "**超长被标记为截断**（用户该知道话少了一截）");
      check(strlen(d.text) == PROACTIVE_DISPLAY_TEXT_MAX - 1,
            "**严格截到 cap-1 且以 0 结尾**");

      /* 再投一条**短的**：truncated 必须回到 0。
       * 忘了重置会让"历史上截断过一次"永久地把之后每条都标成截断。 */
      check(proactive_mailbox_post_display(&rmb, 2, "短") == 1, "短正文投递成功");
      check(proactive_mailbox_take_display(&rmb, &d) == 1, "取到");
      check(d.truncated == 0,
            "**新的一条把 truncated 清零**（它是【这一次】的状态，不是历史）");
      check(d.face == 2, "新的一条覆盖了旧表情");
      check(strcmp(d.text, "短") == 0, "新的一条覆盖了旧正文");

      /* ⑥ 连投多条：**最新的那条可用，且之后仍是"空"**。
       *
       * ⚠️ 这里有一条**我原本写错的断言**，值得记下来：
       *    我原来写的是"新的直接盖掉旧的"，但单槽结构里
       *    "覆盖旧的"与"槽里仍是旧的、只是内容被改写"**行为上完全一样**
       *    —— 两者都让最新内容可取、都留恰好一条。
       *    所以那条断言**永远不会红**（我实测过：把 `pending = 1`
       *    改成"仅在空时置 1"仍能让它通过）。
       *
       *    ⇒ 现在断言的是**契约真的保证的东西**：
       *      连投三条之后，取到的必须是**最后一条**，而且取完就是空。
       *      这样"新内容优先"被钉住；至于实现是覆盖还是改写，不影响契约。 */
      proactive_mailbox_post_display(&rmb, 0, "第一条");
      proactive_mailbox_post_display(&rmb, 5, "第二条");
      proactive_mailbox_post_display(&rmb, 2, "第三条");
      check(proactive_mailbox_take_display(&rmb, &d) == 1, "连投三条后取到一条");
      check(d.face == 2 && strcmp(d.text, "第三条") == 0,
            "**连投多条的取到的是最新的那条**（新内容优先）");
      check(proactive_mailbox_take_display(&rmb, &d) == 0,
            "**只留了一条**（不是排队：取完就空）");
    }

    /* ⑦ 边界：out=nullptr、mb=nullptr 都要安全（且仍消费） */
    proactive_mailbox_post_display(&rmb, 0, "x");
    check(proactive_mailbox_take_display(&rmb, nullptr) == 1,
          "out=nullptr 仍能查询并消费");
    check(proactive_mailbox_take_display(&rmb, nullptr) == 0, "已消费完");
    check(proactive_mailbox_post_display(nullptr, 0, "x") == 0, "mb=nullptr -> 0");
    check(proactive_mailbox_take_display(nullptr, &d) == 0, "mb=nullptr -> 0");

    /* ⑧ 反向槽与正向槽**互不干扰** */
    {
      initiative_req_t req;
      memset(&req, 0, sizeof(req));
      snprintf(req.message, sizeof(req.message), "正向");
      req.system_type = "chat";
      proactive_mailbox_post(&rmb, &req, 1000);
      proactive_mailbox_post_display(&rmb, 4, "反向");
      /* 反向槽有东西不影响正向槽的取 */
      proactive_display_t dd;
      check(proactive_mailbox_take_display(&rmb, &dd) == 1 && dd.face == 4,
            "反向槽独立可取");
      initiative_req_t got;
      check(proactive_mailbox_take(&rmb, &got, 1000, nullptr) == 1,
            "**正向槽不受反向槽影响**（我把显示放进反向槽，而不是复用正向槽）");
    }
  }
  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
