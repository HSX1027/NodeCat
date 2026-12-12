/**
 * @file music_playlist.cpp
 * @brief 播放列表顺序切换的实现。语义与理由见头文件。
 */
#include "music_playlist.h"
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

static char* alloc_prefs_io_buf(size_t sz) {
#ifdef ESP_PLATFORM
  void* p = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (p) return (char*)p;
#endif
  return (char*)malloc(sz);
}

static void free_prefs_io_buf(void* p) {
  if (!p) return;
#ifdef ESP_PLATFORM
  heap_caps_free(p);
#else
  free(p);
#endif
}

/* 定位当前曲目，同时跳过空槽。
 *
 * 为什么要"跳过空槽"而不是直接线性查找：`media_store_list` 的输出是**定宽表**，
 * 调用方给的 `count` 是实际条数，但表里可能留着上次的残值。
 * 一个空串不是一首歌 —— 如果把它当作命中的候选，
 * "下一首"会把播放指向一个空文件名，表现为"按了 next 之后什么都不播了"。 */
static int find_current(const char* names, uint32_t count, size_t name_cap,
                        const char* current) {
  if (!current || !current[0]) return -1;
  for (uint32_t i = 0; i < count; ++i) {
    const char* slot = names + (size_t)i * name_cap;
    if (!slot[0]) continue;                       /* 空槽不是候选 */
    if (strncmp(slot, current, name_cap) == 0) return (int)i;
  }
  return -1;
}

/* 从 `from` 起按 `dir` 方向找**第一个非空槽**，最多绕一圈。
 * 返回 -1 表示整张表都是空的。 */
static int seek_nonempty(const char* names, uint32_t count, size_t name_cap,
                         int from, int dir) {
  if (count == 0) return -1;
  const int n = (int)count;
  int i = from;
  for (int k = 0; k < n; ++k) {
    /* 归一化到 [0, n)。用 while 而不是 %，因为 dir 可能是负的，
     * 而 C 的 % 对负数给出负余数 —— 那会直接越界访问。 */
    while (i < 0)     i += n;
    while (i >= n)    i -= n;
    if (names[(size_t)i * name_cap]) return i;    /* 非空 */
    i += dir;
  }
  return -1;
}

int music_playlist_step(const char* names, uint32_t count, size_t name_cap,
                        const char* current, int dir) {
  if (!names || count == 0 || name_cap < 2) return -1;

  const int d = (dir < 0) ? -1 : 1;
  const int n = (int)count;

  /* ---- 列表里是否还有非空项？没有就当空表处理 ----
   *
   * ⚠️ HONEST LABEL, established by perturbation: this guard is REDUNDANT.
   *    I deleted it and the suite still reported 29/29, because every path below
   *    already returns -1 for an all-empty table (find_current misses, and
   *    seek_nonempty exhausts its one-lap budget).
   *    So it is NOT a guard, and the "整表空槽 -> -1" assertions cannot fail
   *    because of its absence. It is kept because it states the contract
   *    ("an all-empty table has no next track") at the top of the function and
   *    short-circuits before the search -- but it must not be counted as
   *    coverage. Recorded because a check that can never fail looks like
   *    coverage while providing none. */
  if (seek_nonempty(names, count, name_cap, 0, 1) < 0) return -1;

  const int cur = find_current(names, count, name_cap, current);

  if (cur < 0) {
    /* 边界②：当前曲目不在列表里（或本来就没有当前曲目）
     * ⇒ 从这一端重新开始。 */
    return seek_nonempty(names, count, name_cap, (d > 0) ? 0 : (n - 1), d);
  }

  /* 边界①：从 cur 往 d 方向走一步，自动回绕。 */
  return seek_nonempty(names, count, name_cap, cur + d, d);
}

/* ==========================================================================
 * 音乐歌单 + 播放顺序 + 收藏持久化实现
 * ========================================================================== */

#include <stdio.h>
#include <stdlib.h>

