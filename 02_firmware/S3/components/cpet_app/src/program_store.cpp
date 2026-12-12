/**
 * @file program_store.cpp
 * @brief v2 程序持久化存储实现 (LittleFS 版本环 + 原子换装 + 崩溃回滚)。
 */
#include "program_store.h"
#include "utf8_safe.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define CPET_EXT_BSS EXT_RAM_BSS_ATTR
#else
#include "esp_attr.h"
#define CPET_EXT_BSS
#endif
#include "cpet_fs_compat.h"
#include "app_lifecycle.h"    /* MIG(ML-0270): 运行期判据（纯函数，可宿主测试） */
#include "capability_gate.h"  /* MIG(ML-0302)/v0.8.65: capability_release_all() ——
                               * 运行结束时收回 AI 程序占的资源 */
#include <string.h>
#include <stdio.h>
#include <ctype.h>

EXT_RAM_BSS_ATTR ProgramStore program_store;   /* v0.9.1: see io_engine.cpp for the rationale */

/* ---------------- CRC32 (IEEE 802.3) ---------------- */
uint32_t ProgramStore::crc32(const uint8_t* data, size_t len) {
  static uint32_t table[256];
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      table[i] = c;
    }
    init = true;
  }
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  return crc ^ 0xFFFFFFFFu;
}

/* ---------------- 路径 ---------------- */
void ProgramStore::path_of(char* out, size_t cap, const char* app_id, int ver) {
  snprintf(out, cap, "%s/%s_v%d.bin", DIR, app_id, ver);
}

/* ---------------- manifest ---------------- */
bool ProgramStore::load_manifest(JsonDocument& doc) {
  doc.clear();
  File f = LittleFS.open(MANIFEST, "r");
  if (!f) { doc["apps"].to<JsonObject>(); return true; }  /* 空 manifest */
  DeserializationError e = deserializeJson(doc, f);
  f.close();
  if (e || !doc["apps"].is<JsonObject>()) {
    doc.clear();
    doc["apps"].to<JsonObject>();
    return false;
  }
  return true;
}

bool ProgramStore::save_manifest(const JsonDocument& doc) {
  char tmp[48];
  snprintf(tmp, sizeof(tmp), "%s.tmp", MANIFEST);
  File f = LittleFS.open(tmp, "w");
  if (!f) return false;
  serializeJson(doc, f);
  f.close();
  LittleFS.remove(MANIFEST);
  return LittleFS.rename(tmp, MANIFEST);
}

/* ---------------- blob 读写 ---------------- */
bool ProgramStore::write_blob(const char* app_id, int ver, const SandboxVM::Program& prog) {
  char path[64], tmp[72];
  path_of(path, sizeof(path), app_id, ver);
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);

  BlobHead h;
  h.magic = 0x43505247u;  /* "CPRG" */
  h.app_ver = (uint16_t)ver;
  h.reserved = 0;
  h.crc32 = crc32((const uint8_t*)&prog, sizeof(prog));

  File f = LittleFS.open(tmp, "w");
  if (!f) return false;
  size_t w1 = f.write((const uint8_t*)&h, sizeof(h));
  size_t w2 = f.write((const uint8_t*)&prog, sizeof(prog));
  f.close();
  if (w1 != sizeof(h) || w2 != sizeof(prog)) { LittleFS.remove(tmp); return false; }

  LittleFS.remove(path);
  return LittleFS.rename(tmp, path);
}

bool ProgramStore::read_blob(const char* app_id, int ver, SandboxVM::Program& out) {
  char path[64];
  path_of(path, sizeof(path), app_id, ver);
  File f = LittleFS.open(path, "r");
  if (!f) return false;
  BlobHead h;
  if (f.read((uint8_t*)&h, sizeof(h)) != sizeof(h)) { f.close(); return false; }
  if (h.magic != 0x43505247u) { f.close(); return false; }
  if (f.read((uint8_t*)&out, sizeof(out)) != sizeof(out)) { f.close(); return false; }
  f.close();
  return crc32((const uint8_t*)&out, sizeof(out)) == h.crc32;
}

/* ---------------- 生命周期 ---------------- */
bool ProgramStore::begin() {
  if (!LittleFS.begin(true)) return false;
  LittleFS.mkdir(DIR);
  return true;
}

