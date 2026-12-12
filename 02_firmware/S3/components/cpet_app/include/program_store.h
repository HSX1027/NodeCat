#ifndef PROGRAM_STORE_H
#define PROGRAM_STORE_H

/**
 * @file program_store.h
 * @brief v2 程序持久化存储 (LittleFS): 版本环 + A/B 原子换装 + 崩溃回滚。
 *
 * 保证:
 *  1. 原子装载: blob 写 tmp -> fsync -> rename; manifest 同法, 失败零写入/保留旧态;
 *  2. 版本环: 每 app 保留最近 MAX_VERSIONS 个版本, 支持回滚;
 *  3. 崩溃回滚: run_active 遇 fault -> 标 crashed -> active 切回 prev 好版本;
 *  4. 断网可用: 全部存 S3 内置 Flash (LittleFS), 不依赖网络/云;
 *  5. 校验: blob 带 CRC32, 读回校验失败视为坏块。
 *
 * 依赖: Arduino FS/LittleFS + ArduinoJson + SandboxVM (仅用于 compile/run, 不耦合存储格式)。
 */

#include <stdint.h>
#include <ArduinoJson.h>
#include "sandbox_vm.h"
#include "hardware_hal.h"

class ProgramStore {
public:
  static constexpr int MAX_VERSIONS = 5;
  static constexpr const char* DIR = "/appstore";
  static constexpr const char* MANIFEST = "/appstore/manifest.json";

  /* ── MIG(ML-0270)：运行配额的类型 ──────────────────────────────────────
   * ⚠️ 定义位置有要求：`install()` 的签名要用它，所以必须排在 install **之前**。
   *    第一版我把它留在下面（与 `launch()` 放一起），于是编译报
   *    "'Limits' does not name a type" —— 类内类型的可见性只看**声明顺序**。 */
  /** 默认上限：1 小时模拟时间 / 5000 片。0 = 该维度不限制。 */
  static constexpr uint32_t DEFAULT_MAX_ELAPSED_MS = 60u * 60u * 1000u;
  static constexpr uint32_t DEFAULT_MAX_TICKS = 5000u;

  struct Limits {
    uint32_t max_elapsed_ms = DEFAULT_MAX_ELAPSED_MS;
    uint32_t max_ticks = DEFAULT_MAX_TICKS;
  };

  /* LittleFS.begin + 建目录。返回 false 表示存储不可用。 */
  bool begin();

  /* 安装: 编译(静态校验) -> 序列化 -> 原子写 blob -> 原子激活。失败零写入。
   *
   * MIG(ML-0286)：`declared` 是**程序自己声明的**运行配额（可为 nullptr）。
   * 它只写进 manifest（元数据），**不进字节码** ⇒ 既有 blob 格式不变。
   * 与 `set_limits()` 的关系：两者写的是同一处，装的时候顺手带上就不用再调一次；
   * 传 nullptr 则**保留**该 app 已有的配额（不会被清掉）。 */
  bool install(const char* app_id, const char* json, size_t len, char* err, size_t elen,
               const Limits* declared = nullptr);

  /* 装载 active 版本字节码。 */
  bool load_active(const char* app_id, SandboxVM::Program& out);

  /* 运行 active 版本; 遇 fault 自动回滚到 prev 并标 crashed。
   * ⚠️ MIG(ML-0263)：这是**一次跑到结束**的同步入口，调用期间主循环全停。
   *    开机自启与 REPL RUN 已改用下面的 launch()/tick() 切片调度；
   *    本函数保留给"必须立刻拿到结果"的场合（以及既有单测）。 */
  SandboxVM::RunResult run_active(const char* app_id, HardwareHal& hal,
                                  uint32_t (*clock)() = nullptr);