static void safe_copy(char* dst, size_t cap, const char* src) {
  if (!dst || cap == 0) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  size_t i = 0;
  for (; i + 1 < cap && src[i] != '\0'; ++i) {
    dst[i] = src[i];
  }
  dst[i] = '\0';
}

static uint32_t next_rng(music_mgr_t* mgr) {
  uint32_t x = mgr->rng_state;
  if (x == 0) x = MUSIC_SHUFFLE_SEED_DEFAULT;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  mgr->rng_state = x;
  return x;
}

static bool str_in_list(const char list[][MUSIC_TRACK_NAME_MAX],
                        uint16_t count,
                        const char* name) {
  if (!name || !name[0]) return false;
  for (uint16_t i = 0; i < count; ++i) {
    if (strncmp(list[i], name, MUSIC_TRACK_NAME_MAX) == 0) return true;
  }
  return false;
}

static void list_add_name(char list[][MUSIC_TRACK_NAME_MAX],
                          uint16_t* count,
                          const char* name) {
  if (!count || !name || !name[0]) return;
  if (str_in_list(list, *count, name)) return;
  if (*count >= MUSIC_PLAYLIST_MAX_TRACKS) return;
  safe_copy(list[*count], MUSIC_TRACK_NAME_MAX, name);
  (*count)++;
}

static void list_remove_name(char list[][MUSIC_TRACK_NAME_MAX],
                             uint16_t* count,
                             const char* name) {
  if (!count || !name || !name[0]) return;
  for (uint16_t i = 0; i < *count; ++i) {
    if (strncmp(list[i], name, MUSIC_TRACK_NAME_MAX) == 0) {
      for (uint16_t j = i; j + 1 < *count; ++j) {
        memcpy(list[j], list[j + 1], MUSIC_TRACK_NAME_MAX);
      }
      (*count)--;
      memset(list[*count], 0, MUSIC_TRACK_NAME_MAX);
      return;
    }
  }
}

static bool track_matches_playlist(const music_mgr_t* mgr,
                                   uint16_t store_idx,
                                   music_playlist_id_t pl) {
  if (!mgr || store_idx >= mgr->track_count) return false;
  const music_track_meta_t* t = &mgr->tracks[store_idx];
  switch (pl) {
    case PLAYLIST_ALL:
      return true;
    case PLAYLIST_FAVORITES:
      return t->favorite;
    case PLAYLIST_CUSTOM: {
      const uint8_t slot = (mgr->active_custom_slot < MUSIC_PLAYLIST_CUSTOM_SLOTS)
                               ? mgr->active_custom_slot
                               : 0;
      return (t->custom_mask & (uint8_t)(1u << slot)) != 0;
    }
    default:
      return true;
  }
}

static void apply_saved_flags_to_tracks(music_mgr_t* mgr) {
  if (!mgr) return;
  for (uint16_t i = 0; i < mgr->track_count; ++i) {
    music_track_meta_t* t = &mgr->tracks[i];
    t->favorite = str_in_list(mgr->fav_names, mgr->fav_count, t->filename);
    uint8_t mask = 0;
    for (uint8_t s = 0; s < MUSIC_PLAYLIST_CUSTOM_SLOTS; ++s) {
      if (str_in_list(mgr->custom_entries[s], mgr->custom_entry_count[s], t->filename)) {
        mask |= (uint8_t)(1u << s);
      }
    }
    t->custom_mask = mask;
  }
}

