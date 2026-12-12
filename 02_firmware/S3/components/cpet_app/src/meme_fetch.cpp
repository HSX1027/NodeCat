/**
 * @file meme_fetch.cpp
 * @brief 热梗下载的"选条目 + 取路径"纯逻辑。取舍见头文件。
 */
#include "meme_fetch.h"
#include "media_path.h"
#include <string.h>
#include <stdio.h>

const char* meme_fetch_status_name(meme_fetch_status_t s) {
  switch (s) {
    case MEME_FETCH_OK:              return "ok";
    case MEME_FETCH_ERR_BAD_ARG:     return "bad_arg";
    case MEME_FETCH_ERR_NO_ENTRY:    return "no_entry";
    case MEME_FETCH_ERR_NO_PATH:     return "no_path";
    case MEME_FETCH_ERR_NOT_ALLOWED: return "not_allowed";
    case MEME_FETCH_ERR_REJECTED:    return "rejected";
  }
  return "?";
}

/* 收集"该情绪+标签下**可下载**的条目"，按 weight 降序（`meme_library_query` 已排好）。
 *
 * 🔴 抽成**一个**函数是刻意的：`meme_fetch_resolve()`（设备侧只借映射）
 *    与 `meme_fetch_url()`（含重试）必须用**同一套筛选** ——
 *    否则"能解析出的路径"与"会去重试的集合"就可能不一致，
 *    而那种不一致的表现是"某条目永远选不到"，极难查。
 *
 * 排除内置素材的理由见 `meme_fetch_resolve()` 的注释（覆盖不可逆）。 */
static int collect_downloadable(meme_mood_t mood, uint16_t want_tags,
                                const meme_entry_t** items, int cap) {
  meme_candidates_t cand;
  cand.items = items; cand.cap = cap; cand.count = 0;
  if (meme_library_query(mood, want_tags, /*builtin_only=*/0, &cand) <= 0) return 0;
  int n = 0;
  for (int i = 0; i < cand.count && n < cap; ++i) {
    if (!cand.items[i]) continue;
    if (cand.items[i]->builtin) continue;      /* 内置：不可覆盖 */
    items[n++] = cand.items[i];
  }
  return n;
}
meme_fetch_status_t meme_fetch_resolve(meme_mood_t mood, uint16_t want_tags,
                                       uint32_t seed,
                                       char* out_path, size_t out_cap,
                                       const meme_entry_t** out_entry) {
  if (out_path && out_cap) out_path[0] = 0;
  if (out_entry) *out_entry = nullptr;
  if (!out_path || out_cap == 0) return MEME_FETCH_ERR_BAD_ARG;
  if ((int)mood < 0 || (int)mood >= MEME_MOOD__COUNT) return MEME_FETCH_ERR_BAD_ARG;

  /* ① 取候选。**`builtin_only = 0`**：热梗正是要下载的那些。
   *
   *    ⚠️ `meme_library_query()` 的 `builtin_only` 是**过滤"只要内置"**，
   *       传 0 得到的是"内置 + 可下载"的**并集**，而不是"只要可下载" ——
   *       所以内置素材必须在 `collect_downloadable()` 里再筛一遍。
   *       内置被网络内容覆盖是**不可逆**的：用户在没网时就再也拿不回那张图。 */
  enum { MAX_CAND = 32 };
  const meme_entry_t* items[MAX_CAND];
  const int downloadable = collect_downloadable(mood, want_tags, items, MAX_CAND);
  if (downloadable == 0) return MEME_FETCH_ERR_NO_ENTRY;

  /* ③ 从种子位置起轮转：同 seed 同结果，又不会永远只撞第一条。 */
  const int start = (int)(seed % (uint32_t)downloadable);
  for (int k = 0; k < downloadable; ++k) {
    const meme_entry_t* e = items[(start + k) % downloadable];
    if (!e || !e->file) continue;

    /* ④ 🔴 **路径从索引取，不由调用方拼。**
     *    并且用 `media_path_parse()` 验一遍 —— 那是设备侧真正用的解析器，
     *    所以"索引里写了个设备解析不了的路径"会在这里被抓住，
     *    而不是等到写卡时才失败（那时错误信息会指向"下载失败"，指错方向）。 */
    media_path_t mp;
    if (!media_path_parse(e->file, &mp)) continue;   /* 换下一条 */

    const size_t n = strlen(e->file);
    const size_t cap = out_cap - 1;
    const size_t cpy = (n < cap) ? n : cap;
    memcpy(out_path, e->file, cpy);
    out_path[cpy] = 0;
    if (out_entry) *out_entry = e;
    return MEME_FETCH_OK;
  }
  return MEME_FETCH_ERR_NO_PATH;
}

meme_fetch_status_t meme_fetch_url(meme_mood_t mood, uint16_t want_tags,
                                   const char* url,
                                   meme_fetch_fn fn, void* user,
                                   uint32_t seed,
                                   meme_fetch_result_t* res) {
  if (res) {
    res->status = MEME_FETCH_ERR_BAD_ARG;
    res->chosen = nullptr;
    res->path[0] = 0;
    res->candidates = 0;
  }
  if (!url || !url[0] || !fn) return MEME_FETCH_ERR_BAD_ARG;
  /* 情绪越界是**参数错**，必须与"该情绪下没有热梗"（NO_ENTRY）分开：
   * 前者要改代码，后者要改素材 —— 报告成同一个错会把两条路指向一起。 */
  if ((int)mood < 0 || (int)mood >= MEME_MOOD__COUNT) return MEME_FETCH_ERR_BAD_ARG;

  /* ① 收集候选（**与 `meme_fetch_resolve()` 用同一个筛选函数** ——
   *    否则"能解析出的路径"与"会重试的集合"就可能不一致，
   *    而那种不一致的表现是"某条目永远选不到"，极难查）。 */
  enum { MAX_C = 32 };
  const meme_entry_t* items[MAX_C];
  const int n = collect_downloadable(mood, want_tags, items, MAX_C);
  if (res) res->candidates = n;
  if (n == 0) {
    if (res) res->status = MEME_FETCH_ERR_NO_ENTRY;
    return MEME_FETCH_ERR_NO_ENTRY;
  }

  /* ② 从种子位置起**轮转**，逐条重试 —— 与 `meme_render` 同一规则：
   *    同一个 seed 完全可复现，而又不会永远只撞第一条。
   *
   *    ⚠️ 重试是**承重**的：热梗的 URL 常常已经失效（热梗就是会过期），
   *       没有重试就等于"第一条坏了 -> 整个功能失效"。 */
  const int start = (int)(seed % (uint32_t)n);
  for (int k = 0; k < n; ++k) {
    const meme_entry_t* e = items[(start + k) % n];
    if (!e || !e->file) continue;

    media_path_t mp;
    if (!media_path_parse(e->file, &mp)) { continue; }   /* 索引路径非法 -> 换下一条 */

    if (res) {
      res->chosen = e;
      snprintf(res->path, sizeof(res->path), "%s", e->file);
    }
    /* ③ 类型**由索引目录推出**（不是硬编码 IMAGE）：
     *    若哪天热梗放进别的目录，这里会跟着走而不是错位。 */
    if (fn(e->file, (uint8_t)mp.type, url, user)) {
      if (res) res->status = MEME_FETCH_OK;
      return MEME_FETCH_OK;
    }
  }

  if (res) res->status = MEME_FETCH_ERR_REJECTED;
  return MEME_FETCH_ERR_REJECTED;
}