bool ProgramStore::install(const char* app_id, const char* json, size_t len,
                           char* err, size_t elen, const Limits* declared) {
  if (err && elen) err[0] = 0;
  if (!app_id || !app_id[0] || strlen(app_id) >= 24) {
    if (err && elen) snprintf(err, elen, "app_id 非法"); return false;
  }
  for (const char* p = app_id; *p; p++)
    if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-') {
      if (err && elen) snprintf(err, elen, "app_id 含非法字符"); return false;
    }

  /* ===== 生产版修复 MIG(ML-0095) =====
   * 原为栈上 `SandboxVM::Program prog`（9,408 B）⇒ 编译期即爆栈。
   * 与 run_active 同因同治：static 驻留 BSS，由单一任务串行调用。 */
  static CPET_EXT_BSS SandboxVM::Program prog;
  if (!sandbox_vm.compile_mode(json, len, prog, ai_perm_mode_, err, elen)) return false;
  cpet_utf8_safe_copy(prog.app_id, sizeof(prog.app_id), app_id);

  JsonDocument m;
  load_manifest(m);
  JsonObject apps = m["apps"].as<JsonObject>();
  JsonObject app = apps[app_id].as<JsonObject>();
  if (app.isNull()) app = apps[app_id].to<JsonObject>();

  int prev = app["active"].is<int>() ? app["active"].as<int>() : -1;

  int next = 0;
  JsonArray ver = app["versions"].as<JsonArray>();
  for (JsonVariantConst v : ver) {
    int x = v.as<int>();
    if (x >= next) next = x + 1;
  }

  if (!write_blob(app_id, next, prog)) {
    if (err && elen) snprintf(err, elen, "写 blob 失败"); return false;
  }

  app["active"] = next;
  app["prev"] = prev;
  /* 🔴 MIG(ML-0280)：`to<T>()` 与 `as<T>()` 的语义完全不同 —— 实测钉死如下：
   *
   *   `to<JsonArray>()`  **每次返回一个新建的空数组**（相当于把槽位替换掉）。
   *   在**空**槽位上这是正确用法；在**已有内容**的槽位上会**丢数据**：
   *       doc["v"].to<JsonArray>(); a.add(0);        => [0]
   *       doc["v"].to<JsonArray>().add(1);           => [1]   ← 旧的 0 没了
   *
   *   `as<JsonArray>()`  **返回已有值的视图，而且它是可改的**：
   *       JsonArray a = doc["v"].as<JsonArray>();  a.add(x);      ✅ 生效
   *       a.remove(0);                                            ✅ 生效
   *       JsonObject o = doc["o"].as<JsonObject>(); o["k"] = 5;   ✅ 生效
   *   （上述四条都在宿主机上逐条验过，包括"doc 由反序列化而来"的情形。）
   *
   * 原来的写法是 `to<JsonArray>()` + `add` + `while(size>MAX) remove` ——
   * 用错在"已有内容"的槽位上 ⇒ versions **每次被清空**，只留最新一项。
   * 后果是这套"版本环"实际上**从来没有环**：
   *   · `while (vs.size() > MAX_VERSIONS)` 永远不成立 ⇒ 旧 blob 永不回收
   *   · manifest 里不再记录旧版本 ⇒ 回滚目标失去记录
   * 宿主用例直接数出来：装 7 次留下 7 个 blob。
   *
   * 判据一句话：**`to<>()` 只用于空槽位；已有内容要用 `as<>()`。**
   *
   * ⚠️ 更正（同轮内的自我纠错）：我一度写下"`as<T>()` 是只读视图、`add` 会被
   *    静默丢弃"，并据此改成"读旧 → 裁剪 → 用 `to<>()` 整体写回"。
   *    **那个判断是错的** —— 实测 `as<>().add()` 工作正常。
   *    当时观测到的"字段整个消失"其实是我把 `as` 与 `to` 混用造成的。
   *
   *    下面这段"读旧 → 裁剪 → 写回"因此**不是必须的**（直接
   *    `app["versions"].as<JsonArray>()` + `add`/`remove` 也能对）。
   *    保留它的理由只有一个，且是真实的：**它不原地修改一份反序列化来的文档**，
   *    只构造要保留的那几个值，行为更容易推理。 */
  {
    /* 旧版本号（按 manifest 里的顺序，旧 → 新）*/
    int keep[MAX_VERSIONS + 1];
    int keep_n = 0;
    for (JsonVariantConst v : app["versions"].as<JsonArrayConst>()) {
      if (keep_n < MAX_VERSIONS + 1) keep[keep_n++] = v.as<int>();
    }
    keep[keep_n++] = next;                       /* 追加本次 */
    /* 只保留最新 MAX_VERSIONS 个；被裁掉的旧 blob 一并删除 */
    int drop = keep_n - MAX_VERSIONS;
    for (int i = 0; i < drop; ++i) {
      char path[64];
      path_of(path, sizeof(path), app_id, keep[i]);
      LittleFS.remove(path);
    }
    JsonArray vs = app["versions"].to<JsonArray>();   /* 整体重建 */
    for (int i = (drop > 0 ? drop : 0); i < keep_n; ++i) vs.add(keep[i]);
  }

  /* MIG(ML-0286)：把**程序自己声明**的配额写进 manifest（元数据，不进字节码）。
   * 传 nullptr 时**保留**已有配额 —— 重装一次不该把用户配好的时长清掉。 */
  if (declared) {
    JsonObject l = app["limits"].to<JsonObject>();
    l["max_elapsed_ms"] = (int32_t)declared->max_elapsed_ms;
    l["max_ticks"] = (int32_t)declared->max_ticks;
  }

  if (!save_manifest(m)) {
    if (err && elen) snprintf(err, elen, "写 manifest 失败"); return false;
  }
  /* MIG(ML-0269)：装上新版本 = 用户最明确的"请再试一次"信号，
   * 所以自动解除开机自启禁令。要他先手动解挡是多余的一步 ——
   * 而且他很可能根本不知道该去哪解。 */
  clear_boot_block(app_id);
  return true;
}

