/**
 * @file test_boot_select.cpp
 * @brief boot_select_core 宿主机单元测试（开机自启策略 + 启动黑名单）。
 */
#include <cstdio>
#include <cstring>
#include "boot_select_core.h"

using namespace bootsel;

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static AppMeta mk(const char* id, bool installed = true, bool crashed = false,
                  bool boot = false, uint16_t prio = 0, uint32_t ts = 0,
                  bool blocked = false) {
  AppMeta a;
  memset(&a, 0, sizeof(a));
  strncpy(a.app_id, id, APP_ID_MAX - 1);
  a.installed = installed;
  a.crashed = crashed;
  a.boot_blocked = blocked;
  a.boot_wanted = boot;
  a.boot_priority = prio;
  a.last_active_ts = ts;
  return a;
}

int main() {
  printf("=== boot_select_core 单元测试 ===\n\n");

  /* ---------- 1. 空输入 ---------- */
  printf("[1] 空输入与非法入参\n");
  {
    SelectResult r = select_boot_app(nullptr, 0, nullptr, 0);
    check(!r.ok && r.reason == Reason::NONE_INSTALLED, "nullptr 列表 -> NONE_INSTALLED");
    AppMeta a[1] = { mk("x") };
    r = select_boot_app(a, 0, nullptr, 0);
    check(!r.ok && r.reason == Reason::NONE_INSTALLED, "n=0 -> NONE_INSTALLED");
  }

  /* ---------- 2. 只在已安装且未崩溃中选 ---------- */
  printf("\n[2] 已安装 / 未崩溃过滤\n");
  {
    AppMeta a[3] = { mk("notinst", false, false, true, 9, 100),
                     mk("crashed", true, true, true, 8, 90),
                     mk("good",    true, false, true, 1, 10) };
    SelectResult r = select_boot_app(a, 3, nullptr, 0);
    check(r.ok && strcmp(r.app_id, "good") == 0, "跳过未安装与已崩溃，选 good");
  }
  {
    AppMeta a[2] = { mk("notinst", false), mk("crashed", true, true) };
    SelectResult r = select_boot_app(a, 2, nullptr, 0);
    check(!r.ok && r.reason == Reason::NONE_ELIGIBLE, "全不合格 -> NONE_ELIGIBLE");
  }
  {
    AppMeta a[1] = { mk("") };
    a[0].installed = true;
    SelectResult r = select_boot_app(a, 1, nullptr, 0);
    check(!r.ok, "空 app_id 不入候选");
  }

  /* ---------- 3. boot 标记优先于一切 ---------- */
  printf("\n[3] boot_wanted 优先\n");
  {
    AppMeta a[3] = { mk("recent",  true, false, false, 0, 999),   /* 最近活跃但无 boot */
                     mk("booted",  true, false, true,  0, 1),     /* 有 boot，时间很早 */
                     mk("other",   true, false, false, 0, 500) };
    SelectResult r = select_boot_app(a, 3, nullptr, 0);
    check(r.ok && strcmp(r.app_id, "booted") == 0, "有 boot 标记者胜过更近的活跃者");
    check(r.reason == Reason::OK, "reason=OK（走了 boot 分支）");
  }

  /* ---------- 4. 同级 boot 按 priority 降序 ---------- */
  printf("\n[4] boot_priority 降序\n");
  {
    AppMeta a[3] = { mk("p1", true, false, true, 1, 10),
                     mk("p9", true, false, true, 9, 1),
                     mk("p5", true, false, true, 5, 100) };
    SelectResult r = select_boot_app(a, 3, nullptr, 0);
    check(r.ok && strcmp(r.app_id, "p9") == 0, "priority 最大者胜出");
    check(r.priority == 9, "回传 priority 正确");
  }

  /* ---------- 5. 同 priority 按最近活跃 ---------- */
  printf("\n[5] last_active_ts 降序（同 priority）\n");
  {
    AppMeta a[3] = { mk("old", true, false, true, 3, 10),
                     mk("new", true, false, true, 3, 900),
                     mk("mid", true, false, true, 3, 500) };
    SelectResult r = select_boot_app(a, 3, nullptr, 0);
    check(r.ok && strcmp(r.app_id, "new") == 0, "时间最新者胜出");
    check(r.ts == 900, "回传 ts 正确");
  }

  /* ---------- 6. 无 boot 标记 -> 回退到最近活跃 ---------- */
  printf("\n[6] 无 boot 标记的回退\n");
  {
    AppMeta a[3] = { mk("a1", true, false, false, 0, 10),
                     mk("a2", true, false, false, 0, 800),
                     mk("a3", true, false, false, 0, 300) };
    SelectResult r = select_boot_app(a, 3, nullptr, 0);
    check(r.ok && strcmp(r.app_id, "a2") == 0, "回退选最近活跃 a2");
    check(r.reason == Reason::NONE_BOOT_WANTED_FALLBACK_USED, "reason 标为回退");
  }
  {
    AppMeta a[2] = { mk("x", true, false, false, 5, 1), mk("y", true, false, false, 2, 1) };
    SelectResult r = select_boot_app(a, 2, nullptr, 0);
    check(r.ok && strcmp(r.app_id, "x") == 0, "回退时也按 priority 优先");
  }

  /* ---------- 7. 黑名单：开机崩溃循环防护 ---------- */
  printf("\n[7] 启动黑名单（防开机崩溃循环）\n");
  {
    AppMeta a[2] = { mk("bad", true, false, true, 9, 100), mk("ok", true, false, true, 1, 1) };
    const char* bl[1] = { "bad" };
    SelectResult r = select_boot_app(a, 2, bl, 1);
    check(r.ok && strcmp(r.app_id, "ok") == 0, "黑名单命中者被跳过");
  }
  {
    AppMeta a[1] = { mk("bad", true, false, true, 9, 100) };
    const char* bl[1] = { "bad" };
    SelectResult r = select_boot_app(a, 1, bl, 1);
    check(!r.ok && r.reason == Reason::NONE_ELIGIBLE, "全被黑名单挡掉 -> NONE_ELIGIBLE");
  }
  {
    AppMeta a[1] = { mk("solo", true, false, true, 1, 1) };
    const char* bl[1] = { "other" };
    SelectResult r = select_boot_app(a, 1, bl, 1);
    check(r.ok && strcmp(r.app_id, "solo") == 0, "未命中的黑名单不影响选择");
  }
  check(is_blacklisted("a", nullptr, 0) == false, "is_blacklisted：nullptr 安全");
  check(is_blacklisted("a", (const char*[]){ "a" }, 1) == true, "is_blacklisted：命中");

  /* ---------- 8. 黑名单结构（LRU） ---------- */
  printf("\n[8] 黑名单 LRU 维护\n");
  {
    Blacklist b;
    blacklist_clear(b);
    check(b.count == 0, "clear 后为空");
    check(blacklist_add(b, "a1") == true, "新增 a1 -> true");
    check(blacklist_add(b, "a2") == true, "新增 a2 -> true");
    check(b.count == 2 && strcmp(b.ids[0], "a2") == 0, "最新加入排在最前");
    check(blacklist_add(b, "a1") == false, "重复加入 -> false（仅前移）");
    check(strcmp(b.ids[0], "a1") == 0 && b.count == 2, "重复项被前移，计数不变");
  }
  {
    Blacklist b;
    blacklist_clear(b);
    for (int i = 0; i < (int)BOOT_BLACKLIST_MAX + 2; ++i) {
      char id[8]; snprintf(id, sizeof(id), "app%d", i);
      blacklist_add(b, id);
    }
    check(b.count == BOOT_BLACKLIST_MAX, "超过容量后计数封顶");
    check(strcmp(b.ids[0], "app5") == 0, "最新者在最前（app5）");
    bool hasOldest = false;
    for (uint8_t i = 0; i < b.count; ++i) if (strcmp(b.ids[i], "app0") == 0) hasOldest = true;
    check(!hasOldest, "最旧者已被淘汰（app0 不在了）");
  }
  {
    Blacklist b;
    blacklist_clear(b);
    blacklist_add(b, "a");
    blacklist_add(b, "b");
    const char* view[4];
    size_t k = blacklist_view(b, view, 4);
    check(k == 2, "blacklist_view 返回 2 条");
    check(strcmp(view[0], "b") == 0 && strcmp(view[1], "a") == 0, "视图顺序 = 最新在前");
    check(blacklist_add(b, "") == false, "空 id 不入黑名单");
    check(blacklist_add(b, nullptr) == false, "nullptr 不入黑名单");
  }
  {
    Blacklist b;
    blacklist_clear(b);
    AppMeta a[1] = { mk("only", true, false, true, 1, 1) };
    blacklist_add(b, "only");
    const char* view[BOOT_BLACKLIST_MAX];
    size_t k = blacklist_view(b, view, BOOT_BLACKLIST_MAX);
    SelectResult r = select_boot_app(a, 1, view, k);
    check(!r.ok, "黑名单与选择联动：唯一的 app 被挡 -> 不启动");
  }

  /* ---------- 9. 真实场景：崩溃回滚后重启不再选它 ---------- */
  printf("\n[9] 端到端场景：开机崩溃 -> 黑名单 -> 回退\n");
  {
    AppMeta apps[2] = { mk("risky", true, false, true, 5, 200),
                        mk("safe",  true, false, true, 1, 100) };
    /* 第一次开机：选了 risky，它崩了 */
    SelectResult r1 = select_boot_app(apps, 2, nullptr, 0);
    check(r1.ok && strcmp(r1.app_id, "risky") == 0, "首次开机选 risky");
    /* 记入黑名单后重启 */
    Blacklist b; blacklist_clear(b);
    blacklist_add(b, r1.app_id);
    const char* view[BOOT_BLACKLIST_MAX];
    size_t k = blacklist_view(b, view, BOOT_BLACKLIST_MAX);
    SelectResult r2 = select_boot_app(apps, 2, view, k);
    check(r2.ok && strcmp(r2.app_id, "safe") == 0, "重启后跳过 risky，选 safe（不再崩溃循环）");
  }

  /* ---------- 10. MIG(ML-0269)：持久化禁令 ----------
   * 这组守的是一个**跨重启**的崩溃循环。内存黑名单（上面第 9 组）只能防同一次
   * 开机内的重试；真机上设备一重启，黑名单就没了，于是那个**没有可运行版本**的
   * 应用会被反复选中、反复失败。 */
  printf("\n[10] 持久化禁令（跨重启）\n");
  {
    /* 被挡的应用**即使优先级最高、且带 boot 标记**也不能被选中 */
    AppMeta apps[2] = { mk("broken", true, false, true, 9, 500, /*blocked=*/true),
                        mk("good",   true, false, true, 1, 100) };
    SelectResult r = select_boot_app(apps, 2, nullptr, 0);
    check(r.ok && strcmp(r.app_id, "good") == 0,
          "被持久化挡住的应用即使优先级最高也不选");

    /* 全部被挡：必须是 ALL_BOOT_BLOCKED，而不是含糊的 NONE_ELIGIBLE。
     * 两者要用户做的事不同（解挡/重装 vs 重装），日志里必须能分辨。 */
    AppMeta only_blocked[1] = { mk("b1", true, false, true, 1, 1, /*blocked=*/true) };
    SelectResult rb = select_boot_app(only_blocked, 1, nullptr, 0);
    check(!rb.ok && rb.reason == Reason::ALL_BOOT_BLOCKED,
          "全被挡 -> reason=ALL_BOOT_BLOCKED（与 NONE_ELIGIBLE 区分开）");
    check(strcmp(reason_name(Reason::ALL_BOOT_BLOCKED), "ALL_BOOT_BLOCKED") == 0,
          "reason_name 可读");

    /* 对照：谁都没被挡、但全崩过 -> NONE_ELIGIBLE（不是 ALL_BOOT_BLOCKED） */
    AppMeta all_crashed[1] = { mk("c1", true, /*crashed=*/true) };
    SelectResult rc = select_boot_app(all_crashed, 1, nullptr, 0);
    check(!rc.ok && rc.reason == Reason::NONE_ELIGIBLE,
          "全崩过（未被禁令挡）-> NONE_ELIGIBLE");

    /* 已挡 + 崩溃 双标记：仍不选，且原因归类为"被挡" */
    AppMeta both[1] = { mk("d1", true, true, true, 1, 1, true) };
    SelectResult rd = select_boot_app(both, 1, nullptr, 0);
    check(!rd.ok, "同时 crashed + boot_blocked -> 不选");

    /* 解挡之后（blocked=false）应恢复为可选中 —— 这就是"自动恢复/用户解挡"
     * 之后必须真的能跑起来，否则解挡只是改了个字段。 */
    AppMeta after_unblock[1] = { mk("e1", true, false, true, 1, 1, /*blocked=*/false) };
    SelectResult ru = select_boot_app(after_unblock, 1, nullptr, 0);
    check(ru.ok && strcmp(ru.app_id, "e1") == 0, "解挡后可被选中");

    /* 内存黑名单与持久化禁令**都要**生效，但**分类不同**：
     * 黑名单是本次开机的临时护栏 ⇒ 仍报 NONE_ELIGIBLE（下次开机自然重试）；
     * 持久化禁令才是"需要人工介入" ⇒ 报 ALL_BOOT_BLOCKED。
     * 第一版实现把两者合并计数，既有测试 `全被黑名单挡掉 -> NONE_ELIGIBLE`
     * 立刻变红 —— 而那条测试是对的。 */
    AppMeta bl_only[1] = { mk("f1", true, false, true, 1, 1, false) };
    Blacklist b; blacklist_clear(b);
    blacklist_add(b, "f1");
    const char* view[BOOT_BLACKLIST_MAX];
    size_t k = blacklist_view(b, view, BOOT_BLACKLIST_MAX);
    SelectResult rf = select_boot_app(bl_only, 1, view, k);
    check(!rf.ok && rf.reason == Reason::NONE_ELIGIBLE,
          "仅内存黑名单挡住 -> NONE_ELIGIBLE（不是 ALL_BOOT_BLOCKED）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