static void rebuild_shuffle_bag(music_mgr_t* mgr, int avoid_view_idx) {
  if (!mgr) return;
  const uint16_t n = music_mgr_view_count(mgr);
  mgr->shuffle_len = n;
  mgr->shuffle_pos = 0;
  if (n == 0) return;

  for (uint16_t i = 0; i < n; ++i) {
    mgr->shuffle_bag[i] = i;
  }
  for (uint16_t i = (uint16_t)(n - 1); i > 0; --i) {
    uint16_t j = (uint16_t)(next_rng(mgr) % (uint32_t)(i + 1));
    uint16_t tmp = mgr->shuffle_bag[i];
    mgr->shuffle_bag[i] = mgr->shuffle_bag[j];
    mgr->shuffle_bag[j] = tmp;
  }
  if (n >= 2 && avoid_view_idx >= 0 && (int)mgr->shuffle_bag[0] == avoid_view_idx) {
    uint16_t swap_idx = (uint16_t)(1u + (next_rng(mgr) % (uint32_t)(n - 1u)));
    uint16_t tmp = mgr->shuffle_bag[0];
    mgr->shuffle_bag[0] = mgr->shuffle_bag[swap_idx];
    mgr->shuffle_bag[swap_idx] = tmp;
  }
}

static void sync_shuffle_pos_to_view(music_mgr_t* mgr, int view_idx) {
  if (!mgr) return;
  const uint16_t n = music_mgr_view_count(mgr);
  if (n == 0) {
    mgr->shuffle_len = 0;
    mgr->shuffle_pos = 0;
    return;
  }
  if (mgr->shuffle_len != n) {
    rebuild_shuffle_bag(mgr, -1);
  }
  if (view_idx < 0 || (uint16_t)view_idx >= n) return;
  for (uint16_t i = 0; i < mgr->shuffle_len; ++i) {
    if (mgr->shuffle_bag[i] == (uint16_t)view_idx) {
      /* 将当前选中曲置为本轮洗牌袋起点，确保随后 n-1 次 next 不重不漏覆盖其余曲目 */
      uint16_t tmp = mgr->shuffle_bag[0];
      mgr->shuffle_bag[0] = mgr->shuffle_bag[i];
      mgr->shuffle_bag[i] = tmp;
      mgr->shuffle_pos = 0;
      return;
    }
  }
}

music_play_order_t music_play_order_cycle(music_play_order_t cur) {
  switch (cur) {
    case ORDER_SEQ_LOOP:    return ORDER_SINGLE_LOOP;
    case ORDER_SINGLE_LOOP: return ORDER_SHUFFLE;
    case ORDER_SHUFFLE:
    default:                return ORDER_SEQ_LOOP;
  }
}

const char* music_play_order_label(music_play_order_t order) {
  switch (order) {
    case ORDER_SEQ_LOOP:    return "循环";
    case ORDER_SINGLE_LOOP: return "单曲";
    case ORDER_SHUFFLE:     return "随机";
    default:                return "循环";
  }
}

const char* music_playlist_label(const music_mgr_t* mgr, music_playlist_id_t id) {
  switch (id) {
    case PLAYLIST_ALL:       return "全部歌曲";
    case PLAYLIST_FAVORITES: return "我喜欢";
    case PLAYLIST_CUSTOM: {
      if (mgr && mgr->active_custom_slot < MUSIC_PLAYLIST_CUSTOM_SLOTS &&
          mgr->custom_names[mgr->active_custom_slot][0] != '\0') {
        return mgr->custom_names[mgr->active_custom_slot];
      }
      return "自定义";
    }
    default: return "全部歌曲";
  }
}

void music_mgr_init(music_mgr_t* mgr, uint32_t rng_seed) {
  if (!mgr) return;
  memset(mgr, 0, sizeof(*mgr));
  mgr->order = ORDER_SEQ_LOOP;
  mgr->active_playlist = PLAYLIST_ALL;
  mgr->active_custom_slot = 0;
  mgr->current_store_idx = -1;
  mgr->rng_state = (rng_seed != 0) ? rng_seed : MUSIC_SHUFFLE_SEED_DEFAULT;
  for (uint8_t s = 0; s < MUSIC_PLAYLIST_CUSTOM_SLOTS; ++s) {
    mgr->custom_names[s][0] = 'P';
    mgr->custom_names[s][1] = 'L';
    mgr->custom_names[s][2] = (char)('1' + s);
    mgr->custom_names[s][3] = '\0';
  }
}