bool ProgramStore::load_active(const char* app_id, SandboxVM::Program& out) {
  JsonDocument m;
  load_manifest(m);
  JsonObject app = m["apps"][app_id].as<JsonObject>();
  if (app.isNull()) return false;
  int active = app["active"].is<int>() ? app["active"].as<int>() : -1;
  if (active < 0) return false;
  return read_blob(app_id, active, out);
}

/* ---------------- 崩溃 / 成功 记账（MIG(ML-0263) 抽出，两处共用） ----------------
 * 抽出来的理由很实在：回滚逻辑原来只写在 run_active 里，而切片调度(tick)也要
 * 做同样的事。抄一份就等于给自己留了两份会漂移的真源 —— 本工程已经因为
 * "同一批事实、报告说通过、退出码说失败"吃过一次亏。 */
void ProgramStore::record_crash(const char* app_id, int active_ver) {
  JsonDocument m;
  load_manifest(m);
  JsonObject app = m["apps"][app_id].as<JsonObject>();
  if (app.isNull()) return;

  int active = app["active"] | -1;
  int prev = app["prev"] | -1;
  app["active"] = prev;
  app["prev"] = active;
  app["status"] = "crashed";           /* 开机自启据此跳过（叠加黑名单） */
  /* 🔴 MIG(ML-0280)：`crashed` 是**累积**的崩溃记录。
   * 用 `to<JsonArray>()` 会把之前记录的崩溃版本全抹掉（审计信息一次就丢）——
   * 与 `versions` 是同一个错误的两处。语义与判据见 install() 里的实测记录。 */
  {
    int keep[MAX_VERSIONS + 1];
    int keep_n = 0;
    for (JsonVariantConst v : app["crashed"].as<JsonArrayConst>()) {
      if (keep_n < MAX_VERSIONS) keep[keep_n++] = v.as<int>();
    }
    keep[keep_n++] = (active >= 0 ? active : active_ver);
    int drop = keep_n - MAX_VERSIONS;
    if (drop < 0) drop = 0;
    JsonArray cr = app["crashed"].to<JsonArray>();
    for (int i = drop; i < keep_n; ++i) cr.add(keep[i]);
  }

  /* MIG(ML-0269)：**持久化**地挡住"回滚之后再也没有可运行版本"的应用。
   *
   * 实测缺口：首次安装就崩时 prev = -1 ⇒ 回滚后 active 变成 -1 ⇒ 该 app
   * 一个可运行版本都不剩，却仍带着 boot 标记留在 manifest 里。
   * 而原来的启动黑名单只是内存里的 4 项 LRU、**重启即清空** ⇒
   * 每次开机都重新选中它、再崩一次 —— 一个跨重启的崩溃循环。
   *
   * 判据刻意用"回滚后有没有可运行的版本"，而不是"崩了几次"：
   * 有 prev 好版本的应用本来就能自动回滚并继续用，不该被挡；
   * 真正需要人工介入的正是**回滚之后没东西可跑**这一种。
   *
   * 🔴 MIG(ML-0281)：这里原来写的是 `if (prev < 1)` —— **判错了变量**。
   *    上面刚做完 `app["active"] = prev; app["prev"] = active;`（对调），
   *    所以此刻 `prev` 变量里装的是**刚崩掉的那个版本号**，而不是回滚目标。
   *    真正要问的是"**对调后的 active** 有没有可跑的东西"，即
   *    `app["active"]`（= 旧 prev）。
   *
   *    危害：一个**正常回滚成功**的应用（旧 prev = 0，即第 0 版是好版本）
   *    会被误判成"没有可运行版本"而被持久化拉黑 ——
   *    而它明明能跑，`load_active()` 也返回成功。
   *    用户看到的是"我的程序崩过一次之后就再也不开机自启了"，且没有任何解释。
   *
   *    这个 bug 一直被**另一个 bug 掩盖**着：版本环此前是坏的
   *    （`to<JsonArray>()` 每次清空 versions，见 ML-0280），
   *    导致 `prev` 恒为 -1 ⇒ `prev < 1` 恰好总是成立，看起来"正常"。
   *    修好版本环之后它才暴露出来 —— 这也是为什么**必须**有这组宿主用例。 */
  if ((app["active"] | -1) < 0) {
    app["boot_blocked"] = true;
    app["boot_blocked_reason"] = "crashed_without_previous_version";
  } else {
    /* 回滚成功：清掉可能存在的历史禁令，它现在有可运行的版本了。
     * 否则"某次真的没版本可跑"留下的禁令会一直粘着，即使后来补上了版本。 */
    if ((app["boot_blocked"] | false) == true &&
        std::string(app["boot_blocked_reason"] | "") == "crashed_without_previous_version") {
      app["boot_blocked"] = false;
      app["boot_blocked_reason"] = "cleared_by_successful_rollback";
    }
  }
  save_manifest(m);
}

