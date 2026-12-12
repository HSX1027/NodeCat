/**
 * @file meme_library.cpp
 * @brief 表情包/梗图索引与检索（纯逻辑）。设计理由见头文件。
 */
#include "meme_library.h"
#include <string.h>

/* ══════════════════════════════════════════════════════════════════════════
 * 索引表
 *
 * ⚠️ **这不是"最终的表情包库"**，而是**索引的形状**与一批**示例条目**。
 *    真正的库会由素材决定内容；本表的职责是证明"索引够用、
 *    检索可用、且与情绪词表对齐"，并且这些都能被断言。
 *
 * 每条的设计意图（写下来是为了让后来扩表的人知道该按什么标准加）：
 *   · 每个情绪**至少有一条内置**（否则 `meme_library_fallback()` 会空手，
 *     而"想发图发不出来"是用户直接能感觉到的失败）；
 *   · `weight` 用来表达"同情绪下哪张更贴切"，而不是随便填；
 *   · `MEME_TAG_TREND` 的条目 `builtin = 0`（热梗要下载、会过时）；
 *   · 路径形如 `media/image/NNN_name.jpg` —— 与 `media_store` 的编号布局一致。
 * ══════════════════════════════════════════════════════════════════════════ */
static const meme_entry_t kEntries[] = {
  /* id                     mood                 tags                                        file                          bi weight */
  { "happy_cheer",          MEME_MOOD_EXCITED,   MEME_TAG_FUNNY | MEME_TAG_CHEER,           "media/image/001_cheer.jpg",   1, 90 },
  { "happy_love",           MEME_MOOD_EXCITED,   MEME_TAG_LOVE | MEME_TAG_CUTE,             "media/image/002_love.jpg",    1, 80 },
  { "happy_reply",          MEME_MOOD_EXCITED,   MEME_TAG_REPLY | MEME_TAG_FUNNY,           "media/image/003_yeah.jpg",    1, 70 },

  { "content_ok",           MEME_MOOD_CONTENT,   MEME_TAG_CUTE | MEME_TAG_REPLY,            "media/image/010_ok.jpg",      1, 90 },
  { "content_proud",        MEME_MOOD_CONTENT,   MEME_TAG_CHEER | MEME_TAG_SELF,            "media/image/011_proud.jpg",   1, 60 },

  { "calm_zen",             MEME_MOOD_CALM,      MEME_TAG_SELF  | MEME_TAG_CUTE,            "media/image/020_zen.jpg",     1, 90 },
  { "calm_watch",           MEME_MOOD_CALM,      MEME_TAG_SELF,                             "media/image/021_watch.jpg",   1, 50 },

  { "curious_what",         MEME_MOOD_CURIOUS,   MEME_TAG_QUESTION | MEME_TAG_CUTE,         "media/image/030_what.jpg",    1, 90 },
  { "curious_peek",         MEME_MOOD_CURIOUS,   MEME_TAG_QUESTION | MEME_TAG_REPLY,        "media/image/031_peek.jpg",    1, 60 },

  { "bored_sigh",           MEME_MOOD_BORED,     MEME_TAG_TEASE | MEME_TAG_SELF,            "media/image/040_sigh.jpg",    1, 90 },
  { "bored_bubble",         MEME_MOOD_BORED,     MEME_TAG_SELF  | MEME_TAG_FUNNY,           "media/image/041_bubble.jpg",  1, 50 },

  { "tired_yawn",           MEME_MOOD_TIRED,     MEME_TAG_SLEEPY | MEME_TAG_SELF,           "media/image/050_yawn.jpg",    1, 90 },
  { "tired_melt",           MEME_MOOD_TIRED,     MEME_TAG_SLEEPY | MEME_TAG_COMFORT,        "media/image/051_melt.jpg",    1, 60 },

  { "angry_huff",           MEME_MOOD_IRRITATED, MEME_TAG_ANGRY | MEME_TAG_TEASE,           "media/image/060_huff.jpg",    1, 90 },
  { "angry_no",             MEME_MOOD_IRRITATED, MEME_TAG_ANGRY | MEME_TAG_REPLY,           "media/image/061_no.jpg",      1, 70 },

  { "gloomy_rain",          MEME_MOOD_GLOOMY,    MEME_TAG_COMFORT | MEME_TAG_SELF,          "media/image/070_rain.jpg",    1, 90 },
  { "gloomy_hug",           MEME_MOOD_GLOOMY,    MEME_TAG_COMFORT | MEME_TAG_LOVE,          "media/image/071_hug.png",     1, 80 },

  /* ⚠️ v0.8.68：**卡上故意混用两种图片格式**（多数 .jpg，`071_hug` 是 .png）。
   *
   *    为什么不留一种：`meme_render` 的格式嗅探有**三条**分支（BMP / JPEG / PNG），
   *    而 T29 已分别验过 BMP 与 JPEG 的端到端。若卡上只有一种格式，
   *    **新加的那条 PNG 分支就永远不会在真机上被走到** ——
   *    代码在、测试在、而设备上从来不走那条路。
   *    混用之后，"设备实际会走哪条路"这件事才被真实素材覆盖到。
   *
   *    `check_assets.ps1` 会按**内容**校验扩展名（认 BMP/JPEG/PNG），
   *    所以混用不会被它放过一个"名字与内容不符"的文件。 */

  /* ── 热梗：**需要下载**（`builtin = 0`），所以它们**不会**被兜底选中 ── */
  { "trend_hot_1",          MEME_MOOD_EXCITED,   MEME_TAG_TREND | MEME_TAG_FUNNY,           "media/image/100_trend1.jpg",  0, 95 },
  { "trend_hot_2",          MEME_MOOD_BORED,     MEME_TAG_TREND | MEME_TAG_TEASE,           "media/image/101_trend2.jpg",  0, 95 },
  /* ⚠️ v0.8.70：**同一情绪+标签下故意放两条**（`trend_hot_1` / `trend_hot_1b`）。
   *
   *    为什么：`meme_fetch_url()` 的"换一条重试"与"种子轮转"两条路径，
   *    只有在**同一组合下有多于一个可下载候选**时才走得到。
   *    每个组合只有一条的话，那两条路径**永远不被执行** ——
   *    而它们恰恰是"第一条 URL 坏了怎么办"的答案。
   *
   *    这也是真实形态：同一个情绪下的热梗本来就不止一条。
   *    （`check_assets.ps1` 对 `builtin = 0` 的条目**允许缺席** —— 它们是下载来的。） */
  { "trend_hot_1b",         MEME_MOOD_EXCITED,   MEME_TAG_TREND | MEME_TAG_FUNNY,           "media/image/103_trend1b.jpg", 0, 94 },
  { "trend_hot_3",          MEME_MOOD_CURIOUS,   MEME_TAG_TREND | MEME_TAG_QUESTION,        "media/image/102_trend3.jpg",  0, 95 },
};
static const int kCount = (int)(sizeof(kEntries) / sizeof(kEntries[0]));

