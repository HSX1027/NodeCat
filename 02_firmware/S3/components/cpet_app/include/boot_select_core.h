/**
 * @file boot_select_core.h
 * @brief 开机自启选择策略（**纯逻辑**，无 ESP-IDF / 无文件系统依赖，可宿主单元测试）。
 *
 * 背景（草稿区缺口）
 *   程序能装进 LittleFS、也能从串口 REPL 手动 RUN，但**没有任何"开机自动跑"**的调度，
 *   而"软件生命周期管理"要求掉电续跑。
 *   本模块补上"开机选谁跑"的**决策部分**；真正启动的编排在 main 里（薄层）。
 *
 * ⚠️ MIG(ML-0263) 更正：那段编排**不再**是同步的 `run_active`，而是
 *   `program_store.launch()` 点火 + `cpet_app_tick()` 里的切片 `tick()`。
 *   本模块的输入因此多了一条**真实信号**：`last_active_ts` 现在真的会被写
 *   （`ProgramStore::record_success`；此前全树无人写它 ⇒ "回退到最近活跃"
 *   一直在拿恒 0 比较，等价于"按 manifest 键序取第一个"，那条策略等于没生效）。
 *
 * 策略（按顺序，越靠前优先级越高）
 *   1. 只考虑 `installed == true && crashed == false` 的应用；
 *   2. 显式声明 `boot_wanted == true` 的应用优先；
 *   3. 其中按 `boot_priority` 降序；
 *   4. 再按 `last_active_ts` 降序（最近活跃者优先）；
 *   5. 若无 `boot_wanted`，则回退到最近活跃的合格应用（"上次在用"续跑）；
 *   6. 若提供了启动黑名单（上次开机跑它就崩了），命中者一律跳过，避免**开机崩溃循环**。
 *
 * 之所以把策略独立出来：这是"软件生命周期管理"里唯一会**反复变化**的部分
 * （将来可能加超时、加时段规则、加用户偏好），必须能在 PC 上被穷举测试。
 */
#ifndef BOOT_SELECT_CORE_H
#define BOOT_SELECT_CORE_H

#include <stdint.h>
#include <stddef.h>

namespace bootsel {

/* 应用 id 的最大长度（含结尾 0）。与 SandboxVM::Program::app_id[24] 对齐。 */
static constexpr size_t APP_ID_MAX = 24;

enum class Reason : uint8_t {
  OK = 0,
  NONE_INSTALLED,     /* 一个都没装 */
  NONE_ELIGIBLE,      /* 装了，但全部不合格（崩过 / 无名 / 装在但无版本） */
  NONE_BOOT_WANTED_FALLBACK_USED,  /* 无 boot 标记，用了最近活跃回退（成功） */
  /* MIG(ML-0269)：装了、也没崩，但**被持久化地挡在开机自启之外**。
   * 与 NONE_ELIGIBLE 分开的理由是"用户要做的事不同"：
   *   NONE_ELIGIBLE    = 这批程序都不能跑（需要重装）
   *   ALL_BOOT_BLOCKED = 程序本身没问题，只是上次崩过被挡了（解挡或重装新版即可）
   * 原来这两条走同一个分支 —— 源码里写成 `(eligible == 0) ? X : X`，
   * **两个分支一模一样**，于是日志永远看不出是哪种。 */
  ALL_BOOT_BLOCKED,
  BAD_ARGS            /* 入参非法（空指针 / 容量不足） */
};

const char* reason_name(Reason r);

/* 调用方提供的应用元数据（从 manifest 读出后填入，本模块不碰存储） */
struct AppMeta {
  char     app_id[APP_ID_MAX];
  bool     installed;
  bool     crashed;
  /* MIG(ML-0269)：**持久化**的开机自启禁令。
   * 为什么需要它（实测缺口）：崩溃回滚会把 active 切回 prev，而首次安装崩溃时
   * prev = -1 ⇒ active 变成 -1 ⇒ 这个 app **再也没有可运行的版本**，
   * 却仍带着 boot 标记留在 manifest 里。而原来的"启动黑名单"只是内存里的
   * 4 项 LRU，**重启即清空** ⇒ 每次开机都重新选中它、再崩一次，永远如此。
   * 现在把禁令写进 manifest（跨重启保留），并提供解挡路径。 */
  bool     boot_blocked;
  bool     boot_wanted;     /* manifest 里的 boot / autostart 标记 */
  uint16_t boot_priority;   /* 越大越先跑；默认 0 */
  uint32_t last_active_ts;  /* 最近一次被激活的时间戳（越大越近） */
};

struct SelectResult {
  Reason   reason;
  bool     ok;                 /* 是否选出了一个应用 */
  char     app_id[APP_ID_MAX]; /* ok=true 时有效 */
  uint16_t priority;
  uint32_t ts;
};

/**
 * @brief 选择开机要自动运行的应用。
 * @param apps        应用列表（顺序无关；本函数自己排序比较）
 * @param n           列表长度
 * @param blacklist   启动黑名单（app_id 列表）；命中则跳过。可为 nullptr
 * @param blacklist_n 黑名单长度
 * @return SelectResult
 */
SelectResult select_boot_app(const AppMeta* apps, size_t n,
                             const char* const* blacklist, size_t blacklist_n);

/** 是否在黑名单中。 */
bool is_blacklisted(const char* app_id, const char* const* blacklist, size_t blacklist_n);

/* ---------------- 黑名单维护（环形，最近 N 个）---------------- */
static constexpr size_t BOOT_BLACKLIST_MAX = 4;

struct Blacklist {
  char     ids[BOOT_BLACKLIST_MAX][APP_ID_MAX];
  uint8_t  count;
};

void blacklist_clear(Blacklist& b);

/**
 * @brief 记入一次"开机就跑挂了"的应用。
 * 已存在则前移（LRU）；满则淘汰最旧的一条。
 * @return true = 新加入；false = 已存在（仅前移）
 */
bool blacklist_add(Blacklist& b, const char* app_id);

/** 取出为 select_boot_app 可用的指针数组视图。 */
size_t blacklist_view(const Blacklist& b, const char** out, size_t cap);

}  /* namespace bootsel */

#endif  /* BOOT_SELECT_CORE_H */