void music_mgr_clear_tracks(music_mgr_t* mgr) {
  if (!mgr) return;
  mgr->track_count = 0;
  memset(mgr->tracks, 0, sizeof(mgr->tracks));
  mgr->current_store_idx = -1;
  mgr->shuffle_len = 0;
  mgr->shuffle_pos = 0;
}

int music_mgr_add_track(music_mgr_t* mgr,
                        const char* filename,
                        const char* title,
                        const char* artist,
                        uint16_t duration_sec) {
  if (!mgr || !filename || !filename[0]) return -1;
  if (mgr->track_count >= MUSIC_PLAYLIST_MAX_TRACKS) return -1;

  const uint16_t idx = mgr->track_count;
  music_track_meta_t* t = &mgr->tracks[idx];
  memset(t, 0, sizeof(*t));
  safe_copy(t->filename, sizeof(t->filename), filename);
  safe_copy(t->title, sizeof(t->title), (title && title[0]) ? title : filename);
  safe_copy(t->artist, sizeof(t->artist), (artist && artist[0]) ? artist : "Local MP3");
  t->duration_sec = duration_sec;
  t->favorite = str_in_list(mgr->fav_names, mgr->fav_count, t->filename);

  uint8_t mask = 0;
  for (uint8_t s = 0; s < MUSIC_PLAYLIST_CUSTOM_SLOTS; ++s) {
    if (str_in_list(mgr->custom_entries[s], mgr->custom_entry_count[s], t->filename)) {
      mask |= (uint8_t)(1u << s);
    }
  }
  t->custom_mask = mask;

  mgr->track_count++;
  mgr->shuffle_len = 0;
  mgr->shuffle_pos = 0;
  return (int)idx;
}

void music_mgr_set_order(music_mgr_t* mgr, music_play_order_t order) {
  if (!mgr) return;
  if ((int)order < 0 || order >= ORDER_COUNT) order = ORDER_SEQ_LOOP;
  mgr->order = order;
  if (order == ORDER_SHUFFLE) {
    int cur_view = (mgr->current_store_idx >= 0)
                       ? music_mgr_view_index_of_store(mgr, (uint16_t)mgr->current_store_idx)
                       : -1;
    rebuild_shuffle_bag(mgr, -1);
    if (cur_view >= 0) {
      sync_shuffle_pos_to_view(mgr, cur_view);
    }
  }
}

music_play_order_t music_mgr_cycle_order(music_mgr_t* mgr) {
  if (!mgr) return ORDER_SEQ_LOOP;
  music_play_order_t next = music_play_order_cycle(mgr->order);
  music_mgr_set_order(mgr, next);
  return next;
}

void music_mgr_set_playlist(music_mgr_t* mgr, music_playlist_id_t pl) {
  if (!mgr) return;
  if ((int)pl < 0 || pl >= PLAYLIST_ID_COUNT) pl = PLAYLIST_ALL;
  if (mgr->active_playlist != pl) {
    mgr->active_playlist = pl;
    mgr->shuffle_len = 0;
    mgr->shuffle_pos = 0;
  }
}

void music_mgr_set_custom_slot(music_mgr_t* mgr, uint8_t slot, const char* opt_name) {
  if (!mgr || slot >= MUSIC_PLAYLIST_CUSTOM_SLOTS) return;
  if (mgr->active_custom_slot != slot) {
    mgr->active_custom_slot = slot;
    if (mgr->active_playlist == PLAYLIST_CUSTOM) {
      mgr->shuffle_len = 0;
      mgr->shuffle_pos = 0;
    }
  }
  if (opt_name && opt_name[0]) {
    safe_copy(mgr->custom_names[slot], MUSIC_CUSTOM_NAME_MAX, opt_name);
  }
}

bool music_mgr_toggle_favorite(music_mgr_t* mgr, uint16_t store_idx) {
  if (!mgr || store_idx >= mgr->track_count) return false;
  music_track_meta_t* t = &mgr->tracks[store_idx];
  t->favorite = !t->favorite;
  if (t->favorite) {
    list_add_name(mgr->fav_names, &mgr->fav_count, t->filename);
  } else {
    list_remove_name(mgr->fav_names, &mgr->fav_count, t->filename);
  }
  if (mgr->active_playlist == PLAYLIST_FAVORITES) {
    mgr->shuffle_len = 0;
    mgr->shuffle_pos = 0;
  }
  return t->favorite;
}