void ProgramStore::record_success(const char* app_id, uint32_t insns,
                                  uint32_t elapsed_ms) {
  JsonDocument m;
  load_manifest(m);
  JsonObject app = m["apps"][app_id].as<JsonObject>();
  if (app.isNull()) return;
  /* 时间戳用单调递增的"秒"，仅用于排序（不要求是真实日历时间）。
   * ⚠️ 此前**没有任何地方写** last_active_ts，而 boot_select_core 会读它 ——
   *    "回退到最近活跃的合格应用"这条策略因此一直在用恒 0 比较，
   *    等价于"按 manifest 键序取第一个"。现在它有了真信号。 */
  app["last_active_ts"] = (uint32_t)(millis() / 1000);
  app["last_insns"] = insns;
  app["last_elapsed_ms"] = elapsed_ms;
  app["status"] = "active";
  /* MIG(ML-0269)：**跑成功过就解除禁令**。
   * 这是"自动恢复"路径：例如用户重装了新版、或程序在真实数据下不再触发那条
   * 崩溃路径。没有这一条，一次崩溃就是**永久**生效的，而用户看不出为什么
   * 自己的程序再也不会开机自启了。 */
  if ((app["boot_blocked"] | false) == true) {
    app["boot_blocked"] = false;
    app["boot_blocked_reason"] = "cleared_on_success";
  }
  save_manifest(m);
}

/* MIG(ML-0269)：安装新版本时解除禁令。
 * 用户"改了一版"是最明确的"请再试一次"信号 —— 让他还要先手动解挡是多余的。 */
void ProgramStore::clear_boot_block(const char* app_id) {
  JsonDocument m;
  load_manifest(m);
  JsonObject app = m["apps"][app_id].as<JsonObject>();
  if (app.isNull()) return;
  app["boot_blocked"] = false;
  app["boot_blocked_reason"] = "cleared_by_user";
  save_manifest(m);
}

bool ProgramStore::boot_blocked(const char* app_id) {
  JsonDocument m;
  load_manifest(m);
  JsonObject app = m["apps"][app_id].as<JsonObject>();
  if (app.isNull()) return false;
  return (app["boot_blocked"] | false) == true;
}

/* ── MIG(ML-0285)：按应用配额（L2）────────────────────────────────────── */

ProgramStore::Limits ProgramStore::limits_of(const char* app_id) {
  Limits lim;                      /* 构造函数里已是全局默认值 */
  if (!app_id || !app_id[0]) return lim;

  JsonDocument m;
  load_manifest(m);
  JsonObject app = m["apps"][app_id].as<JsonObject>();
  if (app.isNull()) return lim;

  /* ⚠️ 这里用 `|` 的默认值语义要小心：`app["limits"]["max_elapsed_ms"] | X`
   *    在**键不存在**时给 X。所以不能用 0 当"没存过"的哨兵 ——
   *    0 本身是**合法值**（表示不限制）。判据改成"父对象存在且该键是整数"。 */
  JsonObjectConst saved = app["limits"].as<JsonObjectConst>();
  if (!saved.isNull()) {
    if (saved["max_elapsed_ms"].is<int>())
      lim.max_elapsed_ms = (uint32_t)saved["max_elapsed_ms"].as<int>();
    if (saved["max_ticks"].is<int>())
      lim.max_ticks = (uint32_t)saved["max_ticks"].as<int>();
  }
  return lim;
}

bool ProgramStore::set_limits(const char* app_id, const Limits& lim) {
  if (!app_id || !app_id[0]) return false;
  JsonDocument m;
  load_manifest(m);
  JsonObject app = m["apps"][app_id].as<JsonObject>();
  if (app.isNull()) return false;              /* 没装过的 app 不给设配额 */
  JsonObject l = app["limits"].to<JsonObject>();   /* 空槽位新建，to<> 是正确用法 */
  l["max_elapsed_ms"] = (int32_t)lim.max_elapsed_ms;
  l["max_ticks"] = (int32_t)lim.max_ticks;
  return save_manifest(m);
}

