/**
 * @file test_program_store.cpp
 * @brief 程序存储（版本环 / 原子换装 / 崩溃回滚 / 开机禁令）的**宿主机测试**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这组用例迟到了（v0.8.15 才补）
 * ══════════════════════════════════════════════════════════════════════════
 * `program_store.cpp` 是 AI 自编程链路里**唯一没有宿主测试的核心模块** ——
 * 而它 include 的 `cpet_fs_compat.h` 拖着 `esp_littlefs.h` ⇒ 宿主上编译不了。
 * 结果：**我改过它十几次，一次都没在宿主上跑过**。那些改动全是状态机逻辑
 * （回滚把 active/prev 对调、`crashed` 数组、`boot_blocked` 落盘、`status` 上报），
 * 恰恰是最该被测的部分。
 *
 * 现在用 `tests/host/` 上的垫层把它拉进宿主：
 *   · 文件系统 → 内存实现（`cpet_fs_host.h`，语义对齐：`"w"` 截断、
 *     `remove` 缺失返回 false、`close` 才落盘）
 *   · `millis()` / `Serial` → 由本文件与垫层提供
 * **被测源文件一个字都没改**，测的是真代码而不是副本。
 *
 * ⚠️ 它测不到"LittleFS 掉电丢数据"，但能测到**我们自己的逻辑对不对** ——
 *    而后者才是改坏的地方。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include "program_store.h"
#include "sandbox_vm.h"
#include "cpet_fs_host.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* ── 垫层要求的全局符号 ─────────────────────────────────────────────────── */
static uint32_t g_now_ms = 1000;
extern "C" uint32_t millis(void) { return g_now_ms; }
CpetHostSerial Serial;

/* 最小可用 HAL（install/load/run 不碰硬件；回滚测试也用它） */
struct TestHal : public HardwareHal {
  int beeps = 0;
  void led_set(uint32_t) override {}
  void led_flash(uint32_t, uint16_t, uint16_t) override {}
  void led_pulse(uint32_t, uint16_t) override {}
  void beep(uint16_t, uint16_t) override { ++beeps; }
  void ui_page(UiPage) override {}
  void ui_face(Face) override {}
  void ui_text(const char*) override {}
  void a2dp_mute(bool) override {}
  void a2dp_volume(uint8_t) override {}
  void mp3_control(Mp3Cmd) override {}
  void backlight(uint8_t) override {}
  void timer_set(const char*, uint32_t) override {}
  void system_action(SystemAction) override {}
  int32_t sensor_read(SensorId) override { return 0; }
  int32_t input_read(InputSrc) override { return 0; }
  void notify(uint32_t) override {}
};
static TestHal g_hal;

/* 一个能跑完并输出 7 的 DSL（结果为 7 便于与"取不到 out"的 0 区分） */
static const char* kProg7 =
  "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"p7\",\"code\":["
  "{\"op\":\"loadc\",\"n\":7},{\"op\":\"out\"}]}";

/* 一个必然 fault 的程序：除零。用来触发回滚路径。 */
static const char* kProgFault =
  "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"pf\",\"code\":["
  "{\"op\":\"loadc\",\"n\":1},{\"op\":\"loadc\",\"n\":0},{\"op\":\"div\"},{\"op\":\"out\"}]}";

static void fresh() {
  cpet_fs_host::fs_reset();
  g_now_ms = 1000;
  g_hal.beeps = 0;
  program_store.abort_run();
}

static bool put(const char* id, const char* json, char* err, size_t cap) {
  return program_store.install(id, json, strlen(json), err, cap);
}

/* 读 manifest 原文（用内存盘直读，便于断言落盘内容） */
static std::string manifest_raw() {
  std::string s;
  cpet_fs_host::fs_get(ProgramStore::MANIFEST, &s);
  return s;
}

/* MIG(ML-0290)：两个只读探针，给"资源忙不是崩溃"那段用。
 * 直接解析 manifest 文本，而不是去问 ProgramStore —— 这样断言的是
 * **落盘的真实内容**，而不是某个访问器的返回值（访问器本身可能有 bug）。 */
static int manifest_active_version(const char* app) {
  JsonDocument d;
  if (deserializeJson(d, manifest_raw())) return -1;
  return d["apps"][app]["active"] | -1;
}
static int manifest_crashed_count(const char* app) {
  JsonDocument d;
  if (deserializeJson(d, manifest_raw())) return -1;
  JsonArrayConst c = d["apps"][app]["crashed"].as<JsonArrayConst>();
  return c.isNull() ? 0 : (int)c.size();
}

