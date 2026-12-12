/**
 * @file tts_cache.cpp
 * @brief 语音单元的缓存状态机。三个必须处理的问题见头文件。
 */
#include "tts_cache.h"
#include <string.h>

#define TTS_SLOTS TTS_CACHE_SLOTS_DEFAULT

/* ── 合成能力 ──────────────────────────────────────────────────────────────
 * 🔴 当前为 **0**：云端 TTS 接口未定、音频回传通路未通、字节存放未定。
 *    置 1 的条件写在头文件里 —— 三者齐备之前**如实报 0**。
 *
 * 这是本项目第 16 次面对同一类诱惑：让一个还不存在的能力"看起来在工作"。
 * 前 15 次的形式是"能力在、没人调用"；这一次的形式是
 * **"能力不在、却被当成在用"**（v0.8.49 的接线让 `PENDING` 永久占槽）。 */
static int s_tts_available = 0;

const char* tts_cache_reason_name(tts_slot_state_t s) {
  switch (s) {
    case TTS_SLOT_EMPTY:       return "empty";
    case TTS_SLOT_PENDING:     return "pending";
    case TTS_SLOT_READY:       return "ready";
    case TTS_SLOT_FAILED:      return "failed";
    case TTS_SLOT_UNAVAILABLE: return "unavailable";
  }
  return "?";
}

int tts_cache_available(void) { return s_tts_available; }
void tts_cache_set_available(int on) { s_tts_available = on ? 1 : 0; }

static int32_t since(uint32_t now, uint32_t then) {
  return (int32_t)(now - then);
}

/* FNV-1a：小、快、无分配，且**确定性**（同样输入必得同样键，
 * 否则缓存永远不命中，而"没命中"看起来只是"慢一点"）。 */
static uint32_t fnv1a(const char* s, uint32_t seed) {
  uint32_t h = seed;
  while (s && *s) {
    h ^= (uint8_t)(*s++);
    h *= 16777619u;
  }
  return h;
}

uint32_t tts_cache_key(const char* text, const char* voice) {
  /* 两段分别哈希再混合：**不能把 text 与 voice 首尾相接再哈希**，
   * 否则 ("ab","c") 与 ("a","bc") 会撞成同一个键 ——
   * 那会把一段音频当成另一段播出去。 */
  const uint32_t ht = fnv1a(text,  2166136261u);
  const uint32_t hv = fnv1a(voice, 2166136261u);
  uint32_t h = 2166136261u;
  h ^= ht; h *= 16777619u;
  h ^= hv; h *= 16777619u;
  /* 0 保留给"空槽" */
  return h ? h : 1u;
}

void tts_cache_init(tts_cache_t* c) {
  if (!c) return;
  memset(c, 0, sizeof(*c));
  c->budget_bytes = TTS_CACHE_BUDGET_DEFAULT;
  c->fail_ttl_ms  = TTS_FAIL_TTL_MS_DEFAULT;
}

void tts_cache_set_budget(tts_cache_t* c, uint32_t bytes) {
  if (!c) return;
  /* 传 0 恢复默认，而不是把预算设成 0（那会让什么都放不下） */
  c->budget_bytes = bytes ? bytes : TTS_CACHE_BUDGET_DEFAULT;
}

/* 找一个空槽；没有就淘汰一个。
 * 淘汰顺序刻意选：**先失败、再最旧、最后待合成**。
 *   · FAILED 扔掉没有损失（它只是"别再试"的记忆）；
 *   · PENDING 扔掉会让"正在合成"的状态丢失，同一句可能被再发一次请求；
 *   · READY 是最有价值的东西，最后才动。 */