SandboxVM::RunResult ProgramStore::run_active(const char* app_id, HardwareHal& hal,
                                              uint32_t (*clock)()) {
  SandboxVM::RunResult r;
  /* ===== 生产版修复 MIG(ML-0095) =====
   * 原为栈上 `SandboxVM::Program prog` = **9,408 B**（实测 sizeof）。
   * 调用链：cpet_main 任务栈 8,192 B（main.c）/ app_main 3,584 B（sdkconfig）
   * ⇒ 单这一个局部变量就已超栈。改为 static 驻留 BSS；
   * 运行入口由单一任务串行驱动（生命周期调度器），无并发。 */
  static CPET_EXT_BSS SandboxVM::Program prog;
  if (!load_active(app_id, prog)) {
    r.ok = false; r.fault = 255; r.result = 0; r.insns = 0;
    return r;
  }

  int active_ver = -1;
  {
    JsonDocument m;
    load_manifest(m);
    active_ver = m["apps"][app_id]["active"] | -1;
  }

  r = sandbox_vm.run(prog, hal, nullptr, 0, clock);
  if (r.ok) {
    record_success(app_id, r.insns, r.elapsed_ms);
  } else if (SandboxVM::fault_is_normal_end(r.fault)) {
    /* 🔴 v0.8.64：**这里原来无条件 `record_crash()`** ——
     *    也就是"开机自启的程序只要没跑完，一律按崩溃处理"。
     *
     *    `run_active()` 是**开机自启**那条路（`cpet_boot_run_active()` 调它），
     *    所以后果比切片那条路更重：一个完全正确的自启程序，
     *    只要碰到一次"卡被占用"或"没有素材"，就会被
     *    **回滚 + 记 crashed + 拉黑开机自启** —— 而它下次开机就不会再跑了。
     *    用户看到的是"我设的开机自启自己没了"，且没有任何解释。
     *
     *    ⇒ 与切片路（`run_slice` 的收尾）用**同一个判据**，
     *      不再各自写一份条件。 */
    Serial.printf("[App] %s（开机自启）现在给不了它要的东西（%s）—— "
                  "**不视为崩溃**（不回滚、不拉黑）\n",
                  app_id, SandboxVM::fault_name(r.fault));
  } else {
    record_crash(app_id, active_ver);
  }
  /* 🔴 v0.8.65：`run_active` 是**开机自启**那条路，同样要在结束时收回资源。
   * 否则自启程序播过一次音乐之后，整个开机周期都占着播放资源。 */
  if (arbiter_) capability_release_all(arbiter_, OWNER_AI_PROGRAM);
  return r;
}

/* ============================================================================
 * MIG(ML-0263)：切片调度
 * ========================================================================== */
const char* ProgramStore::stop_reason_name(StopReason r) {
  switch (r) {
    case StopReason::NONE:        return "none";
    case StopReason::DONE:        return "done";
    case StopReason::CRASHED:     return "crashed";
    case StopReason::QUOTA:       return "quota";
    case StopReason::RESOURCE_BUSY: return "resource_busy";   /* MIG(ML-0290) */
    case StopReason::UNAVAILABLE:   return "unavailable";     /* MIG(ML-0302)/v0.8.64 */
    case StopReason::ABORTED:     return "aborted";
    case StopReason::LOAD_FAILED: return "load_failed";
    default:                      return "?";
  }
}

bool ProgramStore::launch(const char* app_id, HardwareHal& hal, uint32_t (*clock)(),
                          const Limits* limits) {
  if (run_busy_) return false;                    /* 单槽：已有一个在跑 */
  if (!app_id || !app_id[0]) return false;
  if (!load_active(app_id, run_prog_)) {
    last_stop_ = StopReason::LOAD_FAILED;
    return false;
  }

  memset(&run_res_, 0, sizeof(run_res_));
  run_res_.budget = SandboxVM::INSN_BUDGET;
  run_res_.fault = SandboxVM::FAULT_OK;
  run_res_.rng = clock ? clock() : 0x12345678u;
  run_res_.started = false;                       /* 由首次 step 装入 inputs */
  /* MIG(ML-0265)：**长驻模式**。切片调度每次只给固定条数就返回，所以
   * "总指令数超预算"在这里不再是错误，而是"它还在跑"。一个 `wait` 后重复的
   * 常驻程序（按灯效/轮询传感器的典型形状）因此能跨越任意多帧存活，
   * 而不是被总预算判成故障 → 回滚 → 拉黑。
   * 真正的紧死循环由 tick() 的"毫无进展"判据兜住 —— 见那里。 */
  run_res_.unlimited = true;

  snprintf(run_app_, sizeof(run_app_), "%s", app_id);
  run_hal_ = &hal;
  run_clock_ = clock;
  run_ready_ = true;
  run_busy_ = true;
  last_insns_ = 0;
  last_elapsed_ms_ = 0;
  run_stall_ticks_ = 0;
  run_prev_elapsed_ = 0;
  run_ticks_ = 0;
  last_stop_ = StopReason::NONE;
  /* MIG(ML-0270/ML-0285)：配额的优先级 ——
   *   ① 调用方显式给的（REPL 的 `RUN <id> <ms> <ticks>`）—— 一次性覆盖；
   *   ② 该 app 自己存的（`set_limits()`，持久化在 manifest 里）；
   *   ③ 全局默认（`Limits{}` 的成员初始值）。
   *
   * 为什么要 ②：不同应用的合理时长差得远（"闪一下灯" vs "常驻陀螺仪鼠标"），
   * 一个全局值只能迁就一头；而且改默认值会**波及所有应用**。
   * 注意 ② 不是"覆盖默认"，而是"这个应用被单独配过" —— 没配过就走 ③。 */
  if (limits) {
    run_limits_ = *limits;
  } else {
    run_limits_ = limits_of(app_id);
  }
  return true;
}