bool music_mgr_is_favorite(const music_mgr_t* mgr, uint16_t store_idx) {
  if (!mgr || store_idx >= mgr->track_count) return false;
  return mgr->tracks[store_idx].favorite;
}

uint16_t music_mgr_favorite_count(const music_mgr_t* mgr) {
  if (!mgr) return 0;
  uint16_t c = 0;
  for (uint16_t i = 0; i < mgr->track_count; ++i) {
    if (mgr->tracks[i].favorite) c++;
  }
  return c;
}

bool music_mgr_toggle_track_custom(music_mgr_t* mgr, uint16_t store_idx, uint8_t slot) {
  if (!mgr || store_idx >= mgr->track_count || slot >= MUSIC_PLAYLIST_CUSTOM_SLOTS) {
    return false;
  }
  music_track_meta_t* t = &mgr->tracks[store_idx];
  const uint8_t bit = (uint8_t)(1u << slot);
  const bool now_in = (t->custom_mask & bit) == 0;
  if (now_in) {
    t->custom_mask |= bit;
    list_add_name(mgr->custom_entries[slot], &mgr->custom_entry_count[slot], t->filename);
  } else {
    t->custom_mask &= (uint8_t)~bit;
    list_remove_name(mgr->custom_entries[slot], &mgr->custom_entry_count[slot], t->filename);
  }
  if (mgr->active_playlist == PLAYLIST_CUSTOM && mgr->active_custom_slot == slot) {
    mgr->shuffle_len = 0;
    mgr->shuffle_pos = 0;
  }
  return now_in;
}

uint16_t music_mgr_view_count(const music_mgr_t* mgr) {
  if (!mgr) return 0;
  uint16_t c = 0;
  for (uint16_t i = 0; i < mgr->track_count; ++i) {
    if (track_matches_playlist(mgr, i, mgr->active_playlist)) c++;
  }
  return c;
}

int music_mgr_view_store_index(const music_mgr_t* mgr, uint16_t view_idx) {
  if (!mgr) return -1;
  uint16_t v = 0;
  for (uint16_t i = 0; i < mgr->track_count; ++i) {
    if (!track_matches_playlist(mgr, i, mgr->active_playlist)) continue;
    if (v == view_idx) return (int)i;
    v++;
  }
  return -1;
}

int music_mgr_view_index_of_store(const music_mgr_t* mgr, uint16_t store_idx) {
  if (!mgr || store_idx >= mgr->track_count) return -1;
  uint16_t v = 0;
  for (uint16_t i = 0; i < mgr->track_count; ++i) {
    if (!track_matches_playlist(mgr, i, mgr->active_playlist)) continue;
    if (i == store_idx) return (int)v;
    v++;
  }
  return -1;
}

int music_mgr_select_view_index(music_mgr_t* mgr, uint16_t view_idx) {
  if (!mgr) return -1;
  int store_idx = music_mgr_view_store_index(mgr, view_idx);
  if (store_idx < 0) return -1;
  mgr->current_store_idx = (int16_t)store_idx;
  if (mgr->order == ORDER_SHUFFLE) {
    sync_shuffle_pos_to_view(mgr, (int)view_idx);
  }
  return store_idx;
}

int music_mgr_select_store_index(music_mgr_t* mgr, uint16_t store_idx) {
  if (!mgr || store_idx >= mgr->track_count) return -1;
  mgr->current_store_idx = (int16_t)store_idx;
  if (mgr->order == ORDER_SHUFFLE) {
    int v = music_mgr_view_index_of_store(mgr, store_idx);
    if (v >= 0) sync_shuffle_pos_to_view(mgr, v);
  }
  return (int)store_idx;
}