static int acquire_slot(tts_cache_t* c, uint32_t now_ms) {
  (void)now_ms;
  for (int i = 0; i < TTS_SLOTS; ++i)
    if (c->slot[i].state == TTS_SLOT_EMPTY) return i;

  int best = -1;
  int best_rank = 99;
  uint32_t best_born = 0;
  for (int i = 0; i < TTS_SLOTS; ++i) {
    int rank;
    switch (c->slot[i].state) {
      case TTS_SLOT_FAILED:  rank = 0; break;
      case TTS_SLOT_READY:   rank = 1; break;
      case TTS_SLOT_PENDING: rank = 2; break;
      default:               rank = 3; break;
    }
    /* 低 rank 优先淘汰；同 rank 取更旧的 */
    if (rank < best_rank ||
        (rank == best_rank && since(c->slot[i].born_ms, best_born) > 0)) {
      best_rank = rank;
      best = i;
      best_born = c->slot[i].born_ms;
    }
  }
  if (best < 0) return -1;

  /* 淘汰 READY 要**把字节还回去**，否则 used_bytes 会一直涨，
   * 很快把预算吃满 ⇒ 之后每次都淘汰、缓存彻底失效。 */
  if (c->slot[best].state == TTS_SLOT_READY) {
    if (c->slot[best].bytes <= c->used_bytes) c->used_bytes -= c->slot[best].bytes;
    else c->used_bytes = 0;
    ++c->evictions;
  }
  c->slot[best].state = TTS_SLOT_EMPTY;
  c->slot[best].bytes = 0;
  c->slot[best].key = 0;
  return best;
}

tts_cache_lookup_t tts_cache_lookup(tts_cache_t* c, uint32_t key, uint32_t now_ms) {
  tts_cache_lookup_t r;
  r.state = TTS_SLOT_EMPTY;
  r.index = -1;
  if (!c || key == 0) return r;

  ++c->lookups;

  /* 能力不存在：如实回答 `UNAVAILABLE`，而不是 `EMPTY`。
   * `EMPTY` 的意思是"这一句还没合成过" ⇒ 调用方会去发起合成；
   * `UNAVAILABLE` 的意思是"本固件做不到" ⇒ 调用方不该动作。
   * 把两者混为一谈会让每次主动搭话都白跑一次决策。 */
  if (!s_tts_available) {
    r.state = TTS_SLOT_UNAVAILABLE;
    r.index = -1;
    return r;
  }

  for (int i = 0; i < TTS_SLOTS; ++i) {
    if (c->slot[i].state == TTS_SLOT_EMPTY || c->slot[i].key != key) continue;

    /* 失败条目按保鲜期过期：过期当**未命中**，并**真的清掉槽**，
     * 否则它一直占位，新条目无处可放。 */
    if (c->slot[i].state == TTS_SLOT_FAILED) {
      const int32_t age = since(now_ms, c->slot[i].born_ms);
      /* 🔴 `age < 0` 是**时间倒退**（重启 / 时钟源变化），
       *    **不能**按"无符号巨大值"处理 —— 那会让失败记忆立刻过期，
       *    而在"高频主动"的前提下，过期就意味着**重新开始反复撞同一个失败**，
       *    每次都要花掉一次完整超时。保守做法是当作**仍记得**。 */
      if (age < 0) {
        ++c->hits_failed;
        r.state = TTS_SLOT_FAILED;
        r.index = i;
        return r;
      }
      if ((uint32_t)age > c->fail_ttl_ms) {
        c->slot[i].state = TTS_SLOT_EMPTY;
        c->slot[i].key = 0;
        c->slot[i].bytes = 0;
        ++c->misses;
        return r;
      }
      ++c->hits_failed;
      r.state = TTS_SLOT_FAILED;
      r.index = i;
      return r;
    }

    if (c->slot[i].state == TTS_SLOT_READY)   ++c->hits_ready;
    if (c->slot[i].state == TTS_SLOT_PENDING) ++c->hits_pending;
    r.state = c->slot[i].state;
    r.index = i;
    return r;
  }
  ++c->misses;
  return r;
}