bool ProgramStore::tick(HardwareHal& hal, uint32_t slice_insns) {
  if (!run_busy_ || !run_ready_) return false;

  SandboxVM::RunCtl ctl;
  ctl.prog = &run_prog_;
  ctl.hal = &hal;
  ctl.inputs = nullptr;          /* 用 program 的 input_defaults */
  ctl.input_count = 0;
  ctl.clock = run_clock_;
  /* MIG(ML-0290)：把仲裁器透传给 VM ⇒ `download` 会先过资源准入。
   * nullptr 时 VM 不检查，行为与以前完全一致。 */
  ctl.arbiter = arbiter_;
    /* v0.8.83：把 app_invoke 的执行汇点传下去。
     * ⚠️ nullptr = 空操作（行为与以前完全一致），设备侧由 cpet_app_glue 装上。 */
    ctl.app_invoke_sink = app_invoke_sink_;
    ctl.app_invoke_user = app_invoke_user_;
    ctl.ai_perm_mode = ai_perm_mode_;

  SandboxVM::StepStatus st = sandbox_vm.run_slice(run_res_, ctl, slice_insns);
  ++run_ticks_;

  if (st == SandboxVM::STEP_OK || st == SandboxVM::STEP_WAIT) {
    /* MIG(ML-0265 / ML-0270)：**决策全部交给纯函数**。
     *
     * 这里的判据（死循环识别、配额、结束分类）原本写在本文件里，而本文件依赖
     * ESP-IDF 的 LittleFS + esp_timer ⇒ **宿主机编译不了** ⇒ 这几条最容易搞错的
     * 判据**一条都没有测试**。现在它们是 `app_decide_step()`（纯函数，12 项用例）。
     *
     * 本函数只负责"取状态、调决策、按结果做 I/O"。 */
    app_limits_t lim;
    lim.max_elapsed_ms = run_limits_.max_elapsed_ms;
    lim.max_ticks = run_limits_.max_ticks;
    lim.stall_ticks_limit = STALL_TICKS_LIMIT;

    const uint32_t before_elapsed = run_prev_elapsed_;
    uint16_t new_stall = run_stall_ticks_;

    app_step_action_t act = app_decide_step(
        /*faulted=*/0, /*done=*/st == SandboxVM::STEP_DONE ? 1 : 0,
        run_res_.elapsed_ms, before_elapsed, run_stall_ticks_, run_ticks_,
        &lim, &new_stall);
    run_stall_ticks_ = new_stall;
    if (run_res_.elapsed_ms != before_elapsed) run_prev_elapsed_ = run_res_.elapsed_ms;

    if (act == APP_STEP_QUOTA) {
      /* ⚠️ **正常结束，不是崩溃**：不回滚、不记 crashed、不拉黑。
       * 当成崩溃会反复回滚一个行为完全正常的长驻程序 —— 正是 v0.8.0 修掉的
       * 那类错误。判据由 app_end_should_rollback() 统一守着。 */
      run_busy_ = false;
      run_ready_ = false;
      run_stall_ticks_ = 0;
      last_insns_ = run_res_.insns;
      last_elapsed_ms_ = run_res_.elapsed_ms;
      last_stop_ = StopReason::QUOTA;
      Serial.printf("[App] %s 已达运行配额（模拟 %ums / %u 片）—— 正常停止，"
                    "不视为崩溃。要再跑请 RESTART %s\n",
                    run_app_, (unsigned)run_res_.elapsed_ms, (unsigned)run_ticks_,
                    run_app_);
      /* 🔴 v0.8.65：**配额停止也要收回资源。** */
      if (arbiter_) capability_release_all(arbiter_, OWNER_AI_PROGRAM);
      run_app_[0] = 0;
      return false;
    }

    if (act == APP_STEP_CRASHED) {
      /* 死循环判据命中：转成故障，走下面的崩溃路径（回滚 + 记 crashed）。 */
      run_res_.fault = SandboxVM::FAULT_BUDGET;
      st = SandboxVM::STEP_FAULT;
    } else {
      /* STEP_CONTINUE / STEP_FINISHED —— 让出，下次继续。
       * ⚠️ 这里**必须**返回，不能"再补一片"：返回才是让主循环喘气的那一下。 */
      return true;
    }
  }

  /* 结束：成功或失败，都按与 run_active 完全一致的规则记账。 */
  run_busy_ = false;
  run_ready_ = false;
  run_stall_ticks_ = 0;

  int active_ver = -1;
  {
    JsonDocument m;
    load_manifest(m);
    active_ver = m["apps"][run_app_]["active"] | -1;
  }

  SandboxVM::RunResult r = sandbox_vm.finish(run_res_);
  last_insns_ = r.insns;
  last_elapsed_ms_ = r.elapsed_ms;
  /* v0.10.45：把故障码与出故障的内存槽记下来。
   * 只看 `last_stop_reason()` 只能说"崩了"，而 AI 需要知道"为什么"才能改对；
   * `FAULT_MEM_UNINIT` 带上槽号，纠偏提示就能写成"你读了 k:2 但从没写过它"。 */
  last_fault_ = r.fault;
  last_fault_slot_ = (r.fault == SandboxVM::FAULT_MEM_UNINIT) ? run_res_.fault_slot : -1;

  if (r.ok) {
    last_stop_ = StopReason::DONE;
    record_success(run_app_, r.insns, r.elapsed_ms);
  } else if (SandboxVM::fault_is_normal_end(r.fault)) {
    /* ══════════════════════════════════════════════════════════════════════
     * 🔴 v0.8.64 修：这里原来**只判 `FAULT_RESOURCE_BUSY`**。
     *
     * 而 `sandbox_vm.h` 里那四处注释（RESOURCE_BUSY / NO_PROVIDER /
     * NO_MATCH / NOT_AUTHORIZED）**都写明**了"不应触发回滚"。
     * 判据只覆盖了第一个，另外三个落进 `else` ⇒
     * **回滚 + 记 crashed + 可能拉黑开机自启**。
     *
     * 后果与注释里写的**一字不差**地发生了：一个完全正确的 AI 程序
     * （比如"发张图"）在**没有素材**或**没有显示通路**时被当成崩溃回滚掉，
     * 用户看到"我的程序突然没了"，且没有任何解释。
     *
     * ⇒ 判据改为调用 `fault_is_normal_end()`（**唯一一处**定义），
     *    这样"新增一个正常结束的 fault 却忘了改这里"不会再发生。
     *
     * ⚠️ **仍然不调用 `record_crash()`** ⇒ 不回滚、不记 crashed、不拉黑。
     * ══════════════════════════════════════════════════════════════════════ */
    last_stop_ = StopReason::UNAVAILABLE;
    /* 日志里带上**具体 fault 名**：只说"不可用"还是分不清
     * 该去补素材、查卡、还是查白名单。 */
    Serial.printf("[App] %s 现在给不了它要的东西（%s）—— 停止，"
                  "**不视为崩溃**（不回滚、不拉黑）\n",
                  run_app_, SandboxVM::fault_name(r.fault));
  } else {
    last_stop_ = StopReason::CRASHED;
    record_crash(run_app_, active_ver);
  }
  /* 🔴 v0.8.65：**收回这一次运行占的资源。**
   *
   * 无论上面走的是 DONE / UNAVAILABLE / CRASHED，程序都结束了 ——
   * 而 `capability_acquire()` 是**以 `OWNER_AI_PROGRAM` 的名义**拿的，
   * 那份占用不会因为程序结束而自动消失（仲裁器是**进程级**、开机到关机一份）。
   *
   * 这正是 `app_invoke.cpp` 顶部那段注释预言的失败：
   * AI 播过一次音乐后，`RES_AUDIO_OUT` 一直被它占着，`voice.listen`
   * 再也拿不到 `RES_AUDIO_IN` —— **录音从此不可用，且看不出原因**。
   *
   * ⚠️ 顺序：在 `record_success` / `record_crash` **之后**做；
   *    那两个函数读写清单，不该被资源操作影响（它们也不碰仲裁器）。
   * ⚠️ 位置：**函数末尾那一个** `run_app_[0] = 0;` 之前 ——
   *    我第一版误插进了上面"停转"分支的提前 return 里（那里也会 return），
   *    于是正常结束**根本不走**这段。测试立刻抓到了（资源仍被占）。 */
  if (arbiter_) {
    const int n = capability_release_all(arbiter_, OWNER_AI_PROGRAM);
    if (n > 0) Serial.printf("[App] 运行结束，收回 AI 程序占用的 %d 项资源\n", n);
  }
  run_app_[0] = 0;
  return false;
}