int music_mgr_next(music_mgr_t* mgr, bool auto_finished) {
  if (!mgr) return -1;
  const uint16_t n = music_mgr_view_count(mgr);
  if (n == 0) return -1;

  int cur_view = (mgr->current_store_idx >= 0)
                     ? music_mgr_view_index_of_store(mgr, (uint16_t)mgr->current_store_idx)
                     : -1;

  if (mgr->order == ORDER_SINGLE_LOOP && auto_finished) {
    if (cur_view >= 0) {
      return (int)mgr->current_store_idx;
    }
    return music_mgr_select_view_index(mgr, 0);
  }

  if (mgr->order == ORDER_SHUFFLE) {
    if (mgr->shuffle_len != n) {
      rebuild_shuffle_bag(mgr, cur_view);
      uint16_t target_view = mgr->shuffle_bag[0];
      mgr->shuffle_pos = 0;
      int store_idx = music_mgr_view_store_index(mgr, target_view);
      mgr->current_store_idx = (int16_t)store_idx;
      return store_idx;
    }
    if (cur_view < 0) {
      uint16_t target_view = mgr->shuffle_bag[0];
      mgr->shuffle_pos = 0;
      int store_idx = music_mgr_view_store_index(mgr, target_view);
      mgr->current_store_idx = (int16_t)store_idx;
      return store_idx;
    }
    uint16_t next_pos = (uint16_t)(mgr->shuffle_pos + 1u);
    if (next_pos >= mgr->shuffle_len) {
      rebuild_shuffle_bag(mgr, cur_view);
      next_pos = 0;
    }
    mgr->shuffle_pos = next_pos;
    uint16_t target_view = mgr->shuffle_bag[next_pos];
    int store_idx = music_mgr_view_store_index(mgr, target_view);
    mgr->current_store_idx = (int16_t)store_idx;
    return store_idx;
  }

  /* ORDER_SEQ_LOOP 或手动点击下一首的 ORDER_SINGLE_LOOP */
  uint16_t next_view = (cur_view >= 0) ? (uint16_t)(((uint16_t)cur_view + 1u) % n) : 0u;
  return music_mgr_select_view_index(mgr, next_view);
}

int music_mgr_prev(music_mgr_t* mgr) {
  if (!mgr) return -1;
  const uint16_t n = music_mgr_view_count(mgr);
  if (n == 0) return -1;

  int cur_view = (mgr->current_store_idx >= 0)
                     ? music_mgr_view_index_of_store(mgr, (uint16_t)mgr->current_store_idx)
                     : -1;

  if (mgr->order == ORDER_SHUFFLE) {
    if (mgr->shuffle_len != n) {
      rebuild_shuffle_bag(mgr, cur_view);
      mgr->shuffle_pos = 0;
    } else if (cur_view >= 0) {
      if (mgr->shuffle_pos > 0) {
        mgr->shuffle_pos--;
      } else {
        mgr->shuffle_pos = (uint16_t)(mgr->shuffle_len - 1u);
        if (n >= 2 && (int)mgr->shuffle_bag[mgr->shuffle_pos] == cur_view) {
          mgr->shuffle_pos = (uint16_t)((mgr->shuffle_pos > 0) ? (mgr->shuffle_pos - 1u) : 0u);
        }
      }
    } else {
      mgr->shuffle_pos = (uint16_t)(mgr->shuffle_len - 1u);
    }
    uint16_t target_view = mgr->shuffle_bag[mgr->shuffle_pos];
    int store_idx = music_mgr_view_store_index(mgr, target_view);
    mgr->current_store_idx = (int16_t)store_idx;
    return store_idx;
  }

  uint16_t prev_view = (cur_view >= 0)
                           ? (uint16_t)((cur_view == 0) ? (n - 1u) : (uint16_t)(cur_view - 1))
                           : (uint16_t)(n - 1u);
  return music_mgr_select_view_index(mgr, prev_view);
}

/* ---- 紧凑文本持久化 ---- */