  /* ==========================================================================
   * MIG(ML-0263)：**切片调度** —— 让 AI 程序与主循环交替推进
   *
   * 为什么需要它（实测缺口 A2）：`run_active` 一次跑到结束，期间按键/触摸/UI/
   * 音频下行**全停**；程序越长，用户越像"死机"。而 AI 生成的程序形状由提示词
   * 决定，长度不可控。
   *
   * 语义与 run_active **完全一致**（跑完为成功；fault 则回滚 + 记 crashed），
   * 区别只是**把工作拆到多次 tick 里**：每次 tick 只执行 `slice_insns` 条指令，
   * 然后返回，把控制权交还主循环。于是"程序在跑"与"设备能响应"同时成立。
   *
   * ⚠️ 只支持**一个**在跑的程序（单槽）。理由是硬件的真实约束：沙盒的
   *    Resume 约 1.2 KB，而"同时跑两个 AI 程序"既没有产品需求，也会让
   *    主循环预算被两倍占用。要并发就得先有抢占式调度器，那是另一个设计。
   * ========================================================================== */
  static constexpr uint32_t SLICE_INSNS_DEFAULT = 400;

  /* MIG(ML-0265)：连续多少片"模拟时间毫无推进"就判定为死循环。
   * 合法长驻程序每片都会因 WAIT 推进 elapsed_ms，所以永远碰不到这个上限；
   * 紧循环则每片都零推进。取 8 是在"尽快发现死循环"与"允许偶尔一整片
   * 都在做纯计算（例如一段没有 WAIT 的算术）"之间折中。 */
  static constexpr uint16_t STALL_TICKS_LIMIT = 8;

  /* ==========================================================================
   * MIG(ML-0270)：**配额** —— 常驻程序必须能被停下来（L1）
   *
   * 实测缺口：v0.8.2 起"每次让出但永不结束"的常驻程序是**合法**的，而
   * `ProgramStore` 只有**一个**运行槽。于是一个这样的程序会**永久占着它**：
   * 装了第二个应用也跑不起来、只能重启、用户没有任何"停掉它"的手段。
   *
   * 修法不是"禁止常驻"（那会退回 v0.8.1 的处境），而是给它**默认上限**，
   * 并让"被配额停下"与"崩溃"在记账上**完全分开**：
   *
   *   崩溃（fault）        -> 回滚 + 记 crashed + 可被持久化禁令挡住
   *   被配额停下           -> **正常结束**：不回滚、不记 crashed、不挡
   *
   * ⚠️ 这个区分是关键。把"跑超时"当崩溃处理，会让一个**行为完全正常**的
   *    长驻程序被反复回滚并拉黑 —— 正是 v0.8.0 修掉的那类错误。
   *
   * 默认上限的取值理由：5000 片 × 400 条 = 200 万条指令；按模拟时间算，
   * 常驻程序每片至少 wait 一次，所以真实时长与它写的 wait 有关。
   * 取"模拟时间"而不是"墙钟时间"做判据，是因为模拟时间是**程序自己声明的**、
   * 可复现；墙钟时间会随主循环抖动而不可复现（测试也就无法断言）。
   * ========================================================================== */
  /* 默认上限与 `Limits` 已上移到类首（见那里的说明：`install()` 的签名要用它）。 */