int tts_cache_begin(tts_cache_t* c, uint32_t key, uint32_t now_ms) {
  if (!c || key == 0) return -1;

  /* 🔴 能力不存在时**不留任何痕迹**：不进槽、不占位、不写 PENDING。
   *    否则每次主动搭话都吃掉一个槽，而没有任何东西会把它推进到
   *    READY/FAILED ⇒ 槽被"正在合成"永久占住，日志显示"新句需合成"，
   *    读日志的人会以为合成正在路上。（v0.8.49 的错误形态。） */
  if (!s_tts_available) return -1;

  /* 已经存在就复用它（同一句不该有两个槽）——
   * 尤其 PENDING：再开一个槽会让同一句被合成两次。 */
  for (int i = 0; i < TTS_SLOTS; ++i)
    if (c->slot[i].state != TTS_SLOT_EMPTY && c->slot[i].key == key) return i;

  const int i = acquire_slot(c, now_ms);
  if (i < 0) return -1;
  c->slot[i].key = key;
  c->slot[i].state = TTS_SLOT_PENDING;
  c->slot[i].born_ms = now_ms;
  c->slot[i].bytes = 0;
  return i;
}

void tts_cache_mark_ready(tts_cache_t* c, int index, uint32_t bytes) {
  if (!c || index < 0 || index >= TTS_SLOTS) return;
  tts_slot_t* s = &c->slot[index];
  if (s->state == TTS_SLOT_EMPTY) return;   /* 槽已被淘汰 —— 不要复活它 */

  /* 先扣掉旧值再记新值：重复 mark_ready 不能把 used_bytes 越加越大。 */
  if (s->state == TTS_SLOT_READY) {
    if (s->bytes <= c->used_bytes) c->used_bytes -= s->bytes;
    else c->used_bytes = 0;
  }
  s->state = TTS_SLOT_READY;
  s->bytes = bytes;
  c->used_bytes += bytes;

  /* **超出预算就立刻淘汰**，而不是等到下次 begin。
   * 等到下次会有一个瞬间 used_bytes > budget，调用方看到的是
   * "预算明明设了却超了"，而那是记账时机的问题，不是预算失效。 */
  while (c->used_bytes > c->budget_bytes && TTS_SLOTS > 0) {
    int worst = -1;
    uint32_t worst_born = 0;
    for (int i = 0; i < TTS_SLOTS; ++i) {
      if (c->slot[i].state != TTS_SLOT_READY) continue;
      if (worst < 0 || since(c->slot[i].born_ms, worst_born) > 0) {
        worst = i; worst_born = c->slot[i].born_ms;
      }
    }
    if (worst < 0) break;                    /* 没有可淘汰的 READY */
    if (c->slot[worst].bytes <= c->used_bytes) c->used_bytes -= c->slot[worst].bytes;
    else c->used_bytes = 0;
    c->slot[worst].state = TTS_SLOT_EMPTY;
    c->slot[worst].key = 0;
    c->slot[worst].bytes = 0;
    ++c->evictions;
  }
}

void tts_cache_mark_failed(tts_cache_t* c, int index, uint32_t now_ms) {
  if (!c || index < 0 || index >= TTS_SLOTS) return;
  tts_slot_t* s = &c->slot[index];
  if (s->state == TTS_SLOT_EMPTY) return;
  if (s->state == TTS_SLOT_READY) {
    if (s->bytes <= c->used_bytes) c->used_bytes -= s->bytes;
    else c->used_bytes = 0;
  }
  s->state = TTS_SLOT_FAILED;
  s->bytes = 0;
  s->born_ms = now_ms;
}

uint32_t tts_cache_used_bytes(const tts_cache_t* c) {
  return c ? c->used_bytes : 0;
}

uint32_t tts_cache_hit_rate_pct(const tts_cache_t* c) {
  if (!c || c->lookups == 0) return 0;
  const uint32_t hits = c->hits_ready + c->hits_pending + c->hits_failed;
  return (hits * 100u) / c->lookups;
}