static bool append_str(char* out, size_t cap, size_t* pos, const char* s) {
  if (!s) return true;
  const size_t slen = strlen(s);
  if (*pos + slen >= cap) return false;
  memcpy(out + *pos, s, slen);
  *pos += slen;
  out[*pos] = '\0';
  return true;
}

static bool append_uint(char* out, size_t cap, size_t* pos, uint32_t v) {
  char tmp[16];
  int n = snprintf(tmp, sizeof(tmp), "%u", (unsigned)v);
  if (n <= 0) return false;
  return append_str(out, cap, pos, tmp);
}

static bool has_line_break(const char* s) {
  if (!s) return false;
  for (; *s; ++s) {
    if (*s == '\n' || *s == '\r') return true;
  }
  return false;
}

size_t music_mgr_export_prefs(const music_mgr_t* mgr, char* out, size_t cap) {
  if (!mgr || !out || cap < 2) return 0;
  size_t pos = 0;
  out[0] = '\0';

  if (!append_str(out, cap, &pos, "ORD=") ||
      !append_uint(out, cap, &pos, (uint32_t)mgr->order) ||
      !append_str(out, cap, &pos, "\tPL=") ||
      !append_uint(out, cap, &pos, (uint32_t)mgr->active_playlist) ||
      !append_str(out, cap, &pos, "\tCS=") ||
      !append_uint(out, cap, &pos, (uint32_t)mgr->active_custom_slot) ||
      !append_str(out, cap, &pos, "\n")) {
    return pos;
  }

  for (uint8_t s = 0; s < MUSIC_PLAYLIST_CUSTOM_SLOTS; ++s) {
    if (mgr->custom_names[s][0] && !has_line_break(mgr->custom_names[s])) {
      if (!append_str(out, cap, &pos, "CN") ||
          !append_uint(out, cap, &pos, (uint32_t)s) ||
          !append_str(out, cap, &pos, "=") ||
          !append_str(out, cap, &pos, mgr->custom_names[s]) ||
          !append_str(out, cap, &pos, "\n")) {
        return pos;
      }
    }
  }

  for (uint16_t i = 0; i < mgr->fav_count; ++i) {
    if (!mgr->fav_names[i][0] || has_line_break(mgr->fav_names[i])) continue;
    if (!append_str(out, cap, &pos, "FAV=") ||
        !append_str(out, cap, &pos, mgr->fav_names[i]) ||
        !append_str(out, cap, &pos, "\n")) {
      return pos;
    }
  }

  for (uint8_t s = 0; s < MUSIC_PLAYLIST_CUSTOM_SLOTS; ++s) {
    for (uint16_t i = 0; i < mgr->custom_entry_count[s]; ++i) {
      const char* name = mgr->custom_entries[s][i];
      if (!name[0] || has_line_break(name)) continue;
      if (!append_str(out, cap, &pos, "C") ||
          !append_uint(out, cap, &pos, (uint32_t)s) ||
          !append_str(out, cap, &pos, "=") ||
          !append_str(out, cap, &pos, name) ||
          !append_str(out, cap, &pos, "\n")) {
        return pos;
      }
    }
  }
  return pos;
}

static bool parse_uint_after(const char* s, const char* key, uint32_t* out_val) {
  const char* p = strstr(s, key);
  if (!p) return false;
  p += strlen(key);
  if (*p < '0' || *p > '9') return false;
  char* endp = NULL;
  unsigned long v = strtoul(p, &endp, 10);
  if (endp == p) return false;
  *out_val = (uint32_t)v;
  return true;
}

