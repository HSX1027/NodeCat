/**
 * @file test_tts_cache.cpp
 * @brief `tts_cache`：让"同一句话不重复合成"。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 三个必须处理的问题（都是本设备形状决定的）
 * ══════════════════════════════════════════════════════════════════════════
 * ① **重复合成**：宠物的话高度重复（"我困了""摸摸我"），
 *    合成一次要一次网络往返 + 一笔流量。没有缓存就是**反复为同一句话付钱**。
 * ② **失败的字符串被无限重试**：在"高频主动"的前提下，
 *    每次都再花一次完整超时 ⇒ **每次都卡一下**。
 *    ⇒ §5 断言失败**也被记住**。
 * ③ **语音数据大**：3 秒 16kHz PCM ≈ 96 KB。
 *    ⇒ §6 断言**字节预算是真的**、且超预算**立刻**淘汰。
 *
 * ⚠️ §2 专门钉住"键必须含音色"：同一句话换音色是**另一段音频**，
 *    只按文本做键会把 A 音色的音频当成 B 音色播出去。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include "tts_cache.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("=== tts_cache 单元测试 ===\n\n");

  /* ---- 1. 初始化与预算 ---- */
  printf("[1] 初始化\n");
  {
    tts_cache_t c;
    tts_cache_init(&c);
    check(tts_cache_used_bytes(&c) == 0, "初始占用 0 字节");
    check(c.budget_bytes == TTS_CACHE_BUDGET_DEFAULT, "默认预算 = 384KB");
    check(c.fail_ttl_ms == TTS_FAIL_TTL_MS_DEFAULT, "默认失败保鲜期 = 5 分钟");
    check(tts_cache_hit_rate_pct(&c) == 0, "**没有查询时命中率 0**（不除零）");
    tts_cache_set_budget(&c, 0);
    check(c.budget_bytes == TTS_CACHE_BUDGET_DEFAULT,
          "**set_budget(0) 恢复默认**（而不是把预算设成 0，那会什么都放不下）");
    tts_cache_set_budget(&c, 1024);
    check(c.budget_bytes == 1024, "自定义预算生效");
    tts_cache_init(nullptr);
    tts_cache_set_budget(nullptr, 1);
    check(true, "nullptr 调用不崩");
  }

  /* ⚠️ §2 起的前提是"合成能力可用" —— 默认是**不可用**（见 §10），
   *    所以这里显式打开，让下面各节测的是**缓存语义本身**，
   *    而不是反复撞同一道能力闸门。§10 会把它关回去并单独验证闸门。 */
  tts_cache_set_available(1);
  /* ---- 2. 🔴 键必须含音色 ---- */
  printf("\n[2] 缓存键\n");
  {
    const uint32_t a = tts_cache_key("你好", "voiceA");
    const uint32_t b = tts_cache_key("你好", "voiceB");
    check(a != b, "**同一文本、不同音色 -> 不同键**（换音色是另一段音频）");
    check(tts_cache_key("你好", "voiceA") == a, "**确定性**：同输入同键");
    check(tts_cache_key("你好呀", "voiceA") != a, "不同文本 -> 不同键");

    /* 拼接歧义：("ab","c") 与 ("a","bc") 不能撞 */
    check(tts_cache_key("ab", "c") != tts_cache_key("a", "bc"),
          "**字段边界不被混淆**（分别哈希再混合）");

    /* 0 保留给空槽 */
    check(tts_cache_key("", "") != 0, "空输入也不返回 0（0 是空槽标记）");
    check(tts_cache_key(nullptr, nullptr) != 0, "nullptr 也不返回 0");
  }

  /* ---- 3. 基本流程 ---- */
  printf("\n[3] 基本流程\n");
  {
    tts_cache_t c;
    tts_cache_init(&c);
    const uint32_t k = tts_cache_key("我困了", "v1");

    tts_cache_lookup_t r = tts_cache_lookup(&c, k, 1000);
    check(r.state == TTS_SLOT_EMPTY && r.index == -1, "**未命中**");
    check(c.misses == 1, "misses = 1");

    const int i = tts_cache_begin(&c, k, 1000);
    check(i >= 0, "占槽成功");
    r = tts_cache_lookup(&c, k, 1100);
    check(r.state == TTS_SLOT_PENDING, "**再次查是 PENDING**");
    check(c.hits_pending == 1, "hits_pending = 1（**避免重复发合成请求**）");

    /* ★ 同一句再 begin 必须**复用同一个槽**，不能开第二个 */
    const int i2 = tts_cache_begin(&c, k, 1200);
    check(i2 == i, "**同一句再 begin 复用同一个槽**（否则会被合成两次）");

    tts_cache_mark_ready(&c, i, 96000);
    r = tts_cache_lookup(&c, k, 2000);
    check(r.state == TTS_SLOT_READY, "合成完成 -> READY");
    check(c.hits_ready == 1, "hits_ready = 1");
    check(tts_cache_used_bytes(&c) == 96000, "占用 96000 字节");
    /* ⚠️ 我第一版写的是 75%，**算错了**：到这里只发生过 **3** 次查询
     *    （1 未命中 + 1 PENDING + 1 READY）⇒ 2/3 = **66%**。
     *    边界算错的是断言，不是实现。 */
    check(tts_cache_hit_rate_pct(&c) == 66, "命中率 = 2/3 = 66%");
  }

  /* ---- 4. 重复 mark_ready 不重复记账 ---- */
  printf("\n[4] 重复记账\n");
  {
    tts_cache_t c;
    tts_cache_init(&c);
    const int i = tts_cache_begin(&c, tts_cache_key("x", "v"), 0);
    tts_cache_mark_ready(&c, i, 1000);
    check(tts_cache_used_bytes(&c) == 1000, "第一次 1000");
    /* ⚠️ 若"先加新值再扣旧值"写反或不扣，这里会变成 2000/3000…，
     *    used_bytes 只涨不跌 ⇒ 预算很快被虚假占满 ⇒ 缓存彻底失效。 */
    tts_cache_mark_ready(&c, i, 1000);
    check(tts_cache_used_bytes(&c) == 1000, "**重复 mark_ready 仍是 1000**");
    tts_cache_mark_ready(&c, i, 2000);
    check(tts_cache_used_bytes(&c) == 2000, "**改大小是替换而非累加**");
  }

  /* ---- 5. 🔴 失败也要记住 ---- */
  printf("\n[5] 失败记忆\n");
  {
    tts_cache_t c;
    tts_cache_init(&c);
    const uint32_t k = tts_cache_key("念不出来的句子", "v1");
    const int i = tts_cache_begin(&c, k, 1000);
    tts_cache_mark_failed(&c, i, 1000);

    tts_cache_lookup_t r = tts_cache_lookup(&c, k, 2000);
    check(r.state == TTS_SLOT_FAILED, "**失败被记住**");
    check(c.hits_failed == 1, "hits_failed = 1（避免反复撞同一个失败）");
    check(tts_cache_used_bytes(&c) == 0, "失败条目不占字节");

    /* 保鲜期内仍然算"刚失败过" */
    r = tts_cache_lookup(&c, k, 1000 + c.fail_ttl_ms);
    check(r.state == TTS_SLOT_FAILED, "**恰好到期时仍算失败**（含端）");

    /* 过期后当未命中（允许重试），且**槽被真的清掉** */
    const uint32_t before_evict = c.evictions;
    r = tts_cache_lookup(&c, k, 1000 + c.fail_ttl_ms + 1);
    check(r.state == TTS_SLOT_EMPTY, "**过期 -> 未命中**（允许重试）");
    check(c.evictions == before_evict, "过期清理**不算淘汰**（淘汰是预算导致的）");
    /* 清掉之后，同一句可以重新 begin */
    check(tts_cache_begin(&c, k, 9999999) >= 0, "过期后可以重新合成");

    /* 时间倒退：按未过期处理（保守），不误判为过期 */
    tts_cache_t c2;
    tts_cache_init(&c2);
    const int j = tts_cache_begin(&c2, 12345u, 100000);
    tts_cache_mark_failed(&c2, j, 100000);
    check(tts_cache_lookup(&c2, 12345u, 5000).state == TTS_SLOT_FAILED,
          "**时间倒退不误判过期**（保守当作仍失败）");
  }

  /* ---- 6. 🔴 字节预算是真的 ---- */
  printf("\n[6] 字节预算\n");
  {
    tts_cache_t c;
    tts_cache_init(&c);
    tts_cache_set_budget(&c, 1000);

    const int a = tts_cache_begin(&c, 111u, 0);
    tts_cache_mark_ready(&c, a, 600);
    check(tts_cache_used_bytes(&c) == 600, "600/1000");

    const int b = tts_cache_begin(&c, 222u, 1);
    tts_cache_mark_ready(&c, b, 300);
    check(tts_cache_used_bytes(&c) == 900, "900/1000（未超）");

    /* 再加一条会超预算 -> **立刻**淘汰，而不是等下一次 begin */
    const int d = tts_cache_begin(&c, 333u, 2);
    tts_cache_mark_ready(&c, d, 500);
    printf("       [info] 加第 3 条后：used=%u budget=%u evictions=%u\n",
           (unsigned)tts_cache_used_bytes(&c), (unsigned)c.budget_bytes,
           (unsigned)c.evictions);
    check(tts_cache_used_bytes(&c) <= 1000,
          "**记账后立即满足预算**（不会出现【设了却超了】的瞬间）");
    check(c.evictions >= 1, "**淘汰被计数**");

    /* 单条就超预算：不能无限循环，也要落地 */
    tts_cache_t c3;
    tts_cache_init(&c3);
    tts_cache_set_budget(&c3, 100);
    const int e = tts_cache_begin(&c3, 444u, 0);
    tts_cache_mark_ready(&c3, e, 999999);
    check(tts_cache_used_bytes(&c3) == 999999 || tts_cache_used_bytes(&c3) <= 100,
          "**单条超预算不死循环**（要么留下要么淘汰，不会卡住）");
    printf("       [info] 单条超预算 -> used=%u\n", (unsigned)tts_cache_used_bytes(&c3));
  }

  /* ---- 7. 淘汰顺序：先失败、再最旧、最后待合成 ---- */
  printf("\n[7] 淘汰顺序\n");
  {
    tts_cache_t c;
    tts_cache_init(&c);

    /* 填满所有槽：一条 FAILED、一条 PENDING、其余 READY */
    const int f = tts_cache_begin(&c, 1u, 0);
    tts_cache_mark_failed(&c, f, 0);
    const int p = tts_cache_begin(&c, 2u, 0);
    for (int i = 0; i < TTS_CACHE_SLOTS_DEFAULT; ++i) {
      const int s = tts_cache_begin(&c, (uint32_t)(100 + i), (uint32_t)(i + 1));
      if (s >= 0) tts_cache_mark_ready(&c, s, 1);
    }
    /* 现在槽应该是满的；新 begin 必须淘汰 */
    const int n = tts_cache_begin(&c, 999u, 100);
    check(n >= 0, "满槽仍能拿到槽（淘汰成功）");
    check(c.evictions >= 1, "发生了淘汰");
    /* **失败的那条应当最先被淘汰** —— 它只是"别再试"的记忆 */
    check(tts_cache_lookup(&c, 1u, 0).state == TTS_SLOT_EMPTY,
          "**FAILED 最先被淘汰**（它最没价值）");
    /* 而 PENDING 应当还在（扔了会让同一句被再合成一次） */
    check(tts_cache_lookup(&c, 2u, 0).state == TTS_SLOT_PENDING,
          "**PENDING 最后才动**（扔了会导致重复合成）");
  }

  /* ---- 8. 命中率是观测，不是装饰 ---- */
  printf("\n[8] 命中率\n");
  {
    tts_cache_t c;
    tts_cache_init(&c);
    check(tts_cache_hit_rate_pct(&c) == 0, "无查询 -> 0");

    const uint32_t k = tts_cache_key("常说的话", "v");
    for (int i = 0; i < 10; ++i) tts_cache_lookup(&c, k, (uint32_t)i);   /* 10 次未命中 */
    check(tts_cache_hit_rate_pct(&c) == 0, "全未命中 -> 0%");

    const int idx = tts_cache_begin(&c, k, 100);
    tts_cache_mark_ready(&c, idx, 10);
    for (int i = 0; i < 30; ++i) tts_cache_lookup(&c, k, (uint32_t)(200 + i));
    const uint32_t hr = tts_cache_hit_rate_pct(&c);
    printf("       [info] 40 次查询（10 未命中 + 30 命中）-> 命中率 %u%%\n", (unsigned)hr);
    check(hr == 75, "**命中率 75%**（30/40）");
    check(c.lookups == 40, "查询计数 40");
  }

  /* ---- 9. 越界与空指针 ---- */
  printf("\n[9] 参数校验\n");
  {
    tts_cache_t c;
    tts_cache_init(&c);
    check(tts_cache_begin(&c, 0u, 0) == -1, "key=0 -> -1（0 是空槽标记）");
    check(tts_cache_begin(nullptr, 1u, 0) == -1, "nullptr -> -1");
    tts_cache_lookup_t r = tts_cache_lookup(&c, 0u, 0);
    check(r.state == TTS_SLOT_EMPTY && r.index == -1, "key=0 查询 -> 未命中");
    check(tts_cache_lookup(nullptr, 1u, 0).state == TTS_SLOT_EMPTY, "lookup(nullptr) 不崩");
    tts_cache_mark_ready(&c, -1, 100);
    tts_cache_mark_ready(&c, 999, 100);
    tts_cache_mark_failed(&c, -1, 0);
    tts_cache_mark_failed(&c, 999, 0);
    check(tts_cache_used_bytes(&c) == 0, "**越界下标被拒绝**（不越界写）");
  }

  /* ---- 10. 🔴 能力缺口必须如实报告 ----
   *
   * v0.8.49 的接线直接调 `tts_cache_begin()`，而**没有任何东西**
   * 会把条目推进到 READY/FAILED ⇒ 槽被"正在合成"永久占住，
   * 日志还显示"新句需合成"，让人以为合成正在路上。
   *
   * 这是本项目的第 16 次同类问题，但形式是新的：
   * 前 15 次是"**能力在、没人调用**"；这一次是"**能力不在、却被当成在用**"。 */
  printf("\n[capability]\n");
  {
    tts_cache_t c;
    tts_cache_init(&c);
    /* §2 把能力打开了，这里先**关回默认**再验证闸门本身。 */
    tts_cache_set_available(0);

    check(tts_cache_available() == 0, "**默认不具备合成能力**（如实报告）");

    const uint32_t k = tts_cache_key("你好", "default");
    check(tts_cache_begin(&c, k, 1000) == -1,
          "**能力不存在时 begin 拒绝**（不留痕迹）");
    check(c.used_bytes == 0, "没有占用字节");
    for (int i = 0; i < TTS_CACHE_SLOTS_DEFAULT; ++i)
      check(c.slot[i].state == TTS_SLOT_EMPTY, "槽全空（没有留下 PENDING）");

    /* 查询必须回答 UNAVAILABLE，而不是 EMPTY ——
     * EMPTY 会驱使调用方去发起合成，那正是白跑。 */
    const tts_cache_lookup_t r = tts_cache_lookup(&c, k, 2000);
    check(r.state == TTS_SLOT_UNAVAILABLE,
          "**查询回答 UNAVAILABLE 而不是 EMPTY**");
    check(r.index == -1, "没有槽下标");
    check(strcmp(tts_cache_reason_name(TTS_SLOT_UNAVAILABLE), "unavailable") == 0,
          "原因名是 unavailable");

    /* ⚠️ UNAVAILABLE 与 FAILED 必须可区分：
     *    FAILED = "试过了，这句不行"（会过期、会重试）；
     *    UNAVAILABLE = "本固件做不到"（等待不会让它变好）。 */
    check(TTS_SLOT_UNAVAILABLE != TTS_SLOT_FAILED &&
          TTS_SLOT_UNAVAILABLE != TTS_SLOT_EMPTY,
          "**UNAVAILABLE 与 FAILED/EMPTY 是不同的状态**");

    /* 打开能力之后，缓存才真的开始工作（证明这条闸门是唯一入口） */
    tts_cache_set_available(1);
    check(tts_cache_begin(&c, k, 3000) >= 0, "能力打开后 begin 成功");
    check(tts_cache_lookup(&c, k, 3100).state == TTS_SLOT_PENDING,
          "这才进入 PENDING");
    tts_cache_set_available(0);
    check(tts_cache_lookup(&c, k, 3200).state == TTS_SLOT_UNAVAILABLE,
          "**关掉能力后立刻又报 UNAVAILABLE**（闸门是活的，不是一次性）");
    tts_cache_set_available(0);   /* **还原为默认（不可用）**，避免掩盖真实状态 */
  }
  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