  /** 当前这次运行为何结束（供日志与测试断言）。 */
  enum class StopReason : uint8_t {
    NONE = 0,        /* 还在跑 */
    DONE,            /* 程序自己走到 out/halt */
    CRASHED,         /* fault（已回滚 + 记 crashed） */
    QUOTA,           /* 超出配额（正常结束，不算崩溃） */
    /* MIG(ML-0290)：所需硬件资源当前不可用（正常结束，**不算崩溃**）。
     *
     * 为什么必须是**独立的 stop reason**：`CRASHED` 会触发回滚 + 记 `crashed`
     * + 可能拉黑开机自启。而"卡被别的占用者拿着"里**程序没有任何错** ——
     * 把它记成崩溃，会让一个完全正确的 AI 程序因为一次并发访问被回滚并拉黑，
     * 用户看到的是"我的程序突然没了"，且没有任何解释。
     *
     * 与 `QUOTA` 同类：**正常结束**，只是原因不是"跑完了"。 */
    RESOURCE_BUSY,
    /* MIG(ML-0302)/v0.8.64：**"现在给不了"这一类**（不只是资源忙）。
     *
     * 与 `RESOURCE_BUSY` 同类，都是**正常结束**：程序没写错，
     * 只是这台设备现在给不了它要的东西。归入这一类的 fault 由
     * `SandboxVM::fault_is_normal_end()` **一处**判定 ——
     * 不要在装载层再写一遍条件（那正是本轮修掉的那个缺陷）。
     *
     * 具体包括：
     *   · `FAULT_RESOURCE_BUSY`   卡/音频被别的占用者拿着
     *   · `FAULT_NO_PROVIDER`     **部署缺口**（固件没接通路，或卡不在）
     *   · `FAULT_NO_MATCH`        **内容缺口**（该情绪下没有素材）
     *   · `FAULT_NOT_AUTHORIZED`  白名单拒绝（blob 比当前白名单旧）
     *
     * ⚠️ 为什么不复用 `RESOURCE_BUSY` 这个名字：字面上它只说"资源忙"，
     *    而"没有素材"不是资源忙。日志里分不清，就会把用户指向错误的方向 ——
     *    这正是 v0.8.63 修的那一类问题。 */
    UNAVAILABLE,
    ABORTED,         /* 被 abort_run() 主动停下（用户 STOP / 卸载前收尾） */
    LOAD_FAILED      /* 装载失败，根本没跑起来 */
  };
  static const char* stop_reason_name(StopReason r);

  /** 启动一个 app（装载 active 版本 + 初始化 Resume）。同一时刻只允许一个。
   *
   * @param limits **可选**配额覆盖：
   *   · 传 nullptr（默认）⇒ 优先用**该 app 自己存的配额**（见 `set_limits()`），
   *     它没存过才退回 `Limits` 的全局默认值；
   *   · 传具体值 ⇒ 强制覆盖这一次运行（REPL 的 `RUN <id> <ms> <ticks>` 走这条）。
   * @return false = 已有程序在跑 / 装载失败 / 存储不可用 */
  bool launch(const char* app_id, HardwareHal& hal, uint32_t (*clock)() = nullptr,
              const Limits* limits = nullptr);

  /* ==========================================================================
   * MIG(ML-0285)：**按应用**的运行配额（L2）
   *
   * 之前配额只有全局默认（1 小时模拟时间 / 5000 片），所有应用一个样。
   * 而不同应用的合理时长差得很远：
   *   · "按键闪一下灯" —— 几十毫秒就该结束；
   *   · "持续盯陀螺仪当鼠标" —— 本来就要长期常驻。
   * 一个全局值只能迁就其中一头；而且默认值一改，**所有应用**都被影响。
   *
   * 配额存在 manifest 的该 app 条目里（`limits.{max_elapsed_ms,max_ticks}`），
   * 与版本环、禁令同一处 ⇒ 重启后仍然生效，不依赖调用方。
   * ========================================================================== */

  /** 读取某个 app 的配额：存过就返回存的，没存过返回全局默认值。 */
  Limits limits_of(const char* app_id);

  /** 写入某个 app 的配额（持久化到 manifest）。
   *  传 0 表示该维度不限制 —— 与 `Limits` 的语义一致。 */
  bool set_limits(const char* app_id, const Limits& lim);

  /** 推进当前在跑的程序最多 slice_insns 条指令。
   * @return true = 仍有程序在跑（下次继续）；false = 已结束（成功或失败都已处理） */
  bool tick(HardwareHal& hal, uint32_t slice_insns = SLICE_INSNS_DEFAULT);

  /** 是否正在跑。 */
  bool running() const { return run_busy_; }

  /** 当前在跑哪个 app（没跑时为空串）。 */
  const char* running_app() const { return run_app_; }