bool music_mgr_import_prefs(music_mgr_t* mgr, const char* data, size_t len) {
  if (!mgr || !data) return false;

  mgr->fav_count = 0;
  memset(mgr->fav_names, 0, sizeof(mgr->fav_names));
  memset(mgr->custom_entry_count, 0, sizeof(mgr->custom_entry_count));
  memset(mgr->custom_entries, 0, sizeof(mgr->custom_entries));

  size_t pos = 0;
  /* 跳过 UTF-8 BOM */
  if (len >= 3 && (unsigned char)data[0] == 0xEF &&
      (unsigned char)data[1] == 0xBB && (unsigned char)data[2] == 0xBF) {
    pos = 3;
  }

  char line[160];
  while (pos < len) {
    size_t nl = pos;
    while (nl < len && data[nl] != '\n' && data[nl] != '\r') {
      ++nl;
    }
    size_t l = nl - pos;
    if (l >= sizeof(line)) l = sizeof(line) - 1;
    memcpy(line, data + pos, l);
    line[l] = '\0';

    pos = nl;
    while (pos < len && (data[pos] == '\n' || data[pos] == '\r')) ++pos;

    if (line[0] == '\0') continue;

    if (strncmp(line, "ORD=", 4) == 0) {
      uint32_t v = 0;
      if (parse_uint_after(line, "ORD=", &v) && v < ORDER_COUNT) {
        mgr->order = (music_play_order_t)v;
      }
      if (parse_uint_after(line, "PL=", &v) && v < PLAYLIST_ID_COUNT) {
        mgr->active_playlist = (music_playlist_id_t)v;
      }
      if (parse_uint_after(line, "CS=", &v) && v < MUSIC_PLAYLIST_CUSTOM_SLOTS) {
        mgr->active_custom_slot = (uint8_t)v;
      }
    } else if (strncmp(line, "FAV=", 4) == 0) {
      if (line[4] != '\0') {
        list_add_name(mgr->fav_names, &mgr->fav_count, line + 4);
      }
    } else if (line[0] == 'C' && line[1] == 'N' &&
               line[2] >= '0' && line[2] < '0' + MUSIC_PLAYLIST_CUSTOM_SLOTS &&
               line[3] == '=') {
      uint8_t slot = (uint8_t)(line[2] - '0');
      if (line[4] != '\0') {
        safe_copy(mgr->custom_names[slot], MUSIC_CUSTOM_NAME_MAX, line + 4);
      }
    } else if (line[0] == 'C' &&
               line[1] >= '0' && line[1] < '0' + MUSIC_PLAYLIST_CUSTOM_SLOTS &&
               line[2] == '=') {
      uint8_t slot = (uint8_t)(line[1] - '0');
      if (line[3] != '\0') {
        list_add_name(mgr->custom_entries[slot], &mgr->custom_entry_count[slot], line + 3);
      }
    }
  }

  apply_saved_flags_to_tracks(mgr);
  mgr->shuffle_len = 0;
  mgr->shuffle_pos = 0;
  return true;
}

bool music_mgr_save_prefs_file(const music_mgr_t* mgr, const char* path) {
  if (!mgr || !path || !path[0]) return false;
  constexpr size_t kPrefsBufSize = 8192u;
  char* buf = alloc_prefs_io_buf(kPrefsBufSize);
  if (!buf) return false;
  size_t len = music_mgr_export_prefs(mgr, buf, kPrefsBufSize);
  if (len == 0) {
    free_prefs_io_buf(buf);
    return false;
  }
  FILE* fp = fopen(path, "wb");
  if (!fp) {
    free_prefs_io_buf(buf);
    return false;
  }
  size_t written = fwrite(buf, 1, len, fp);
  fclose(fp);
  free_prefs_io_buf(buf);
  return written == len;
}

bool music_mgr_load_prefs_file(music_mgr_t* mgr, const char* path) {
  if (!mgr || !path || !path[0]) return false;
  FILE* fp = fopen(path, "rb");
  if (!fp) return false;
  constexpr size_t kPrefsBufSize = 8192u;
  char* buf = alloc_prefs_io_buf(kPrefsBufSize);
  if (!buf) {
    fclose(fp);
    return false;
  }
  size_t n = fread(buf, 1, kPrefsBufSize - 1u, fp);
  fclose(fp);
  buf[n] = '\0';
  const bool ok = music_mgr_import_prefs(mgr, buf, n);
  free_prefs_io_buf(buf);
  return ok;
}

