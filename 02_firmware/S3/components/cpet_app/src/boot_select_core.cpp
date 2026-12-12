/**
 * @file boot_select_core.cpp
 * @brief 开机自启选择策略实现（纯逻辑，零 I/O）。
 */
#include "boot_select_core.h"
#include <string.h>

namespace bootsel {

const char* reason_name(Reason r) {
  switch (r) {
    case Reason::OK:                              return "OK";
    case Reason::NONE_INSTALLED:                  return "NONE_INSTALLED";
    case Reason::NONE_ELIGIBLE:                   return "NONE_ELIGIBLE";
    case Reason::NONE_BOOT_WANTED_FALLBACK_USED:  return "FALLBACK_LAST_ACTIVE";
    case Reason::ALL_BOOT_BLOCKED:                return "ALL_BOOT_BLOCKED";
    case Reason::BAD_ARGS:                        return "BAD_ARGS";
    default:                                      return "?";
  }
}

static bool id_eq(const char* a, const char* b) {
  if (!a || !b) return false;
  return strcmp(a, b) == 0;
}

bool is_blacklisted(const char* app_id, const char* const* blacklist, size_t blacklist_n) {
  if (!app_id || !blacklist) return false;
  for (size_t i = 0; i < blacklist_n; ++i) {
    if (blacklist[i] && id_eq(app_id, blacklist[i])) return true;
  }
  return false;
}

/* 候选比较：boot_wanted 优先 → boot_priority 降序 → last_active_ts 降序。
 * 返回 true 表示 a 比 b 更该先跑。 */
static bool better(const AppMeta& a, const AppMeta& b) {
  if (a.boot_wanted != b.boot_wanted) return a.boot_wanted;
  if (a.boot_priority != b.boot_priority) return a.boot_priority > b.boot_priority;
  if (a.last_active_ts != b.last_active_ts) return a.last_active_ts > b.last_active_ts;
  return false;
}

SelectResult select_boot_app(const AppMeta* apps, size_t n,
                             const char* const* blacklist, size_t blacklist_n) {
  SelectResult r;
  memset(&r, 0, sizeof(r));
  r.reason = Reason::NONE_INSTALLED;

  if (!apps || n == 0) {
    r.reason = (apps == nullptr || n == 0) ? Reason::NONE_INSTALLED : Reason::BAD_ARGS;
    r.ok = false;
    return r;
  }

  const AppMeta* best = nullptr;
  size_t eligible = 0;
  /* MIG(ML-0269)：只统计**持久化**禁令（boot_blocked），不统计内存黑名单。
   *
   * 为什么分开：两者语义不同，用户要做的事也不同 ——
   *   boot_blocked  = 跨重启的事实（这应用回滚后没有可运行版本）⇒ 要解挡或重装
   *   内存黑名单    = 本次开机内的临时护栏（上面刚崩过）⇒ 下次开机自然重试
   * 把黑名单也算进来会把后者误报成"需要人工介入"。这一条是被既有测试
   * `全被黑名单挡掉 -> NONE_ELIGIBLE` 纠正的 —— 我第一版把两者合并计数，
   * 那条测试立刻变红，而它是对的。 */
  size_t blocked = 0;

  for (size_t i = 0; i < n; ++i) {
    const AppMeta& a = apps[i];
    if (!a.installed) continue;
    if (a.crashed) continue;                                   /* 崩过的不自动跑 */
    if (a.app_id[0] == '\0') continue;                          /* 无名不入候选 */
    if (is_blacklisted(a.app_id, blacklist, blacklist_n)) continue;
    if (a.boot_blocked) { ++blocked; continue; }
    ++eligible;
    if (!best || better(a, *best)) best = &a;
  }

  if (!best) {
    /* 有应用被**持久化**挡住 ⇒ 报 ALL_BOOT_BLOCKED（明确指向人工介入）；
     * 否则报 NONE_ELIGIBLE（这批程序都不能跑）。 */
    r.reason = (blocked > 0) ? Reason::ALL_BOOT_BLOCKED : Reason::NONE_ELIGIBLE;
    r.ok = false;
    return r;
  }

  memcpy(r.app_id, best->app_id, APP_ID_MAX);
  r.app_id[APP_ID_MAX - 1] = '\0';
  r.priority = best->boot_priority;
  r.ts       = best->last_active_ts;
  r.ok       = true;
  r.reason   = best->boot_wanted ? Reason::OK
                                 : Reason::NONE_BOOT_WANTED_FALLBACK_USED;
  return r;
}

/* ---------------- 黑名单（LRU） ---------------- */
void blacklist_clear(Blacklist& b) {
  memset(&b, 0, sizeof(b));
}

static int find_index(const Blacklist& b, const char* app_id) {
  for (uint8_t i = 0; i < b.count; ++i) {
    if (id_eq(b.ids[i], app_id)) return (int)i;
  }
  return -1;
}

bool blacklist_add(Blacklist& b, const char* app_id) {
  if (!app_id || app_id[0] == '\0') return false;

  int idx = find_index(b, app_id);
  if (idx == 0) return false;             /* 已在最前，无需变动 */

  if (idx > 0) {
    /* 已存在：前移到 [0]，其余后移 */
    char tmp[APP_ID_MAX];
    memcpy(tmp, b.ids[idx], APP_ID_MAX);
    for (int i = idx; i > 0; --i) memcpy(b.ids[i], b.ids[i - 1], APP_ID_MAX);
    memcpy(b.ids[0], tmp, APP_ID_MAX);
    return false;
  }

  /* 新加入：整体后移一位；满则淘汰最旧 */
  uint8_t newCount = (b.count < BOOT_BLACKLIST_MAX) ? (uint8_t)(b.count + 1) : b.count;
  for (int i = (int)newCount - 1; i > 0; --i) {
    memcpy(b.ids[i], b.ids[i - 1], APP_ID_MAX);
  }
  memset(b.ids[0], 0, APP_ID_MAX);
  strncpy(b.ids[0], app_id, APP_ID_MAX - 1);
  b.count = newCount;
  return true;
}

size_t blacklist_view(const Blacklist& b, const char** out, size_t cap) {
  if (!out || cap == 0) return 0;
  size_t k = 0;
  for (uint8_t i = 0; i < b.count && k < cap; ++i) out[k++] = b.ids[i];
  return k;
}

}  /* namespace bootsel */