  /** 放弃当前在跑的程序（不回滚、不记 crashed）。用于 STOP / 卸载换装前收尾。
   * @return true = 原本确实有程序在跑 */
  bool abort_run();

  /** 上一次结束的原因（含 LOAD_FAILED），供日志观察。 */
  StopReason last_stop_reason() const { return last_stop_; }

  /** v0.10.45：上一次运行的**故障码与出故障的内存槽**（-1 = 不适用）。
   *
   * 为什么要把这两个数暴出来：`last_stop_reason()` 只说得清"崩了"，
   * 而 AI 需要知道"**为什么**崩"才能自己改对。尤其是
   * `FAULT_MEM_UNINIT` —— 带上槽号，纠偏提示就能写成
   * "你读了 k:2 但从没写过它"，模型下一轮自己就补上初始化。
   * 只报"崩溃"的话，它只会重掷骰子。 */
  uint8_t last_fault() const { return last_fault_; }
  int16_t last_fault_slot() const { return last_fault_slot_; }

  /* ==========================================================================
   * MIG(ML-0290)：资源仲裁器（**可选**）
   *
   * 接上之后，AI 程序里消耗被仲裁资源的操作（目前是 DSL 的 `download`）
   * 会先过准入：资源被别人占着 ⇒ 程序以 `StopReason::RESOURCE_BUSY` 停下，
   * **不回滚、不记 crashed、不拉黑** —— 程序没写错，只是现在不能用。
   *
   * 不接（默认 nullptr）则行为与以前**完全一致**（不检查资源）。
   * ========================================================================== */
  void set_arbiter(resource_arbiter_t* a) { arbiter_ = a; }

  /* v0.8.83：把 `app_invoke` 的**执行汇点**透传给沙盒。
   *
   * 🔴 为什么必须在这里也开一个口：`app_invoke` 此前**只做准入、从不执行** ——
   *    AI 拿到"成功"而什么都没发生。沙盒侧已加了 `RunCtl::app_invoke_sink`
   *    （见 `sandbox_vm.h`），但 `RunCtl` 是**本类构造**的，
   *    所以这里不给口子的话，设备侧就没有办法把汇点接进去 ⇒
   *    沙盒那一侧的能力仍然**没有人调用**（本项目第 N 次同型缺陷）。
   *
   * ⚠️ 默认 nullptr = 行为与以前**完全一致**（空操作）。
   *    设备侧由 `cpet_app_glue` 装上真实汇点。 */
  void set_app_invoke_sink(int (*fn)(const char*, const char*, void*), void* user) {
    app_invoke_sink_ = fn;
    app_invoke_user_ = user;
  }
  void set_ai_perm_mode(uint8_t mode) { ai_perm_mode_ = (mode <= 2u) ? mode : 1u; }
  resource_arbiter_t* arbiter() const { return arbiter_; }

  /** 本次运行已推进的片数（观察用）。 */
  uint32_t last_ticks() const { return run_ticks_; }

  /** 当前这次运行的累计统计（仅用于日志/遥测）。 */
  uint32_t last_insns() const { return last_insns_; }
  uint32_t last_elapsed_ms() const { return last_elapsed_ms_; }

  /* 列出已装载 app (供 UI/遥测)。 */
  bool list(JsonDocument& out);

  /* ==========================================================================
   * MIG(ML-0269)：应用生命周期 —— **持久化**的开机自启禁令
   *
   * 为什么需要（实测缺口）：崩溃回滚把 active 切回 prev，而**首次安装就崩**时
   * prev = -1 ⇒ active 变 -1 ⇒ 这个 app 再也没有可运行版本，却仍带着 boot
   * 标记留在 manifest 里。原来的"启动黑名单"只是内存里的 4 项 LRU、
   * **重启即清空** ⇒ 每次开机重新选中它、再崩一次 —— 跨重启的崩溃循环。
   *
   * 生命周期（三条路径，都可测）：
   *   崩溃且回滚后无可运行版本 → 置 boot_blocked（持久化）
   *   跑成功过一次            → 自动解除（用户重装新版/数据不再触发）
   *   用户显式解挡            → 解除
   * ========================================================================== */