bool ProgramStore::abort_run() {
  if (!run_busy_) return false;
  run_busy_ = false;
  run_ready_ = false;
  run_stall_ticks_ = 0;
  /* MIG(ML-0270)：主动停下**不回滚、不记 crashed** —— 用户按 STOP 或卸载前收尾
   * 都不是程序的错。但要把原因记下来，否则日志里"它为什么突然不跑了"无从解释。 */
  last_stop_ = StopReason::ABORTED;
  last_insns_ = run_res_.insns;
  last_elapsed_ms_ = run_res_.elapsed_ms;
  /* 🔴 v0.8.65：被主动停下**同样**要收回资源 ——
   * 用户按 STOP 之后马上按"说话"，如果不收，录音还是拿不到。 */
  if (arbiter_) capability_release_all(arbiter_, OWNER_AI_PROGRAM);
  run_app_[0] = 0;
  return true;
}

bool ProgramStore::list(JsonDocument& out) {
  out.clear();
  JsonDocument m;
  load_manifest(m);
  JsonArray arr = out["apps"].to<JsonArray>();
  JsonObject apps = m["apps"].as<JsonObject>();
  for (JsonPair kv : apps) {
    JsonObject a = arr.add<JsonObject>();
    a["app_id"] = kv.key().c_str();
    a["active"] = kv.value()["active"] | -1;
    a["prev"] = kv.value()["prev"] | -1;
    /* MIG(ML-0269)：把生命周期状态如实报出来。
     * 此前这里硬编码 status="active" —— 一个**永远说 active** 的字段，
     * 于是 `APPS` 看不出任何应用已经崩过或被挡。 */
    a["status"] = kv.value()["status"] | "active";
    const bool blocked = (kv.value()["boot_blocked"] | false) == true;
    a["boot_blocked"] = blocked;
    if (blocked) a["boot_blocked_reason"] = kv.value()["boot_blocked_reason"] | "";
  }
  /* MIG(ML-0270)：附上"当前运行槽"的状态。
   * 为什么放在同一个响应里：`APPS` 是用户唯一能一眼看全的地方，
   * 而"哪个在跑 / 上次为什么停"与"装了什么"是同一个问题的两面。 */
  out["running"] = run_busy_ ? (const char*)run_app_ : "";
  out["running_ticks"] = run_ticks_;
  out["last_stop"] = stop_reason_name(last_stop_);
  out["last_insns"] = last_insns_;
  out["last_elapsed_ms"] = last_elapsed_ms_;
  out["limits"]["max_elapsed_ms"] = run_limits_.max_elapsed_ms;
  out["limits"]["max_ticks"] = run_limits_.max_ticks;
  return true;
}