int meme_library_count(void) { return kCount; }

const meme_entry_t* meme_library_at(int index) {
  if (index < 0 || index >= kCount) return nullptr;
  return &kEntries[index];
}

const meme_entry_t* meme_library_find(const char* id) {
  if (!id || !id[0]) return nullptr;
  for (int i = 0; i < kCount; ++i)
    if (strcmp(kEntries[i].id, id) == 0) return &kEntries[i];
  return nullptr;
}

int meme_mood_from_name(const char* name) {
  if (!name || !name[0]) return -1;
  for (int i = 0; i < MEME_MOOD__COUNT; ++i)
    if (strcmp(meme_mood_name((meme_mood_t)i), name) == 0) return i;
  return -1;
}

/* 标签名字表：**全项目唯一一份**。
 * DSL 编译器用它把 AI 写的 `"tag":"funny"` 编成位掩码，提示词也从它生成 ——
 * 两边不可能对不上（本项目已因"两份表各自维护"栽过多次）。 */
typedef struct { uint16_t bit; const char* name; } meme_tag_def_t;
static const meme_tag_def_t kTags[] = {
  { MEME_TAG_FUNNY,    "funny"    },
  { MEME_TAG_CUTE,     "cute"     },
  { MEME_TAG_CHEER,    "cheer"    },
  { MEME_TAG_COMFORT,  "comfort"  },
  { MEME_TAG_TEASE,    "tease"    },
  { MEME_TAG_QUESTION, "question" },
  { MEME_TAG_SLEEPY,   "sleepy"   },
  { MEME_TAG_ANGRY,    "angry"    },
  { MEME_TAG_LOVE,     "love"     },
  { MEME_TAG_TREND,    "trend"    },
  { MEME_TAG_REPLY,    "reply"    },
  { MEME_TAG_SELF,     "self"     },
};
static const int kTagCount = (int)(sizeof(kTags) / sizeof(kTags[0]));