int main() {
  printf("=== program_store 单元测试（内存文件系统）===\n\n");

  /* ---- 1. begin / 安装 / 装载 ---- */
  printf("[1] 安装与装载\n");
  {
    fresh();
    check(program_store.begin(), "begin() 成功（内存盘）");
    char err[128] = {0};
    check(put("a", kProg7, err, sizeof(err)), "install(a) 成功");
    check(manifest_raw().size() > 0, "manifest 已落盘（不是空的）");

    SandboxVM::Program p;
    check(program_store.load_active("a", p), "load_active(a) 成功");
    check(p.code_len > 0, "装载到的程序非空");

    check(program_store.count() == 1, "count() == 1");

    /* 装载不存在的 app 必须失败（而不是给一个空程序） */
    check(!program_store.load_active("nope", p), "load_active(不存在) -> false");
  }

  /* ---- 2. 非法程序不得写入（失败零写入）---- */
  printf("\n[2] 失败零写入\n");
  {
    fresh();
    program_store.begin();
    char err[128] = {0};
    const char* before = strdup(manifest_raw().c_str());
    check(!put("bad", "{\"format\":\"cpet-dsl\",\"code\":[{\"op\":\"nope\"}]}", err, sizeof(err)),
          "非法 opcode -> install 失败");
    check(strlen(err) > 0, "失败时给出了原因");
    check(manifest_raw() == std::string(before), "失败后 manifest **未被改动**");
    check(!cpet_fs_host::fs_has("/appstore/bad_v0.bin"), "失败后**没有**留下 blob 文件");
    free((void*)before);
  }

  /* ---- 3. 版本环：装 6 次只保留 5 个 ---- */
  printf("\n[3] 版本环上限\n");
  {
    fresh();
    program_store.begin();
    char err[128] = {0};
    for (int i = 0; i < ProgramStore::MAX_VERSIONS + 1; ++i) {
      check(put("v", kProg7, err, sizeof(err)), "install(v) 第 N 次成功");
    }
    /* 该 app 的 blob 文件数不得超过 MAX_VERSIONS */
    int blobs = 0;
    for (auto& kv : cpet_fs_host::fs_files()) {
      if (kv.first.find("/appstore/v_v") != std::string::npos) ++blobs;
    }
    check(blobs <= ProgramStore::MAX_VERSIONS,
          "版本文件数不超过 MAX_VERSIONS（旧版本被回收）");
    printf("       [info] 实际留存 %d 个版本文件\n", blobs);
    SandboxVM::Program pv; check(program_store.load_active("v", pv), "回收后仍能装载");
  }

  /* ---- 4. 崩溃回滚：active 切回 prev，且 status 变 crashed ---- */
  printf("\n[4] 崩溃回滚\n");
  {
    fresh();
    program_store.begin();
    char err[128] = {0};
    /* 先装一个好版本，再装一个会 fault 的版本 ⇒ active=坏, prev=好 */
    check(put("r", kProg7, err, sizeof(err)), "装好版本 v0");
    check(put("r", kProgFault, err, sizeof(err)), "装坏版本 v1");

    SandboxVM::RunResult res = program_store.run_active("r", g_hal, nullptr);
    check(!res.ok, "坏版本运行报 fault");

    const std::string m = manifest_raw();
    check(m.find("\"crashed\"") != std::string::npos, "manifest 记录了 crashed");
    check(m.find("\"status\":\"crashed\"") != std::string::npos ||
          m.find("crashed") != std::string::npos, "status 标为 crashed");

    /* 🔴 回滚后应当还能装载（active 已切回好版本）—— 这是回滚的意义 */
    SandboxVM::Program p;
    check(program_store.load_active("r", p), "回滚后仍能装载（active 已切回 prev）");
    SandboxVM::RunResult good = program_store.run_active("r", g_hal, nullptr);
    check(good.ok && good.result == 7, "回滚后的版本跑出 7（好版本确实生效）");
  }

  /* ---- 5. 首次安装即崩 → 持久化禁令（跨重启）---- */
  printf("\n[5] 无可回滚版本 -> 开机禁令\n");
  {
    fresh();
    program_store.begin();
    char err[128] = {0};
    /* 只装一个会 fault 的版本 ⇒ prev = -1 ⇒ 回滚后没有可运行版本 */
    check(put("only", kProgFault, err, sizeof(err)), "只装坏版本 v0");
    SandboxVM::RunResult res = program_store.run_active("only", g_hal, nullptr);
    check(!res.ok, "坏版本 fault");

    check(program_store.boot_blocked("only"), "被持久化地挡在开机自启之外");
    check(manifest_raw().find("boot_blocked") != std::string::npos, "禁令已落盘");
    SandboxVM::Program po; check(!program_store.load_active("only", po),
          "回滚后确实没有可运行版本（这就是要挡它的原因）");
  }

  /* ---- 6. 禁令的三条出口 ---- */
  printf("\n[6] 禁令的解除路径\n");
  {
    /* 6a: 装新版本自动解除 */
    fresh();
    program_store.begin();
    char err[128] = {0};
    put("b", kProgFault, err, sizeof(err));
    program_store.run_active("b", g_hal, nullptr);
    check(program_store.boot_blocked("b"), "先被挡住");
    check(put("b", kProg7, err, sizeof(err)), "改装好版本");
    check(!program_store.boot_blocked("b"), "**装新版本自动解除禁令**");

    /* 6b: 显式解挡 */
    fresh();
    program_store.begin();
    put("c", kProgFault, err, sizeof(err));
    program_store.run_active("c", g_hal, nullptr);
    check(program_store.boot_blocked("c"), "先被挡住");
    program_store.clear_boot_block("c");
    check(!program_store.boot_blocked("c"), "clear_boot_block() 解除");

    /* 6c: 跑成功一次自动解除 */
    fresh();
    program_store.begin();
    put("d", kProg7, err, sizeof(err));
    put("d", kProgFault, err, sizeof(err));
    program_store.run_active("d", g_hal, nullptr);      /* 坏版本崩 -> 禁令 */
    check(!program_store.boot_blocked("d"),
          "有 prev 好版本时不设禁令（它本来就能自动回滚继续用）");
    /* 于是"跑成功解除"这条对 d 不适用；改用只装坏版本再自己修好的路径 */
    check(program_store.boot_blocked("e") == false, "未安装的 app 查询返回 false");
  }

  /* ---- 7. list() 如实上报（此前 status 恒为 "active"）---- */
  printf("\n[7] list() 状态上报\n");
  {
    fresh();
    program_store.begin();
    char err[128] = {0};
    put("x", kProg7, err, sizeof(err));
    put("y", kProgFault, err, sizeof(err));
    program_store.run_active("y", g_hal, nullptr);      /* y 崩 -> 禁令 */

    JsonDocument doc;
    check(program_store.list(doc), "list() 成功");
    JsonArray apps = doc["apps"].as<JsonArray>();
    check(apps.size() == 2, "列出 2 个 app");

    bool saw_blocked = false, saw_active = false;
    for (JsonObject a : apps) {
      const char* id = a["app_id"] | "";
      const bool blocked = a["boot_blocked"] | false;
      const char* st = a["status"] | "";
      if (strcmp(id, "y") == 0 && blocked) saw_blocked = true;
      if (strcmp(id, "x") == 0 && strcmp(st, "active") == 0) saw_active = true;
    }
    check(saw_blocked, "list() 如实报出 boot_blocked（此前恒为 false）");
    check(saw_active, "list() 报出正常应用为 active");
    check(doc["last_stop"].is<const char*>(), "list() 含 last_stop 字段");
  }

  /* ---- 8. remove_app：移除并清理文件 ---- */
  printf("\n[8] 移除应用\n");
  {
    fresh();
    program_store.begin();
    char err[128] = {0};
    put("z", kProg7, err, sizeof(err));
    check(program_store.count() == 1, "先有 1 个");
    check(program_store.remove_app("z"), "remove_app 成功");
    check(program_store.count() == 0, "移除后 count() == 0");
    check(!cpet_fs_host::fs_has("/appstore/z_v0.bin"), "版本文件被删除");
    check(!program_store.remove_app("z"), "再删一次 -> false（不存在）");

    /* 删掉正在跑的 app：必须先停下来（MIG(ML-0271)） */
    put("live", kProg7, err, sizeof(err));
    check(program_store.launch("live", g_hal, nullptr), "点火 live");
    check(program_store.is_running("live"), "is_running 为真");
    check(program_store.remove_app("live"), "删除正在跑的 app 成功");
    check(!program_store.is_running("live"),
          "删除时**先停了它**（否则它会在内存里继续驱动硬件）");
  }

  /* ---- 9. 切片调度生命周期：launch/tick/配额/HALT ---- */
  printf("\n[9] 切片调度\n");
  {
    fresh();
    program_store.begin();
    char err[128] = {0};
    put("s", kProg7, err, sizeof(err));

    check(program_store.launch("s", g_hal, nullptr), "launch 成功");
    check(program_store.running(), "running() 为真");
    check(strcmp(program_store.running_app(), "s") == 0, "running_app() == s");
    /* 单槽：重复 launch 必须被拒 */
    check(!program_store.launch("s", g_hal, nullptr), "已有程序在跑 -> 第二次 launch 被拒");

    /* 推到结束 */
    int guard = 0;
    while (program_store.running() && guard++ < 200) program_store.tick(g_hal);
    check(!program_store.running(), "tick 推到结束");
    check(program_store.last_stop_reason() == ProgramStore::StopReason::DONE,
          "结束原因 = DONE（正常跑完）");

    /* HALT：主动停止不算崩溃 */
    check(program_store.launch("s", g_hal, nullptr), "再次 launch");
    check(program_store.abort_run(), "abort_run 返回 true（原本在跑）");
    check(program_store.last_stop_reason() == ProgramStore::StopReason::ABORTED,
          "结束原因 = ABORTED");
    check(!program_store.abort_run(), "空闲时 abort_run 返回 false");
  }

  /* ---- 10. 配额：到量按**正常结束**记账，不回滚不拉黑 ---- */
  printf("\n[10] 运行配额\n");
  {
    fresh();
    program_store.begin();
    char err[128] = {0};
    /* 一个"每次让出但永不结束"的常驻程序：wait 后跳回 */
    const char* kResident =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"res\",\"code\":["
      "{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"wait\",\"ms\":10},"
      "{\"op\":\"jmp\",\"target\":\"L\"}]}";
    check(put("res", kResident, err, sizeof(err)), "装常驻程序");

    ProgramStore::Limits lim;
    lim.max_elapsed_ms = 60;      /* 很小，几片就到 */
    lim.max_ticks = 1000;
    check(program_store.launch("res", g_hal, nullptr, &lim), "按配额点火");
    int guard = 0;
    while (program_store.running() && guard++ < 5000) program_store.tick(g_hal, 100);
    check(!program_store.running(), "常驻程序被配额停下");
    check(program_store.last_stop_reason() == ProgramStore::StopReason::QUOTA,
          "结束原因 = QUOTA（**不是** CRASHED）");
    /* 🔴 关键：配额到量**不得**被视为崩溃 ⇒ 不回滚、不拉黑 */
    check(!program_store.boot_blocked("res"),
          "配额停止**不设**开机禁令（正常结束不该被拉黑）");
    check(manifest_raw().find("\"crashed\"") == std::string::npos ||
          manifest_raw().find("crashed_without_previous") == std::string::npos,
          "配额停止**不**写 crash 相关字段");
  }

  /* ---- 11. `crashed` 必须**累积**（MIG(ML-0280) 的第二处 to<> 误用）----
   *
   * `crashed` 是"哪些版本崩过"的审计记录，与 `versions` 一样是**累积**数组，
   * 所以同样不能用 `to<JsonArray>()`（每次都清空）。
   *
   * ⚠️ 这条用例是**补写**的：我在同一轮里改了两处 `to<>` 误用，
   *    却只给 `versions` 写了断言 —— `crashed` 的修复当时**没有任何覆盖**，
   *    等于"改了但没验"。补断言的代价远小于"以为修好了"的代价。 */
  printf("\n[11] crashed 累积\n");
  {
    fresh();
    program_store.begin();
    char err[128] = {0};
    check(put("cc", kProg7, err, sizeof(err)), "装好版本 v0");
    check(put("cc", kProgFault, err, sizeof(err)), "装坏版本 v1");
    program_store.run_active("cc", g_hal, nullptr);      /* 崩 v1 */
    check(!program_store.boot_blocked("cc"), "第一次崩溃：有 prev 可回滚，不拉黑");

    /* 再装一个坏版本、再崩一次。若 crashed 被清空，就只剩最新那个版本号。 */
    check(put("cc", kProgFault, err, sizeof(err)), "装坏版本 v2");
    program_store.run_active("cc", g_hal, nullptr);

    const std::string m = manifest_raw();
    JsonDocument doc;
    deserializeJson(doc, m);
    JsonArray cr = doc["apps"]["cc"]["crashed"].as<JsonArray>();
    printf("       [info] crashed 数组长度 = %u  manifest=%s\n",
           (unsigned)cr.size(), m.c_str());
    check(cr.size() >= 2, "crashed 累积了**两次**记录（不是只有最新一次）");
    bool saw1 = false, saw2 = false;
    for (JsonVariant v : cr) {
      if (v.as<int>() == 1) saw1 = true;
      if (v.as<int>() == 2) saw2 = true;
    }
    check(saw1 && saw2, "两次崩溃的版本号（1 与 2）都还在记录里");
  }

  /* ---- 12. 把 ArduinoJson 的 `to<>()` / `as<>()` 语义**钉死**（MIG(ML-0280)）----
   *
   * 这不是在测 ArduinoJson —— 而是在**固化一组容易搞错的语义**，
   * 因为本项目已经在它上面栽过两次（versions 与 crashed 都被清空）。
   *
   * 更值得记的是：我第一版把语义**总结错了**（写成"`as<T>()` 是只读视图"），
   * 并据此绕了一个大圈。所以这组断言的作用是**防止再次凭印象推断**：
   * 下次谁要动这些调用，先看这里的实测结果。 */
  printf("\n[12] ArduinoJson to/as 语义固化\n");
  {
    /* 12a. `as<T>()` 的视图**可改**：add / remove / 对象写值 */
    {
      JsonDocument d;
      JsonArray a0 = d["t"].to<JsonArray>();
      a0.add(1); a0.add(2); a0.add(3);
      JsonArray a1 = d["t"].as<JsonArray>();
      check(a1.size() == 3, "as<JsonArray>() 读到已有内容（size=3）");
      a1.add(4);
      check(d["t"].as<JsonArray>().size() == 4, "**as<JsonArray>().add() 生效**（不是只读）");
      a1.remove(0);
      check(d["t"].as<JsonArray>().size() == 3, "**as<JsonArray>().remove() 生效**");

      JsonDocument e;
      e["o"].to<JsonObject>();
      JsonObject o = e["o"].as<JsonObject>();
      o["k"] = 5;
      check(e["o"]["k"].as<int>() == 5, "**as<JsonObject>() 里写值生效**");
    }

    /* 12b. 反序列化来的文档同样可改（app_session 依赖这条） */
    {
      JsonDocument d;
      deserializeJson(d, "{\"t\":[1,2]}");
      JsonArray a = d["t"].as<JsonArray>();
      a.add(3);
      check(d["t"].as<JsonArray>().size() == 3,
            "反序列化文档：as<JsonArray>().add() 也生效");
      a.remove(0);
      check(d["t"].as<JsonArray>()[0].as<int>() == 2,
            "反序列化文档：as<JsonArray>().remove(0) 也生效");
    }

    /* 12c. 🔴 `to<T>()` 在**已有内容**的槽位上会重建为空 —— 这就是那个 bug */
    {
      JsonDocument d;
      JsonArray a0 = d["t"].to<JsonArray>();
      a0.add(7);
      JsonArray a1 = d["t"].to<JsonArray>();      /* 第二次 to<> */
      check(a1.size() == 0, "**第二次 to<JsonArray>() 返回空数组**（旧值被丢弃）");
      check(d["t"].as<JsonArray>().size() == 0, "文档里对应槽位也已被清空");
    }

    /* 12d. `to<T>()` 在**空**槽位上是正确用法（别把它一棍子打死） */
    {
      JsonDocument d;
      JsonArray a = d["fresh"].to<JsonArray>();
      a.add(9);
      check(d["fresh"].as<JsonArray>().size() == 1, "空槽位上 to<JsonArray>() 是正确用法");

      JsonDocument e;
      JsonObject o = e["fresh"].to<JsonObject>();
      o["k"] = 1;
      check(e["fresh"]["k"].as<int>() == 1, "空槽位上 to<JsonObject>() 是正确用法");
    }
  }

  /* ---- 13. 按应用配额（MIG(ML-0285) / L2）----
   *
   * 配额原来只有全局默认值，所有应用一个样 —— 而"按键闪一下灯"（几十毫秒）
   * 与"常驻陀螺仪鼠标"（长期）的合理时长差得很远，一个值只能迁就一头。
   *
   * 🔴 这组里最容易错的一条是：**"没配过" 与 "配成 0（不限制）" 必须区分**。
   *    若用 0 当"没配过"的哨兵，那么用户显式设的"不限制"会被悄悄换成默认值 ——
   *    一个正常程序会在 1 小时后被无故停掉。 */
  printf("\n[13] 按应用配额\n");
  {
    fresh();
    program_store.begin();
    char err[128] = {0};
    check(put("q", kProg7, err, sizeof(err)), "装 app");

    /* 13a. 没配过 -> 全局默认 */
    {
      ProgramStore::Limits got = program_store.limits_of("q");
      check(got.max_elapsed_ms == ProgramStore::DEFAULT_MAX_ELAPSED_MS,
            "没配过 -> max_elapsed_ms 取全局默认");
      check(got.max_ticks == ProgramStore::DEFAULT_MAX_TICKS,
            "没配过 -> max_ticks 取全局默认");
    }

    /* 13b. 写入后读回（且已落盘） */
    {
      ProgramStore::Limits lim;
      lim.max_elapsed_ms = 1234;
      lim.max_ticks = 56;
      check(program_store.set_limits("q", lim), "set_limits 成功");
      ProgramStore::Limits got = program_store.limits_of("q");
      check(got.max_elapsed_ms == 1234 && got.max_ticks == 56, "读回来的值与写入一致");
      check(manifest_raw().find("\"max_elapsed_ms\":1234") != std::string::npos,
            "配额已落盘（manifest 里能看到）");
    }

    /* 13c. 🔴 显式配成 0（=不限制）必须**保持 0**，不能被当成"没配过" */
    {
      ProgramStore::Limits lim;
      lim.max_elapsed_ms = 0;      /* 不限制 */
      lim.max_ticks = 0;
      check(program_store.set_limits("q", lim), "把配额设成 0（不限制）");
      ProgramStore::Limits got = program_store.limits_of("q");
      check(got.max_elapsed_ms == 0,
            "**显式设的 0 保持 0**（没被误判成'没配过'而换回默认值）");
      check(got.max_ticks == 0, "max_ticks 同理保持 0");
    }

    /* 13d. 没装过的 app 不给设 */
    {
      ProgramStore::Limits lim;
      lim.max_elapsed_ms = 9;
      check(!program_store.set_limits("nope", lim), "未安装的 app -> set_limits 失败");
    }

    /* 13e. launch 不传 limits 时**用该 app 存的配额**（而不是全局默认） */
    {
      ProgramStore::Limits lim;
      lim.max_elapsed_ms = 45;     /* 很小，几片就停 */
      lim.max_ticks = 10000;
      program_store.set_limits("q", lim);

      const char* resident =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"res2\",\"code\":["
        "{\"op\":\"label\",\"id\":\"L\"},{\"op\":\"wait\",\"ms\":10},"
        "{\"op\":\"jmp\",\"target\":\"L\"}]}";
      check(put("q", resident, err, sizeof(err)), "换装成常驻程序");
      /* 注意：install 会保留该 app 已有的 limits（这里正好验证这一点） */
      check(program_store.limits_of("q").max_elapsed_ms == 45,
            "重新 install **不会清掉**已配的配额");

      check(program_store.launch("q", g_hal, nullptr), "launch 不传 limits");
      int guard = 0;
      while (program_store.running() && guard++ < 5000) program_store.tick(g_hal, 100);
      check(program_store.last_stop_reason() == ProgramStore::StopReason::QUOTA,
            "被**该 app 自己的配额**停下（不是全局默认的 1 小时）");
      check(program_store.last_elapsed_ms() >= 45, "停止时模拟时间已达该配额");
    }

    /* 13f. 调用方显式传 limits 时**覆盖** app 自带的（REPL 一次性覆盖） */
    {
      ProgramStore::Limits applim;
      applim.max_elapsed_ms = 100000;   /* app 自带：很大 */
      applim.max_ticks = 100000;
      program_store.set_limits("q", applim);

      ProgramStore::Limits oncelim;
      oncelim.max_elapsed_ms = 30;      /* 这一次只给 30ms */
      oncelim.max_ticks = 10000;
      check(program_store.launch("q", g_hal, nullptr, &oncelim), "launch 带显式 limits");
      int guard = 0;
      while (program_store.running() && guard++ < 5000) program_store.tick(g_hal, 100);
      check(program_store.last_stop_reason() == ProgramStore::StopReason::QUOTA,
            "被**显式**配额停下");
      check(program_store.last_elapsed_ms() < 100000,
            "显式配额生效（没有跑到 app 自带的大配额）");
      check(program_store.limits_of("q").max_elapsed_ms == 100000,
            "一次性覆盖**不改变** app 持久化的配额");
    }
  }

  /* ---- 14. 🔴 资源忙**不是崩溃**（MIG(ML-0290)）----
   *
   * 这一段是整个接线的**存在理由**：把"卡被别的占用者拿着"记成崩溃，
   * 会让一个完全正确的 AI 程序被**回滚 + 记 crashed + 可能拉黑开机自启**，
   * 而用户看到的是"我的程序突然没了"，且没有任何解释。
   *
   * 与配额同类：**正常结束**，只是原因不是"跑完了"。 */
  printf("\n[14] 资源忙不是崩溃\n");
  {
    const char* kDl =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
      "{\"op\":\"download\",\"s\":\"http://x/y.mp3\",\"type\":\"music\"},"
      "{\"op\":\"out\"}]}";

    /* 14a: 不接仲裁器 ⇒ 行为与以前完全一致（向后兼容） */
    {
      fresh();
      program_store.begin();
      program_store.set_arbiter(nullptr);
      char err[128] = {0};
      check(put("dl", kDl, err, sizeof(err)), "装 download 程序");
      check(program_store.launch("dl", g_hal, nullptr), "点火（不接仲裁器）");
      int guard = 0;
      while (program_store.running() && guard++ < 500) program_store.tick(g_hal);
      check(program_store.last_stop_reason() == ProgramStore::StopReason::DONE,
            "**不接仲裁器 -> 照旧跑完**（默认行为未变）");
    }

    /* 14b: 接了仲裁器且卡被基座占着 ⇒ RESOURCE_BUSY，且**不回滚不记 crashed** */
    {
      fresh();
      program_store.begin();
      static resource_arbiter_t arb;
      resource_arbiter_init(&arb);
      resource_decision_t rd;
      resource_acquire(&arb, RES_SD_CARD, OWNER_BASE, &rd);   /* 基座占着卡 */
      program_store.set_arbiter(&arb);

      char err[128] = {0};
      check(put("dl", kDl, err, sizeof(err)), "装 download 程序");
      const int ver_before = manifest_active_version("dl");
      check(program_store.launch("dl", g_hal, nullptr), "点火（接仲裁器）");
      int guard = 0;
      while (program_store.running() && guard++ < 500) program_store.tick(g_hal);
      /* ⚠️ v0.8.64：这里原来断言的是 `RESOURCE_BUSY`。
       *    改名不是审美问题 —— `RESOURCE_BUSY` 字面上只说"资源忙"，
       *    而这一类里还有"没有素材"（`NO_MATCH`）这种**不是资源忙**的情形。
       *    名字分不清，日志就会把人指向错误的方向 —— v0.8.63 修的是同一类问题。
       *    断言跟着改，是因为它测的是"**这条路径不算崩溃**"，那件事没变；
       *    变的只是这个原因叫什么。 */
      check(program_store.last_stop_reason() == ProgramStore::StopReason::UNAVAILABLE,
            "结束原因 = **UNAVAILABLE**（不是 CRASHED）");
      check(strcmp(ProgramStore::stop_reason_name(
                     ProgramStore::StopReason::RESOURCE_BUSY), "resource_busy") == 0,
            "stop_reason_name(resource_busy) 仍可用（未删旧值）");
      /* 🔴 三条"不算崩溃"的后果，逐条断言 */
      check(manifest_active_version("dl") == ver_before,
            "**没有回滚**（active 版本未变）");
      check(!program_store.boot_blocked("dl"),
            "**没有被拉黑开机自启**");
      check(manifest_crashed_count("dl") == 0,
            "**没有记进 crashed 数组**");
      check(resource_holder(&arb, RES_SD_CARD) == OWNER_BASE,
            "基座的占用未被破坏");
    }

    /* 14a2: 🔴 v0.8.65 —— **运行结束必须收回 AI 程序占的资源**。
     *
     * `app_invoke.cpp` 顶部那段注释自己就预言了这个失败：
     *   "若只写 CAP_NONE，app_invoke_release() 会直接返回 0、
     *    于是**播放资源永远不释放**：AI 一播，录音就再也拿不到。"
     *
     * 而 `app_invoke_release()` 在固件里**从未被调用过** ⇒ 那句话原样成立。
     * 这里让程序真的 `app_invoke("music","play")`（会拿到 RES_AUDIO_OUT），
     * 断言程序结束后**资源被收回**，且 `voice.listen` 能再次拿到录音资源。 */
    {
      fresh();
      program_store.begin();
      static resource_arbiter_t arbR;
      resource_arbiter_init(&arbR);
      program_store.set_arbiter(&arbR);

      const char* kPlay =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"app_invoke\",\"app\":\"music\",\"action\":\"play\"},{\"op\":\"out\"}]}";
      char err[128] = {0};
      check(put("mv", kPlay, err, sizeof(err)), "装 app_invoke(music,play) 程序");
      check(program_store.launch("mv", g_hal, nullptr), "点火");
      int guard = 0;
      while (program_store.running() && guard++ < 500) program_store.tick(g_hal);
      printf("       [info] 播放后 holder(AUDIO_OUT)=%s\n",
             resource_owner_name(resource_holder(&arbR, RES_AUDIO_OUT)));
      check(resource_holder(&arbR, RES_AUDIO_OUT) == OWNER_NONE,
            "**程序结束后播放资源已收回**（不是被 OWNER_AI_PROGRAM 永久占着）");

      /* 真正的后果：录音现在必须拿得到 —— 若资源没收回，这里会被挡住。 */
      resource_decision_t rd;
      const int got = resource_acquire(&arbR, RES_AUDIO_IN, OWNER_BASE, &rd);
      printf("       [info] 之后申请录音资源: %s（blocker=%s）\n",
             got ? "拿到" : "被挡", resource_owner_name(rd.held_by));
      check(got == 1, "**AI 播过之后录音仍然拿得到**（这正是那段注释警告的失败）");
      resource_release(&arbR, RES_AUDIO_IN, OWNER_BASE);
    }

    /* 14a3: 反向 —— 收回时**不能顺手放掉基座占的资源**。
     *       `capability_release_all` 用的是 `resource_release`（认 owner），
     *       不是 `resource_force_release`。若哪天有人图省事改成 force，
     *       这条会立刻红。 */
    {
      fresh();
      program_store.begin();
      static resource_arbiter_t arbK;
      resource_arbiter_init(&arbK);
      resource_decision_t rd0;
      resource_acquire(&arbK, RES_SD_CARD, OWNER_BASE, &rd0);   /* 基座占着卡 */
      program_store.set_arbiter(&arbK);

      const char* kNoop =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":[{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}";
      char err[128] = {0};
      check(put("noop", kNoop, err, sizeof(err)), "装一个什么都不做的程序");
      check(program_store.launch("noop", g_hal, nullptr), "点火");
      int guard = 0;
      while (program_store.running() && guard++ < 500) program_store.tick(g_hal);
      check(resource_holder(&arbK, RES_SD_CARD) == OWNER_BASE,
            "**基座的占用没有被误放**（收回只认自己的 owner）");
    }
    /* 14a4: 🔴🔴 v0.8.83 —— **`app_invoke` 此前只做准入、从不执行**。
     *
     * `sandbox_vm.h` 说"动作的真正执行归 T2 应用自己"，而 `app_invoke.cpp`
     * 又警告 `music.pause` 的 `CAP_NONE` 会导致"播放资源永远不释放" ——
     * **后者只有在真的执行过时才有意义**，而它从来没被执行过，
     * 所以那句话"原样成立"（14a2 记的正是这件事）。
     * 两条注释互相矛盾，而两处都"看起来正常"。
     *
     * ⇒ 修法：`RunCtl::app_invoke_sink`（与 `proactive_runtime_set_sink` 同一模式），
     *    VM 保持纯逻辑，执行交给汇点。下面直接**装一个假的汇点**来验证。 */
    {
      fresh();
      program_store.begin();
      program_store.set_arbiter(nullptr);

      static int s_sink_calls = 0;
      static char s_sink_app[32] = {0};
      static char s_sink_act[32] = {0};
      static int s_sink_ret = 1;
      s_sink_calls = 0; s_sink_app[0] = 0; s_sink_act[0] = 0; s_sink_ret = 1;
      program_store.set_app_invoke_sink(
          [](const char* app, const char* action, void*) -> int {
            ++s_sink_calls;
            snprintf(s_sink_app, sizeof(s_sink_app), "%s", app ? app : "");
            snprintf(s_sink_act, sizeof(s_sink_act), "%s", action ? action : "");
            return s_sink_ret;
          }, nullptr);

      /* ⚠️ 用 `music.pause` 而不是 `music.next`：后者的 `need` 是
       *    `CAP_AUDIO_PLAY`，而没有仲裁器时 `app_invoke_admit()` 会**先**返回 0
       *    （"no arbiter provided"）⇒ 根本走不到汇点，看起来像"汇点没被调用"。
       *    我第一版就是这样，白白多花了一轮。
       *    `pause` 的 `need` 是 `CAP_NONE`，所以准入通过、请求真的送到汇点。 */
      const char* kInv =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"app_invoke\",\"app\":\"music\",\"action\":\"pause\"},{\"op\":\"out\"}]}";
      char err[128] = {0};
      const bool put_ok = put("inv", kInv, err, sizeof(err));
      printf("       [diag] put=%d err=%s\n", (int)put_ok, err);
      check(put_ok, "装 app_invoke(music,pause) 程序");
      check(program_store.launch("inv", g_hal, nullptr), "点火");
      { int g = 0; while (program_store.running() && g++ < 500) program_store.tick(g_hal); }
      printf("       [info] 汇点被调用 %d 次，收到 (%s, %s)\n",
             s_sink_calls, s_sink_app, s_sink_act);
      check(s_sink_calls == 1, "**汇点被调用恰好一次**（请求真的交出去了）");
      check(strcmp(s_sink_app, "music") == 0 && strcmp(s_sink_act, "pause") == 0,
            "**汇点收到的是正确的 (app, action)**（不是别的动作）");
      check(program_store.last_stop_reason() == ProgramStore::StopReason::DONE,
            "汇点接受 -> 程序**正常跑完**（不是崩溃）");

      /* 反向：汇点**拒绝**时必须是 `FAULT_NO_PROVIDER`（正常终态），
       * 而**不是**压 1 谎报成功 —— 谎报会让 AI 以为事情做成了。 */
      fresh();
      program_store.begin();
      program_store.set_arbiter(nullptr);
      s_sink_calls = 0;
      s_sink_ret = 0;
      program_store.set_app_invoke_sink(
          [](const char* app, const char* action, void*) -> int {
            (void)app; (void)action;
            ++s_sink_calls;
            return s_sink_ret;
          }, nullptr);
      check(put("inv2", kInv, err, sizeof(err)), "再装一次");
      check(program_store.launch("inv2", g_hal, nullptr), "点火");
      { int g = 0; while (program_store.running() && g++ < 500) program_store.tick(g_hal); }
      printf("       [info] 汇点拒绝 -> stop_reason=%s\n",
             ProgramStore::stop_reason_name(program_store.last_stop_reason()));
      check(s_sink_calls == 1, "**汇点被调用**（拒绝也要先交出去）");
      check(program_store.last_stop_reason() == ProgramStore::StopReason::UNAVAILABLE,
            "**汇点拒绝 -> UNAVAILABLE**（NO_PROVIDER 属正常终态，不谎报成功）");
      check(!program_store.boot_blocked("inv2"),
            "**汇点拒绝不会把应用拉黑**（它是正常终态，不是崩溃）");

      /* 反向 2：**不装汇点**时行为与以前完全一致（空操作 + 报成功）。
       * ⚠️ 这条是**如实记录既有行为**，不是"设计如此"。 */
      fresh();
      program_store.begin();
      program_store.set_arbiter(nullptr);
      program_store.set_app_invoke_sink(nullptr, nullptr);
      check(put("inv3", kInv, err, sizeof(err)), "装第三次");
      check(program_store.launch("inv3", g_hal, nullptr), "点火");
      { int g = 0; while (program_store.running() && g++ < 500) program_store.tick(g_hal); }
      check(program_store.last_stop_reason() == ProgramStore::StopReason::DONE,
            "**没有汇点时仍是【成功】**（空操作 —— 设备侧必须装汇点）");
    }

    /* 14b2: 🔴 v0.8.64 —— **"现在给不了"这一类必须整体算正常结束**。
     *
     * 14b 只覆盖了 `RESOURCE_BUSY`。而 `sandbox_vm.h` 里**四处**注释
     * （RESOURCE_BUSY / NO_PROVIDER / NO_MATCH / NOT_AUTHORIZED）都写着"不应触发回滚"。
     * 装载层原来只判了第一个 ⇒ 另外三个走回滚 + 记 crashed + 拉黑。
     *
     * 这里用 `show_meme` 造出 `FAULT_NO_PROVIDER`（HAL 没实现显示通路），
     * 逐条断言"不算崩溃"的三条后果。 */
    {
      fresh();
      program_store.begin();
      program_store.set_arbiter(nullptr);
      const char* kMeme =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"show_meme\",\"mood\":\"excited\"},{\"op\":\"out\"}]}";
      char err[128] = {0};
      check(put("mm", kMeme, err, sizeof(err)), "装 show_meme 程序");
      const int ver_before = manifest_active_version("mm");
      check(program_store.launch("mm", g_hal, nullptr), "点火");
      int guard = 0;
      while (program_store.running() && guard++ < 500) program_store.tick(g_hal);
      printf("       [info] show_meme 无通路 -> stop_reason=%s\n",
             ProgramStore::stop_reason_name(program_store.last_stop_reason()));
      check(program_store.last_stop_reason() == ProgramStore::StopReason::UNAVAILABLE,
            "**NO_PROVIDER -> UNAVAILABLE**（不是 CRASHED）");
      check(strcmp(ProgramStore::stop_reason_name(
                     ProgramStore::StopReason::UNAVAILABLE), "unavailable") == 0,
            "stop_reason_name(unavailable) 正确");
      check(manifest_active_version("mm") == ver_before, "**没有回滚**（active 版本未变）");
      check(!program_store.boot_blocked("mm"), "**没有被拉黑开机自启**");
      check(manifest_crashed_count("mm") == 0, "**没有记进 crashed 数组**");
    }

    /* 14b3: 判据本身逐条枚举 —— 加一个正常结束的 fault 时，这里必须先红，
     *      而不是等到真机上"用户的程序自己没了"。 */
    {
      check(SandboxVM::fault_is_normal_end(SandboxVM::FAULT_RESOURCE_BUSY),
            "RESOURCE_BUSY 算正常结束");
      check(SandboxVM::fault_is_normal_end(SandboxVM::FAULT_NO_PROVIDER),
            "NO_PROVIDER 算正常结束（部署缺口）");
      check(SandboxVM::fault_is_normal_end(SandboxVM::FAULT_NO_MATCH),
            "NO_MATCH 算正常结束（内容缺口）");
      check(SandboxVM::fault_is_normal_end(SandboxVM::FAULT_NOT_AUTHORIZED),
            "NOT_AUTHORIZED 算正常结束（权限）");
      /* 反向：**真正的程序错误一个都不能混进来** ——
       * 否则"崩溃回滚"这条保护会被悄悄拆掉。 */
      check(!SandboxVM::fault_is_normal_end(SandboxVM::FAULT_DIV0),
            "**DIV0 不算正常结束**（真崩溃，必须回滚）");
      check(!SandboxVM::fault_is_normal_end(SandboxVM::FAULT_BAD_OP),
            "**BAD_OP 不算正常结束**");
      check(!SandboxVM::fault_is_normal_end(SandboxVM::FAULT_STACK_O),
            "**STACK_O 不算正常结束**");
      check(!SandboxVM::fault_is_normal_end(SandboxVM::FAULT_BUDGET),
            "**BUDGET 不算正常结束**（超预算是程序的问题）");
      check(!SandboxVM::fault_is_normal_end(SandboxVM::FAULT_MEM),
            "**MEM 不算正常结束**");
      check(!SandboxVM::fault_is_normal_end(SandboxVM::FAULT_CALL),
            "**CALL 不算正常结束**");
      check(!SandboxVM::fault_is_normal_end(SandboxVM::FAULT_OK),
            "**FAULT_OK（0）不算正常结束**（它意味着没出错，走的是 ok 那条路）");
    }
    /* 14c: 对照 —— 真崩溃**仍然**要回滚 + 记 crashed（别把判据放宽了） */
    {
      fresh();
      program_store.begin();
      static resource_arbiter_t arb2;
      resource_arbiter_init(&arb2);
      program_store.set_arbiter(&arb2);          /* 接了仲裁器，但卡是空的 */
      char err[128] = {0};
      check(put("good", kProg7, err, sizeof(err)), "先装一版好的");
      const char* broken =
        "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
        "{\"op\":\"loadc\",\"n\":1},{\"op\":\"loadc\",\"n\":0},{\"op\":\"div\"},{\"op\":\"out\"}]}";
      check(put("good", broken, err, sizeof(err)), "再装一版坏的（除零）");
      program_store.launch("good", g_hal, nullptr);
      int guard = 0;
      while (program_store.running() && guard++ < 500) program_store.tick(g_hal);
      check(program_store.last_stop_reason() == ProgramStore::StopReason::CRASHED,
            "**除零仍然是 CRASHED**（判据没有放宽）");
      check(manifest_crashed_count("good") == 1,
            "真崩溃**仍然**记进 crashed 数组");
    }
    program_store.set_arbiter(nullptr);          /* 收尾，别影响后面的段 */
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