bool ProgramStore::remove_app(const char* app_id) {
  if (!app_id || !app_id[0]) return false;

  /* MIG(ML-0271)：删掉正在跑的那个应用，必须**先把它停下来**。
   *
   * 实测缺口：运行期用的是内存里的 `run_prog_` 副本，所以 `remove_app()`
   * 删掉版本 blob 与 manifest 条目之后，那个程序**照样在跑** ——
   * 还在点灯、还在发 HID 报告 —— 直到跑完或撞上配额（默认可达 1 小时）。
   * `tick()` 结束时会去 load_manifest 记账，发现 app 已不存在于是静默返回，
   * 所以**没有任何地方会提示用户"它其实还在跑"**。
   *
   * 用户的心智模型是"删掉 = 它没了"。让一个已删除的程序继续驱动硬件
   * 违背这个模型，而且没有任何可见迹象。 */
  if (run_busy_ && strcmp(run_app_, app_id) == 0) {
    Serial.printf("[App] %s 正在运行 —— 先停止它再删除\n", app_id);
    abort_run();
  }

  JsonDocument m;
  load_manifest(m);
  JsonObject app = m["apps"][app_id].as<JsonObject>();
  if (!app.isNull()) {
    JsonArray ver = app["versions"].as<JsonArray>();
    for (JsonVariantConst v : ver) {
      char path[64];
      path_of(path, sizeof(path), app_id, v.as<int>());
      LittleFS.remove(path);
    }
    m["apps"].as<JsonObject>().remove(app_id);
    save_manifest(m);
    return true;
  }
  return false;
}

bool ProgramStore::rollback_app(const char* app_id) {
  if (!app_id || !app_id[0]) return false;
  if (run_busy_ && strcmp(run_app_, app_id) == 0) {
    abort_run();
  }
  JsonDocument m;
  load_manifest(m);
  JsonObject app = m["apps"][app_id].as<JsonObject>();
  if (app.isNull()) return false;
  int active = app["active"] | -1;
  int prev = app["prev"] | -1;
  if (prev < 0) return false;
  app["active"] = prev;
  app["prev"] = active;
  app["status"] = "rolled_back";
  app["boot_blocked"] = false;
  app.remove("boot_blocked_reason");
  return save_manifest(m);
}

bool ProgramStore::is_running(const char* app_id) {
  if (!run_busy_ || !app_id) return false;
  return strcmp(run_app_, app_id) == 0;
}

int ProgramStore::count() {
  JsonDocument m;
  load_manifest(m);
  return m["apps"].as<JsonObject>().size();
}