int meme_tag_count(void) { return kTagCount; }

uint16_t meme_tag_at(int index) {
  if (index < 0 || index >= kTagCount) return 0;
  return kTags[index].bit;
}

const char* meme_tag_name(uint16_t tag_bit) {
  for (int i = 0; i < kTagCount; ++i)
    if (kTags[i].bit == tag_bit) return kTags[i].name;
  return "?";
}

/* 单名查表。找不到返回 0。 */
static uint16_t tag_lookup(const char* name, size_t len) {
  if (len == 0) return 0;
  for (int i = 0; i < kTagCount; ++i) {
    if (strlen(kTags[i].name) == len && strncmp(kTags[i].name, name, len) == 0) {
      return kTags[i].bit;
    }
  }
  return 0;
}

uint16_t meme_tag_from_name(const char* name) {
  if (!name || !name[0]) return 0;
  /* 支持 "a|b|c" 组合：逐段查表并按位或。
   *
   * 🔴 **任何一段不认识就整体失败（返回 0）**，而不是"忽略不认识的那段"。
   *    理由：AI 把标签名写错时，静默丢弃会让它以为命中范围很大、实际却小得多；
   *    而 DSL 编译器把 0 当成**编译错误** ⇒ 写错名字**在编译期就被拒绝**。 */
  uint16_t mask = 0;
  const char* p = name;
  for (;;) {
    const char* bar = strchr(p, '|');
    const size_t seg = bar ? (size_t)(bar - p) : strlen(p);
    /* 🔴 空段必须算"不认识"。
     *    我第一版写成 `while (*p)`，于是 `"funny|"` 在取完 "funny" 之后
     *    `p` 指向结尾的空串、循环**直接退出**，尾随竖线被**静默忽略** ——
     *    而 `"|funny"` 却会被拒。同一种笔误两种结果，正是那种
     *    "看起来在工作"的不一致。由 T28 §10 的 `"funny|"` 用例抓出。 */
    const uint16_t bit = tag_lookup(p, seg);
    if (bit == 0) return 0;                 /* 空段或不认识 -> 整体失败 */
    mask |= bit;
    if (!bar) break;
    p = bar + 1;
    /* p 现在可能指向结尾空串 —— 下一轮 seg 会是 0，于是返回 0。 */
  }
  return mask;
}

const char* meme_mood_name(meme_mood_t m) {
  switch (m) {
    case MEME_MOOD_EXCITED:  return "excited";
    case MEME_MOOD_CONTENT:  return "content";
    case MEME_MOOD_CALM:     return "calm";
    case MEME_MOOD_CURIOUS:  return "curious";
    case MEME_MOOD_BORED:    return "bored";
    case MEME_MOOD_TIRED:    return "tired";
    case MEME_MOOD_IRRITATED:return "irritated";
    case MEME_MOOD_GLOOMY:   return "gloomy";
    default:                 return "?";
  }
}