  /** 解除开机自启禁令（用户显式操作，或安装新版本时自动调用）。 */
  void clear_boot_block(const char* app_id);

  /** 查询禁令状态。 */
  bool boot_blocked(const char* app_id);

  bool remove_app(const char* app_id);

  /** 手动回滚到上一版本 (prev >= 0 时交换 active 与 prev 并持久化 manifest)。 */
  bool rollback_app(const char* app_id);

  /** MIG(ML-0271)：某个 app 是否正占着运行槽。
   * 用途：删除/换装前如实告知用户"它正在跑"，而不是让它悄悄继续驱动硬件。 */
  bool is_running(const char* app_id);

  int count();

private:
  /* MIG(ML-0290)：可选仲裁器。nullptr ⇒ 不做资源准入（行为与以前一致）。 */
  resource_arbiter_t* arbiter_ = nullptr;
  /* v0.8.83：app_invoke 的执行汇点（默认空 = 空操作，行为不变）。 */
  int (*app_invoke_sink_)(const char*, const char*, void*) = nullptr;
  void* app_invoke_user_ = nullptr;
  uint8_t ai_perm_mode_ = 1u;
  /* 切片调度的运行态。Resume 约 1.2 KB —— 作为成员驻留 BSS，不进栈。 */
  bool               run_busy_ = false;
  bool               run_ready_ = false;
  char               run_app_[24] = {0};
  SandboxVM::Resume  run_res_;
  SandboxVM::Program run_prog_;
  HardwareHal*       run_hal_ = nullptr;
  uint32_t         (*run_clock_)() = nullptr;
  uint32_t           last_insns_ = 0;
  uint32_t           last_elapsed_ms_ = 0;
  /* MIG(ML-0265)：死循环判据的游标（上一片的模拟时间 + 连续零推进片数）。 */
  uint32_t           run_prev_elapsed_ = 0;
  uint16_t           run_stall_ticks_ = 0;

  /* MIG(ML-0270)：配额与结束原因。 */
  Limits             run_limits_ = {};        /* launch 时定下 */
  uint32_t           run_ticks_ = 0;          /* 已推进片数 */
  StopReason         last_stop_ = StopReason::NONE;
  uint8_t            last_fault_ = 0;      /* v0.10.45：上次运行的故障码 */
  int16_t            last_fault_slot_ = -1;/* v0.10.45：出故障的内存槽（不适用为 -1） */

  /** 记一次崩溃（active→prev 换回 + crashed 标记 + 崩溃时间）。
   * run_active 与 tick 共用，避免两处回滚逻辑漂移。 */
  void record_crash(const char* app_id, int active_ver);

  /** 记一次成功激活（last_active_ts / last_insns），供开机自启按"最近活跃"排序。
   * ⚠️ 此前**没有任何地方写** last_active_ts，而 boot_select 会读它 ——
   *    "最近在用哪个"这条排序依据一直是恒 0 的死条件。 */
  void record_success(const char* app_id, uint32_t insns, uint32_t elapsed_ms);

  struct BlobHead {
    uint32_t magic;
    uint16_t app_ver;
    uint16_t reserved;
    uint32_t crc32;
  };

  bool load_manifest(JsonDocument& doc);
  bool save_manifest(const JsonDocument& doc);
  void path_of(char* out, size_t cap, const char* app_id, int ver);

  bool write_blob(const char* app_id, int ver, const SandboxVM::Program& prog);
  bool read_blob(const char* app_id, int ver, SandboxVM::Program& out);

  static uint32_t crc32(const uint8_t* data, size_t len);
};

extern ProgramStore program_store;

#endif /* PROGRAM_STORE_H */