int meme_library_query(meme_mood_t mood, uint16_t want_tags, int builtin_only,
                       meme_candidates_t* out) {
  if (out) out->count = 0;
  if (!out || !out->items || out->cap <= 0) return 0;
  if (mood < 0 || mood >= MEME_MOOD__COUNT) return 0;

  /* 判据就是头文件写的那一句：**情绪匹配 且 标签命中**。两条都是硬过滤。
   *
   * 🔴 我在这里连错两次，值得完整记下来，因为**两次的失败方式完全不同**：
   *
   *   ① 第一版用"两趟"（第一趟收精确情绪、第二趟收其余），
   *      而 `(pass == 0) != exact` 被我在改写时**把含义搞混**了。
   *
   *   ② 改"单趟 + 两个游标"后逻辑对了，但**设计本身错**：
   *      第二个游标仍然会收"标签命中但情绪不对"的条目 ⇒
   *      `CALM + SLEEPY` 会返回 **TIRED** 的图片。
   *      而"标签"按头文件是**硬过滤** —— 返回另一个情绪的图，
   *      不只是排序不理想，是**给了用户一张不对的图**。
   *
   *      我当时的辩解是"want_tags 可能写得很窄，返回 0 会让调用方以为库里没有"。
   *      但那是**调用方该处理的事**：库该如实回答"没有"，
   *      而不是悄悄塞一张别的情绪的图进去。
   *      "想发图而发不出来"由 `meme_library_fallback()` **显式**承担 ——
   *      那是调用方一次明确的决定，不是查询里的一次静默放宽。
   *
   * 现在只剩一条路径：情绪 == 请求的，标签命中，可选只要内置。
   * 按 weight 降序（选择式遍历：表小，不需要排序与临时数组）。 */
  int total = 0;
  for (int want_w = 255; want_w >= 0; --want_w) {
    for (int i = 0; i < kCount; ++i) {
      const meme_entry_t& e = kEntries[i];
      if (e.weight != want_w) continue;
      if (e.mood != (uint8_t)mood) continue;                 /* 情绪：硬过滤 */
      if (builtin_only && e.builtin == 0) continue;          /* 内置：可选过滤 */
      if (want_tags != 0 && (e.tags & want_tags) == 0) continue;  /* 标签：硬过滤 */

      ++total;
      if (out->count < out->cap) out->items[out->count++] = &e;
    }
  }
  /* 🔴 返回值是**命中总数**（不受缓冲限制），调用方据此知道被截断 ——
   *    否则它无法区分"只有 3 张"与"有 50 张但缓冲只装得下 3 张"。 */
  return total;
}

const meme_entry_t* meme_library_pick(const meme_candidates_t* c, uint32_t seed) {
  if (!c || c->count <= 0 || !c->items) return nullptr;
  return c->items[(size_t)(seed % (uint32_t)c->count)];
}

const meme_entry_t* meme_library_fallback(meme_mood_t mood) {
  if (mood < 0 || mood >= MEME_MOOD__COUNT) mood = MEME_MOOD_CONTENT;

  /* 兜底只在内置里找，且**不看标签**（标签可能是调用方写窄了）。 */
  const meme_entry_t* best = nullptr;
  for (int i = 0; i < kCount; ++i) {
    const meme_entry_t& e = kEntries[i];
    if (!e.builtin) continue;
    if (e.mood != (uint8_t)mood) continue;
    if (!best || e.weight > best->weight) best = &e;
  }
  if (best) return best;

  /* 该情绪**一条内置都没有** ⇒ 退到"任何一条内置"。
   * 宁可给一张情绪不完全贴切的图，也不要给空 ——
   * 而且加条目时 T28 会断言"每个情绪至少一条内置"，所以这条兜底正常不会走到。 */
  for (int i = 0; i < kCount; ++i)
    if (kEntries[i].builtin) return &kEntries[i];
  return kCount > 0 ? &kEntries[0] : nullptr;
}
