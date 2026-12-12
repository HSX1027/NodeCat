/**
 * @file serial_repl.cpp
 * @brief S3 串口 REPL —— 「电脑一插即自主调试」入口（ESP-IDF 版）
 *
 * 迁移自 Arduino `main.cpp`（378 行），**保留 REPL 与 AI 回合逻辑**，
 * 丢弃 `setup()`/`loop()` —— 二者已由 `main/main.c` + `main/cpet_app_glue.cpp` 取代。
 *
 * 调用：主循环每 ~20ms 调一次 `repl_poll()`。
 *
 * 能力（原样保留）：
 *   · 直接灌入规则 JSON / DSL 程序 → 落 LittleFS
 *   · 模拟按键 / 传感器事件
 *   · AI 回合（`ai_turn`）→ 经 PICO 代理出网
 *   · 状态查询 / HELP
 *
 * ⚠️ 与 v27 的差异：`hal_s3.h` 现为 C 接口；`Pins.h` -> `cpet_pins.h`；
 *    `LittleFS.h` -> `cpet_fs_compat.h`。
 */

#include "cpet_compat.h"
#include <ArduinoJson.h>
#include <cmath>
#include <cstdlib>
#include <new>
#include <utility>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "nvs.h"
#include <sys/time.h>
#include <time.h>
#endif
#include "esp_attr.h"          /* v0.10.47：EXT_RAM_BSS_ATTR（Result 放 PSRAM） */
#include "cpet_fs_compat.h"
#include <string.h>
#include <sys/stat.h>
#include "cpet_pins.h"
#include "hardware_hal.h"
#include "io_engine.h"
#include "hspi_master.h"
#include "ui_core.h"
#include "life_system.h"
#include "network_ai.h"
#include "sandbox_vm.h"
#include "program_store.h"
#include "net_proxy.h"
#include "utf8_safe.h"
#include "audio_stream.h"
#include "cpet_net_status.h"   /* v0.10.3: 联网/耳机状态（此前两端都没接） */       /* v0.9.6: A2DP 水位接进流控（原先没人调 set_remote_fill） */
#include "first_run.h"         /* v0.10.42: 配网三态 -> 首用引导（MIG(ML-0311)） */
#include "app_session.h"
#include "build_payload.h"      /* AI 产出物入口校验 + 纠偏（MIG(ML-0261)） */
#include "media_store.h"        /* MIG(ML-0151): TF 卡媒体库 */
#include "media_downloader.h"   /* MIG(ML-0151): 下载编排 */
#include "audio_output.h"       /* MIG(ML-0242): 播放控制（PLAY/PAUSE/RESUME/STOP） */
#include "cpet_version.h"
#include "capability_manifest.h"
#include "repl_cmd_parse.h"        /* v0.8.85: CREATE/REFINE 的纯解析（宿主可测） */   /* v0.8.82: CAPS 命令 */
#include "cpet_version.h"          /* 版本单一真源（VERSION 命令） */
#include "loc_share.h"             /* 寻伴雷达与校园位置共享 */
#include "campus_map.h"            /* 示例校园地理围栏与楼层估计 */
#include "config_store.h"          /* 系统级配置（含 poke_fx 个性化拍一拍反馈） */
extern "C" {
#include "pmic_tg28.h"
#include "power_mgr.h"
}

/* MIG(ML-0151b)：本工程的 String 只提供单参 indexOf(char)，没有 Arduino 的
 * indexOf(char, from)。这里补一个"从 from 起找第 k 个空格"的局部辅助，
 * 供 GET / RMMEDIA 解析参数使用。未找到返回 -1。 */
static int find_space_from(const String& s, int from, int k) {
  const char* p = s.c_str();
  int n = (int)s.length();
  int found = 0;
  for (int i = (from < 0 ? 0 : from); i < n; ++i) {
    if (p[i] == ' ') { if (++found == k) return i; }
  }
  return -1;
}

/* ── HAL 桥接 ──────────────────────────────────────────────────────────────
 * 旧 Arduino 版直接引用全局 `g_hal`（S3Hal 类实例）。
 * IDF 版把 C++ `HardwareHal` 实现放在 main/ 的 hal_bridge.cpp，
 * 经 `cpet_hal()` 暴露为 C 接口（避免 cpet_app 反向依赖 main 组件）。
 * ⇒ 本文件统一通过 `HAL()` 访问。 */
extern "C" HardwareHal* cpet_hal(void);
extern "C" bool cpet_chat_turn(const char* user_msg, char* out_say, size_t say_cap);
extern "C" bool cpet_run_build_pipeline(const char* app_id, const char* user_spec,
                                        char* out_reason, size_t reason_cap);
extern "C" bool cpet_run_ai_painter(const char* preferred_service, const char* prompt,
                                    char* out_hint, size_t hint_cap);
extern "C" int cpet_app_selftest(char* out, size_t cap);
extern "C" void cpet_save_cfg_nvs(void);
extern "C" void cpet_trigger_poke_fx_local(const char* sender_name);
extern "C" void cpet_hal_set_led_disabled(bool disabled);
extern "C" bool cpet_hal_is_led_disabled(void);
extern "C" void cpet_build_trace_ui(const char* msg);
extern "C" void cpet_voice_repl_trigger(uint32_t sec);
static inline HardwareHal& HAL() { return *cpet_hal(); }
/* ── v0.8.75：卡上配置的**重载**钩子 ─────────────────────────────────────
 *
 * 为什么用函数指针而不是直接调：`cpet_app` **不能反向依赖 `main/`**
 * （见上面第 56-58 行那条注释 —— 这是本组件与设备实现之间的既有分工）。
 * 所以 `main/` 在启动时把实现注册进来，这里只负责在收到 `RELOAD` 时调用它。
 *
 * ⚠️ 为什么是钩子而不是 `HardwareHal` 上的一个虚函数：
 *    虚函数会把它变成**能力面**的一部分，于是按本项目的规矩还得有
 *    规则引擎动作与 DSL 动词 —— 而"重载配置文件"是**运维动作**，
 *    不是宠物该会做的事。让 AI 能写"每 5 秒重载一次配置"没有意义，
 *    只会多一条能把自己搞乱的路。
 *    ⇒ 它属于调试界面（REPL），不属于自编程能力面。 */
typedef void (*repl_reload_fn)(void);
static repl_reload_fn s_reload_fn = nullptr;

extern "C" void serial_repl_set_reload_hook(repl_reload_fn fn) { s_reload_fn = fn; }

/** 外部系统命令钩子（供 main/ 注册 PINCLEAR / LOCKNOW / WRIST / WP_BEGIN|DATA|END 等命令，返回 1 表示已处理） */
typedef int (*repl_line_hook_fn)(const char* line);
static repl_line_hook_fn s_line_hook_fn = nullptr;

extern "C" void serial_repl_set_line_hook(repl_line_hook_fn fn) { s_line_hook_fn = fn; }

typedef void (*repl_loc_change_fn)(void);
static repl_loc_change_fn s_loc_change_fn = nullptr;
extern "C" void serial_repl_set_loc_change_hook(repl_loc_change_fn fn) { s_loc_change_fn = fn; }

/* hal_s3 引用的按键缓存 (由 poll_keys 从本地 TCA9534 读取后填充) */
volatile uint8_t g_key_state[4] = {0, 0, 0, 0};
/* IMU 缓存 (由 PICO 经 HSPI READ_EVENT 的 imu 事件更新) */
extern volatile int32_t g_gyro[3];
extern volatile int32_t g_accel[3];
static uint32_t s_imu_shake_until_ms = 0;

extern "C" void cpet_imu_shake_tick(uint32_t now_ms) {
  if (s_imu_shake_until_ms != 0 && (int32_t)(now_ms - s_imu_shake_until_ms) >= 0) {
    s_imu_shake_until_ms = 0;
    cyber_pet.set_shaking(false);
  }
}

#ifdef ESP_PLATFORM
static bool s_time_first_synced = false;
static void save_time_to_nvs_i64(int64_t ts) {
  if (ts <= 1700000000LL) return;
  nvs_handle_t nh;
  if (nvs_open("cpet_time", NVS_READWRITE, &nh) == ESP_OK) {
    if (nvs_set_i64(nh, "last_ts", ts) == ESP_OK) {
      nvs_commit(nh);
    }
    nvs_close(nh);
  }
}
#endif

static String s_line;
static uint32_t s_last_sensor_ms = 0;
static String s_rules_json;   /* 当前规则 JSON 原文(用于 SAVE 落盘) */

static void save_rules(const String& json) {
  if (!LittleFS.begin(true)) return;
  File f = LittleFS.open("/rules/active.json", "w");
  if (!f) return;
  f.print(json);
  f.close();
}

/* MIG(ML-0261)：一次造功能需求的**最多次数**（含首次）。
 * 为什么必须限定：每次尝试都是一次真实的网络往返（DeepSeek 计费 + 延迟）。
 * 1 次纠偏在实测里足够 —— 校验失败原因里带了具体的字段名/标签名，模型能改对；
 * 无限重试则会把"模型学不会这个需求"变成"用户流量被烧光"。 */
static constexpr int AI_BUILD_MAX_ATTEMPTS = 2;

/* ============================================================================
 * MIG(ML-0261)：把「AI 一次网络往返的返回值」接进沙盒
 *
 * 为什么要单独一个函数：这一步原来散落在 ai_turn / AI / BT / CREATE / REFINE
 * 五处，每处都只做 `parse_chat_reply` 然后直接把文本丢给装载层。于是：
 *
 *   1. 提示词里约定的 `{"unsupported":true}` **无人识别** —— AI 明确说"这超出
 *      我的能力"，用户看到的却是"失败(网络/校验)"，无法区分"该改需求"与
 *      "该检查配网"。
 *   2. 程序被拒时**模型收不到原因**，下一轮 REFINE 只会同样地错第二次。
 *      Python 侧 `pet/llm_real.py::real_build_llm` 早就有"校验 + 带错误纠偏重试"，
 *      固件侧没有 —— 这是双端语义漂移。
 *   3. 模型把 JSON 包进 `{"payload":{...}}` 或前后带说明文字时，提取会切错。
 *
 * 本函数把这三件事收在一处，并以 `build_payload::validate` 为**唯一判据**
 * （同一套纯逻辑已被 52 项宿主测试覆盖，见 tests/test_build_payload.cpp）。
 *
 * @param out_reason 失败时写入给人看的原因（可为 nullptr）
 * @return true = 产出物已通过校验并成功装载（含 RULE 装载与 DSL 安装）
 * ========================================================================== */
static void emit_build_trace(bool enabled, const char* msg) {
  if (!enabled || !msg || !msg[0]) return;
  Serial.println(msg);
  cpet_build_trace_ui(msg);
}

static bool ai_turn_build(const char* app_id, const char* system_type,
                          const char* user_msg, char* out_reason, size_t reason_cap) {
  if (out_reason && reason_cap) out_reason[0] = 0;
  const cpet_config_t* cfg = config_store_global();
  if (cfg && !cfg->ai_enabled) {
    if (out_reason && reason_cap) snprintf(out_reason, reason_cap, "AI 全局开关已关闭 (AI OFF)");
    Serial.println("[AI] 全局开关已关闭 (AI OFF)，已拦截请求");
    return false;
  }
  const bool trace = (!cfg || cfg->show_build_trace);
  char trace_buf[128];
  if (trace) {
    snprintf(trace_buf, sizeof(trace_buf), "[Build 1/4] 构造提示词与会话上下文 (%s)...", app_id);
    emit_build_trace(true, trace_buf);
  }
  app_sessions.append(app_id, "user", user_msg);

  /* MIG(ML-0264)：动手前先确认手上有 key（A4）。
   * 用户可能**刚刚**在配网门户填完 —— 而 key 原只在开机时拉过一次，
   * 那一刻门户还没填。所以这一步不是保险，是把"结构上做不到"补上。 */
  ai_engine.ensure_api_key(false);

  JsonDocument session;
  if (!app_sessions.get(app_id, session)) {
    if (out_reason && reason_cap) snprintf(out_reason, reason_cap, "会话读取失败");
    return false;
  }
  JsonArrayConst turns = session["turns"].as<JsonArrayConst>();

  bool installed = false;
  String content;
  /* 🔴 v0.10.47：`Result` 约 **8.4 KB**（json 2048→8192）⇒ **不能放栈**。
   * 本文件跑在 `cpet_main` 任务（栈 8192）里，一个 8.4 KB 的局部变量
   * 会直接把栈吃掉 —— 且症状是"REPL 的某条命令莫名重启"，
   * 与"校验器"看不出任何关系。
   * ⇒ `static` + `EXT_RAM_BSS_ATTR` 放 PSRAM（内部 DRAM 只剩 ~12.5 KB 余量）。
   * ⚠️ 用 static 的前提：`cpet_ai_build()` 与下面 PROG 那条路径
   * **都在主循环任务里串行调用**，不并发。两处各有自己的 static，互不干扰。 */
  static EXT_RAM_BSS_ATTR build_payload::Result vr;

  for (int attempt = 1; attempt <= AI_BUILD_MAX_ATTEMPTS; ++attempt) {
    if (trace) {
      if (attempt == 1) {
        snprintf(trace_buf, sizeof(trace_buf), "[Build 2/4] 请求云端 AI 生成方案 (%s)...", system_type);
      } else {
        snprintf(trace_buf, sizeof(trace_buf), "[Build 2/4] 自动修复第 %d/%d 轮 (原因: %.48s)",
                 attempt - 1, AI_BUILD_MAX_ATTEMPTS - 1,
                 vr.error[0] ? vr.error : "校验未通过");
      }
      emit_build_trace(true, trace_buf);
    }
    /* 纠偏：把上一次的**具体**错误回灌给模型。
     * 追加在 user 消息尾部而不是新增一轮，是为了不污染持久会话
     * （提示词是"传输层修复"，不该成为用户可见的对话历史）。
     * 失败时保持原指针 —— 宁可重试一次没有提示的请求，也不能把请求变成空的。 */
    char hinted[512];
    const char* turn_msg = user_msg;
    if (attempt > 1 && !vr.ok) {
      snprintf(hinted, sizeof(hinted), "%s", user_msg);
      build_payload::append_repair_hint(vr, hinted, sizeof(hinted));
      cpet_utf8_sanitize_inplace(hinted, true);
      turn_msg = hinted;
    }

    /* 用轮次数组构造请求，但把**最后一条 user**的 content 换成带提示的版本。 */
    JsonDocument req;
    JsonArray msgs = req["messages"].to<JsonArray>();
    const unsigned n = turns.size();
    for (unsigned i = 0; i < n; ++i) {
      JsonObject m = msgs.add<JsonObject>();
      const char* role = turns[i]["role"] | "user";
      const char* c = turns[i]["content"] | "";
      if (i + 1 == n && strcmp(role, "user") == 0) c = turn_msg;
      m["role"] = role;
      m["content"] = c;
    }
    String body;
    ai_engine.build_turns_body(system_type, msgs, true, body);

    String resp;
    bool net_ok = net_proxy.deepseek(body, resp, 45000);

    /* MIG(ML-0264)：网络刚失败、而手上**没有** key —— 很可能就是没 key。
     * 这是用户刚配好网/刚填完门户最常见的时刻，所以**强制**再拉一次 key 并重试
     * 同一个请求一次。为什么值得多一次往返：如果不做，用户看到的是
     * "网络失败"，而真正的动作是"重启设备" —— 一个用户猜不到的因果关系。
     * 只重试一次，且仅在确实取到 key 时才重试，避免把网络故障放大成两次超时。 */
    if (!net_ok && !ai_engine.has_api_key()) {
      if (ai_engine.ensure_api_key(true)) {
        Serial.println("[AI] 已从网关取到 API key，重试本次请求…");
        net_ok = net_proxy.deepseek(body, resp, 45000);
      }
    }

    if (!net_ok) {
      if (out_reason && reason_cap) {
        /* 把"最可能的原因"说清楚，而不是一句笼统的网络失败 */
        if (!ai_engine.has_api_key())
          snprintf(out_reason, reason_cap,
                   "网络失败，且网关里没有 API key —— 手机连设备热点填表后可用 KEYSYNC 立即生效，无需重启");
        else
          snprintf(out_reason, reason_cap, "网络失败（WiFi 未配置 / 网关未联网 / 服务端不可达）");
      }
      return false;
    }
    if (resp.length() == 0) {
      if (out_reason && reason_cap) snprintf(out_reason, reason_cap, "服务端返回空响应");
      return false;
    }
    if (!ai_engine.parse_chat_reply(resp.c_str(), content)) {
      if (out_reason && reason_cap)
        snprintf(out_reason, reason_cap, "响应不是 chat/completions 格式（%u 字节）",
                 (unsigned)resp.length());
      return false;
    }

    emit_build_trace(trace, "[Build 3/4] 本地沙箱校验与格式检查...");
    if (!build_payload::validate(content.c_str(), system_type, vr)) {
      /* 失败：记下原因，下一轮（若还有）把它带给模型 */
      if (attempt == AI_BUILD_MAX_ATTEMPTS && out_reason && reason_cap) {
        snprintf(out_reason, reason_cap, "%s", vr.error);
      }
      continue;
    }

    vr.attempt = attempt;

    /* --- 合法终态：AI 声明"超出能力范围" ---
     * 不装载、不重试，但**必须让用户看到原因**，否则与网络故障无法区分。 */
    if (vr.kind == build_payload::Kind::UNSUPPORTED) {
      if (out_reason && reason_cap) {
        snprintf(out_reason, reason_cap, "%s",
                 vr.error[0] ? vr.error : "AI 判定该需求超出设备能力范围");
      }
      app_sessions.append(app_id, "assistant", content.c_str());
      return false;
    }

    /* --- 装载 --- */
    if (trace) {
      snprintf(trace_buf, sizeof(trace_buf), "[Build 4/4] 安装并装载产出物 (%s)...", app_id);
      emit_build_trace(true, trace_buf);
    }
    if (vr.kind == build_payload::Kind::RULE) {
      char err[128] = {0};
      installed = io_engine.load(vr.json, strlen(vr.json), err, sizeof(err));
      if (installed) { s_rules_json = content; save_rules(content); }
      else if (out_reason && reason_cap) snprintf(out_reason, reason_cap, "%s", err);
    } else {
      char err[128] = {0};
      /* MIG(ML-0286)：把程序**自己声明**的配额一起装进去（写进 manifest 的元数据，
       * 不进字节码）。没声明就传 nullptr ⇒ **保留**该 app 已有的配额。 */
      ProgramStore::Limits decl;
      const ProgramStore::Limits* declp = nullptr;
      if (vr.limits_declared) {
        decl.max_elapsed_ms = vr.limits_max_elapsed_ms;
        decl.max_ticks      = vr.limits_max_ticks;
        declp = &decl;
      }
      installed = program_store.install(app_id, vr.json, strlen(vr.json), err, sizeof(err), declp);
      if (!installed && out_reason && reason_cap) snprintf(out_reason, reason_cap, "%s", err);
    }

    /* 无论成败都记录，供下轮参考（失败时下一轮就是靠它 + 纠偏提示） */
    app_sessions.append(app_id, "assistant", content.c_str());
    if (installed) return true;
    if (attempt == AI_BUILD_MAX_ATTEMPTS) return false;
  }
  return false;
}


/* ---------------- 网关轮询: 传感器 + 事件 ---------------- */
static void poll_gateway() {
  uint32_t now = millis();

  /* 每 1s 拉一次传感器遥测 */
  if (now - s_last_sensor_ms >= 1000) {
    s_last_sensor_ms = now;
    hspi_cmd_header_t hdr;
    uint8_t buf[64];
    size_t n = 0;
    if (hspi_transact(HSPI_CMD_READ_SENSORS, 0, nullptr, 0, &hdr, buf, sizeof(buf), &n) == ESP_OK) {
      if (n >= sizeof(hspi_telemetry_packet_t)) {
        hspi_telemetry_packet_t t;
        memcpy(&t, buf, sizeof(t));
        EnvironmentalSense s = cyber_pet.sense();
        s.temperature = t.temperature_C;
        s.pressure_hPa = t.pressure_hPa;
        s.humidity = t.humidity;
        s.charging = (HAL().charging_status() & 1) != 0;  /* U15 CHRG# (低=充电中) */
        cyber_pet.update_sensors(s);

        /* 🔴 v0.9.6 修：把 A2DP 缓冲水位**接进流控**。
         *
         * 实测到的缺陷：`audio_stream.set_remote_fill()` 在产品代码里
         * **调用者为零**（只有 `audio_stream.h` 的注释说"依据 PICO 上报的
         * 水位调速"）。于是 `remote_fill_` **恒为它的初值 50**，而：
         *   · `AudioStream::write()` 的 `if (remote_fill_ > 70)` **永不成立**；
         *   · `Player::tick()` 拿到的也恒是 50，
         *     而它的高水位是 `FILL_HIGH = 85` ⇒ **永不进入 STALLED**。
         * ⇒ 整套"按远端水位调速、防灌爆蓝牙缓冲"的**两级流控全是死代码**，
         *    而 PICO 一直在报这个字段（`a2dp_source_fill_pct()` →
         *    遥测 `a2dp_buf_pct`）。这是本项目记过的
         *    "**能力存在、实现了、但没人调**"的又一例。
         *
         * 为什么放在这里而不是别处：这个字段**就在眼前** —— 本函数已经在
         * 解析同一份遥测包，只是此前只取了温度/气压/湿度三个字段。
         * 而且是 1 s 一次的周期，正是流控需要的更新频率。
         *
         * ⚠️ 为什么可以改（不必等真机）：把"恒定 50"换成"真实水位"只会
         *    让本来就存在的堆叠更早生效，**不会新增任何失败模式**；
         *    反向（继续恒定）才是明确错的。这是**接线**，不是改语义。
         *    真机要验的是阈值是否合适（85/40 与 70 都是拍的），不是它接没接上。 */
        audio_stream.set_remote_fill(t.a2dp_buf_pct);

        /* 🔴 v0.10.3 修：联网 / 耳机状态此前**全链路没人读**。
         *
         * 两侧都实测过：
         *   · PICO 端把 `wifi_status` / `ble_status` **写死成 0**
         *     （`gateway.cpp` 的 `sensors_poll()`，而 `pico_net_is_connected()` /
         *      `a2dp_source_connected()` 就在同一个文件里被别处用着）；
         *   · S3 端**一次都没读过**这两个字段（全工程搜 `wifi_status` 零命中）。
         *
         * ⇒ 协议里写着"0=断开,1=连接"与"0=空闲,2=耳机已连"，
         *    而这个信息**从头到尾没有到达任何地方**。
         *    用户侧的后果很具体：**断网时没有任何地方能看出来** ——
         *    只有等一次 AI 请求超时几十秒后，收到一句"网络失败"。
         *
         * 这与 v0.9.6 修的 `a2dp_buf_pct` 是**同一个形状**：
         * 数据通道在、真相在手边，两端却一个发常量、一个不读。
         *
         * ⚠️ 为什么可以改而不必等真机：读一个**已经在传**的字段不新增任何行为；
         *    把它暴露给 REPL 只是让"设备到底联没联网"变成**可观察**。
         *    这正是真机 bring-up 最需要的一句话（见 runbook 第 6 步）。 */
        cpet_net_status_note(t.wifi_status != 0, t.ble_status == 2);

        /* 🔴 v0.10.42（MIG(ML-0311)）：把**配网三态**喂给首用引导。
         *
         * 这里用的是 `wifi_state`，而**不是**上面那个 `wifi_status`。
         * 两者都在同一个遥测包里，但回答的不是一个问题：
         *   · `wifi_status`（`int8_t`，0/1）  = **现在**有没有 IP 层连接；
         *   · `wifi_state` （`uint8_t`，0/1/2）= **配过没有 / 连上没有 / 在线**
         *     （`HSPI_WIFI_ST_UNPROVISIONED / PROVISIONED / ONLINE`）。
         *
         * 首用引导必须知道"**配过没有**"，而这正是 `wifi_status` 答不出来的：
         * "从未配置"与"配了但连不上"在它眼里**都是 0** ——
         * 于是这两种状态会显示同一屏，而它们的排查方向完全不同
         * （去配网 vs 检查密码）。这正是 `wifi_state` 这个字段被加进协议的理由。
         *
         * ⚠️ 必须在**同一份遥测**里取，不能另开一次总线往返：
         *    两次读取之间设备状态会变，于是"配网状态"与"联网状态"来自不同时刻，
         *    现象是偶尔闪一下错误的引导屏 —— 而它转瞬即逝、无法复现。 */
        first_run_note_telemetry((int)t.wifi_state);
      }
    }
  }

  /* 每 100ms 拉一次异步事件 (IMU/GNSS/网络; 按键已移 S3 TCA9534, 由 poll_keys 本地读取) */
  static uint32_t s_last_event_ms = 0;
  if (now - s_last_event_ms >= 100) {
    s_last_event_ms = now;
    hspi_cmd_header_t hdr;
    static uint8_t evbuf[512];
    size_t n = 0;
    if (hspi_transact(HSPI_CMD_READ_EVENT, 0, nullptr, 0, &hdr, evbuf, sizeof(evbuf), &n) == ESP_OK && n > 0) {
      evbuf[n < sizeof(evbuf) - 1 ? n : sizeof(evbuf) - 1] = 0;
      JsonDocument doc;
      if (deserializeJson(doc, (const char*)evbuf) == DeserializationError::Ok) {
        JsonArrayConst evs = doc["events"].as<JsonArrayConst>();
        for (JsonVariantConst v : evs) {
          const char* type = v["type"] | "";
          if (strcmp(type, "imu") == 0) {
            bool got_accel = false;
            bool got_gyro  = false;
            int sh = 0;
            if (v["key"].is<const char*>()) {
              const char* key = v["key"] | "";
              int32_t value = v["value"] | 0;
              if      (strcmp(key, "gyro_x") == 0)  { g_gyro[0]  = value; got_gyro = true; }
              else if (strcmp(key, "gyro_y") == 0)  { g_gyro[1]  = value; got_gyro = true; }
              else if (strcmp(key, "gyro_z") == 0)  { g_gyro[2]  = value; got_gyro = true; }
              else if (strcmp(key, "accel_x") == 0) { g_accel[0] = value; got_accel = true; }
              else if (strcmp(key, "accel_y") == 0) { g_accel[1] = value; got_accel = true; }
              else if (strcmp(key, "accel_z") == 0) { g_accel[2] = value; got_accel = true; }
              else if (strcmp(key, "sh") == 0)      { sh = (value != 0) ? 1 : 0; }
            }
            if (v["gyro_x"].is<int32_t>())  { g_gyro[0]  = v["gyro_x"].as<int32_t>();  got_gyro = true; }
            if (v["gyro_y"].is<int32_t>())  { g_gyro[1]  = v["gyro_y"].as<int32_t>();  got_gyro = true; }
            if (v["gyro_z"].is<int32_t>())  { g_gyro[2]  = v["gyro_z"].as<int32_t>();  got_gyro = true; }
            if (v["accel_x"].is<int32_t>()) { g_accel[0] = v["accel_x"].as<int32_t>(); got_accel = true; }
            if (v["accel_y"].is<int32_t>()) { g_accel[1] = v["accel_y"].as<int32_t>(); got_accel = true; }
            if (v["accel_z"].is<int32_t>()) { g_accel[2] = v["accel_z"].as<int32_t>(); got_accel = true; }
            if (v["sh"].is<int>()) { sh = (v["sh"].as<int>() != 0) ? 1 : 0; }

            double acc_mag = 0.0;
            if (got_accel) {
              acc_mag = std::sqrt((double)g_accel[0] * (double)g_accel[0] +
                                  (double)g_accel[1] * (double)g_accel[1] +
                                  (double)g_accel[2] * (double)g_accel[2]);
            }
            double gyr_mag = 0.0;
            if (got_gyro) {
              gyr_mag = std::sqrt((double)g_gyro[0] * (double)g_gyro[0] +
                                  (double)g_gyro[1] * (double)g_gyro[1] +
                                  (double)g_gyro[2] * (double)g_gyro[2]);
            }
            if (sh != 0 ||
                (got_accel && acc_mag > 1.0 && std::fabs(acc_mag - 1000.0) > 550.0) ||
                (got_gyro && gyr_mag > 180000.0)) {
              cyber_pet.set_shaking(true);
              s_imu_shake_until_ms = now + 1000u;
            }
          } else if (strcmp(type, "time") == 0) {
#ifdef ESP_PLATFORM
            int64_t ts = v["ts"] | (int64_t)0;
            if (ts > 1700000000LL) {
              struct timeval tv = { (time_t)ts, 0 };
              settimeofday(&tv, nullptr);
              printf("[TIME] RTC synced from PICO ts=%lld\n", (long long)ts);
              if (!s_time_first_synced) {
                s_time_first_synced = true;
                save_time_to_nvs_i64(ts);
              }
            }
#endif
          }
          /* GNSS 事件 (定位/户外标志) 在此消费 */
        }
      }
    }
  }
}

/* 供主循环 100ms 内务节拍（cpet_app_tick）周期调用：内含 1s 遥测 / 100ms 事件分频，非阻塞 */
extern "C" void cpet_gateway_poll(void) {
  if (!hspi_master_ready()) return;
  poll_gateway();
}

/* ── RAII 堆分配封装（用于压低 REPL 命令栈帧，ESP32-S3 优先走 PSRAM） ── */
namespace {
inline void* repl_heap_alloc(size_t sz) {
#ifdef ESP_PLATFORM
  void* p = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = heap_caps_malloc(sz, MALLOC_CAP_8BIT);
  return p;
#else
  return std::malloc(sz);
#endif
}

inline void repl_heap_free(void* p) {
  if (!p) return;
#ifdef ESP_PLATFORM
  heap_caps_free(p);
#else
  std::free(p);
#endif
}

template <typename T>
class ReplHeapObj {
public:
  template <typename... Args>
  explicit ReplHeapObj(Args&&... args) {
    void* mem = repl_heap_alloc(sizeof(T));
    if (mem) ptr_ = new (mem) T(std::forward<Args>(args)...);
  }
  ~ReplHeapObj() {
    if (ptr_) {
      ptr_->~T();
      repl_heap_free(ptr_);
      ptr_ = nullptr;
    }
  }
  ReplHeapObj(const ReplHeapObj&) = delete;
  ReplHeapObj& operator=(const ReplHeapObj&) = delete;
  T* get() const { return ptr_; }
  T* operator->() const { return ptr_; }
  T& operator*() const { return *ptr_; }
  explicit operator bool() const { return ptr_ != nullptr; }
private:
  T* ptr_ = nullptr;
};

class ReplHeapBuf {
public:
  explicit ReplHeapBuf(size_t n) : ptr_(static_cast<char*>(repl_heap_alloc(n))), cap_(n) {
    if (ptr_ && cap_ > 0) ptr_[0] = '\0';
  }
  ~ReplHeapBuf() {
    repl_heap_free(ptr_);
    ptr_ = nullptr;
  }
  ReplHeapBuf(const ReplHeapBuf&) = delete;
  ReplHeapBuf& operator=(const ReplHeapBuf&) = delete;
  char* data() const { return ptr_; }
  size_t size() const { return cap_; }
  explicit operator bool() const { return ptr_ != nullptr; }
private:
  char*  ptr_ = nullptr;
  size_t cap_ = 0;
};
}  // namespace

/* ---------------- 串口 REPL 子命令处理（noinline + 堆缓冲，控制单帧 < 1024 B） ---------------- */
static __attribute__((noinline)) void repl_cmd_rule_json(const String& line) {
  char err[128] = {0};
  bool ok = io_engine.load(line.c_str(), line.length(), err, sizeof(err));
  /* ⚠️ 不可写成 `printf(ok ? "…%d…" : "…%s…", a, b)` ——
   *    三元表达式使两个分支的参数类型不一致，GCC 会报
   *    -Werror=format-extra-args。分开写。*/
  if (ok) {
    Serial.printf("[Rule] loaded OK (%d rules)\n", io_engine.rule_count());
  } else {
    Serial.printf("[Rule] ERR: %s\n", err);
  }
  if (ok) { s_rules_json = line; save_rules(line); }
}

static __attribute__((noinline)) void repl_cmd_key_press(const String& line) {
  int k = line[3] - '0';
  if (k) {
    IoRuleEngine::Event ev;
    ev.type = IoRuleEngine::TriggerType::KEY_PRESS;
    ev.key = (uint8_t)k;
    ev.mode = IoRuleEngine::KeyMode::SINGLE;
    ev.value = 1;
    auto r = io_engine.dispatch(ev);
    cyber_pet.note_interaction();  /* 按键互动重置空闲 */
    Serial.printf("[Key] KEY%d -> matched=%d ok=%d\n", k, r.matched, r.ok);
  }
}

static __attribute__((noinline)) void repl_cmd_event(const String& line) {
  /* 手动注入情绪事件: EVENT praise|scold|play|feed|ignore|reunion|scare|soothe */
  String ev = line.substring(6);
  ev.trim();
  static const char* names[] = {"praise", "scold", "play", "feed",
                                "ignore", "reunion", "scare", "soothe"};
  bool hit = false;
  for (int i = 0; i < 8; i++) {
    if (ev == names[i]) {
      cyber_pet.impulse((pet::Event)i, 1.0);
      Serial.printf("[Event] 注入 %s -> 心情=%s\n", names[i], cyber_pet.mood_name());
      hit = true;
      break;
    }
  }
  if (!hit) Serial.println("[Event] 未知事件 (praise/scold/play/feed/ignore/reunion/scare/soothe)");
}

static __attribute__((noinline)) void repl_cmd_keysync(void) {
  /* MIG(ML-0264)：立刻从网关拉 LLM API key（无需重启）。 */
  Serial.println("[Key] 从网关拉取 API key…");
  bool ok = ai_engine.ensure_api_key(true);
  if (ok) {
    const char* k = ai_engine.api_key();
    size_t n = strlen(k);
    /* 只显示头尾，别把整把 key 打到串口日志里（日志常被贴出来求助）。 */
    if (n >= 8)
      Serial.printf("[Key] ✅ 已取得（%u 字符，%c%c%c…%c%c%c）—— AI 对话现在可用\n",
                    (unsigned)n, k[0], k[1], k[2], k[n-3], k[n-2], k[n-1]);
    else
      Serial.printf("[Key] ✅ 已取得（%u 字符）—— AI 对话现在可用\n", (unsigned)n);
  } else {
    Serial.println("[Key] ❌ 网关里没有 key。请：手机连设备热点 → 打开配网页 → "
                   "填 DeepSeek API key → 再执行 KEYSYNC");
  }
}

static __attribute__((noinline)) void repl_cmd_apikey(const String& line) {
  String key = (line.length() > 7) ? line.substring(7) : String("");
  key.trim();
  const size_t n = key.length();
  if (n < 8 || n > 180) {
    Serial.println("[Key] 用法：APIKEY <sk-...> (长度 8~180)");
    return;
  }
  for (size_t i = 0; i < n; ++i) {
    unsigned char c = (unsigned char)key[i];
    if (c <= 0x20u || c >= 0x7Fu || c == '"' || c == '\\') {
      Serial.println("[Key] ❌ API key 包含非法字符");
      return;
    }
  }
  if (!hspi_master_ready()) {
    Serial.println("[Key] ❌ HSPI 未就绪，无法写入 PICO NVS");
    return;
  }

  char* jbuf = (char*)malloc(256);
  if (!jbuf) {
    Serial.println("[Key] ❌ 内存不足");
    return;
  }
  snprintf(jbuf, 256, "{\"apikey\":\"%s\"}", key.c_str());

  esp_err_t err = ESP_FAIL;
  bool verified = false;
  for (int round = 0; round < 3 && !verified; ++round) {
    err = hspi_write_cfg_json(jbuf);
    if (err == ESP_OK) {
      for (int attempt = 0; attempt < 5; ++attempt) {
        if (ai_engine.sync_api_key() && strcmp(ai_engine.api_key(), key.c_str()) == 0) {
          verified = true;
          break;
        }
        delay(30);
      }
    }
    if (!verified) delay(40);
  }
  memset(jbuf, 0, 256);
  free(jbuf);

  if (err != ESP_OK) {
    Serial.printf("[Key] ❌ 下发 API key 到 PICO 失败 (err=%d)\n", (int)err);
    return;
  }
  if (!verified) {
    Serial.println("[Key] ❌ PICO 未确认保存 API key（请检查 HSPI 链路或 NVS 状态）");
    return;
  }
  if (n >= 10) {
    Serial.printf("[Key] ✅ 已写入 PICO NVS (%.6s***%s)，正在同步到 S3...\n",
                  key.c_str(), key.c_str() + (n - 4));
  } else {
    Serial.printf("[Key] ✅ 已写入 PICO NVS (%.2s***%s)，正在同步到 S3...\n",
                  key.c_str(), key.c_str() + (n - 2));
  }
  repl_cmd_keysync();
}

static __attribute__((noinline)) void repl_cmd_asrkey(const String& line) {
  String key = (line.length() > 7) ? line.substring(7) : String("");
  key.trim();
  const size_t n = key.length();
  if (n < 8 || n > 180) {
    Serial.println("[ASRKey] 用法：ASRKEY <key> (长度 8~180)");
    return;
  }
  for (size_t i = 0; i < n; ++i) {
    unsigned char c = (unsigned char)key[i];
    if (c <= 0x20u || c >= 0x7Fu || c == '"' || c == '\\') {
      Serial.println("[ASRKey] ❌ ASR key 包含非法字符");
      return;
    }
  }
  if (!hspi_master_ready()) {
    Serial.println("[ASRKey] ❌ HSPI 未就绪，无法写入 PICO NVS");
    return;
  }

  char* jbuf = (char*)malloc(256);
  if (!jbuf) {
    Serial.println("[ASRKey] ❌ 内存不足");
    return;
  }
  snprintf(jbuf, 256, "{\"asr_key\":\"%s\"}", key.c_str());

  esp_err_t err = ESP_FAIL;
  bool verified = false;
  char mask[32] = {0};
  for (int round = 0; round < 3 && !verified; ++round) {
    err = hspi_write_cfg_json(jbuf);
    if (err == ESP_OK) {
      for (int attempt = 0; attempt < 8; ++attempt) {
        hspi_cmd_header_t hdr;
        static EXT_RAM_BSS_ATTR char cbuf[512];
        cbuf[0] = '\0';
        size_t cn = 0;
        if (hspi_transact(HSPI_CMD_READ_RADAR, 0, nullptr, 0, &hdr,
                          (uint8_t*)cbuf, sizeof(cbuf) - 1, &cn) == ESP_OK && cn > 0) {
          cbuf[cn] = '\0';
          JsonDocument doc;
          if (deserializeJson(doc, cbuf) == DeserializationError::Ok &&
              (doc["has_asr"] | 0) != 0) {
            const char* m = doc["asr_mask"] | "";
            snprintf(mask, sizeof(mask), "%s", m);
            verified = true;
            break;
          }
        }
        delay(40);
      }
    }
    if (!verified) delay(40);
  }
  memset(jbuf, 0, 256);
  free(jbuf);

  if (err != ESP_OK) {
    Serial.printf("[ASRKey] ❌ 下发 ASR key 到 PICO 失败 (err=%d)\n", (int)err);
    return;
  }
  if (!verified) {
    Serial.println("[ASRKey] ❌ PICO 未确认保存 ASR key（请检查 HSPI 链路或 NVS 状态）");
    return;
  }
  Serial.printf("[ASRKey] ✅ 已写入 PICO NVS 并立即生效 (%s)\n",
                mask[0] ? mask : "***");
}

static __attribute__((noinline)) void repl_cmd_voice(const String& line) {
  uint32_t sec = 3;
  if (line.length() > 6) {
    String arg = line.substring(6);
    arg.trim();
    if (arg.length() > 0) {
      int v = arg.toInt();
      if (v >= 1 && v <= 15) sec = (uint32_t)v;
    }
  }
  cpet_voice_repl_trigger(sec);
}

static __attribute__((noinline)) void repl_cmd_netstat(void) {
  const cpet_net_status_t* ns = cpet_net_status_get();
  Serial.printf("[Net] 现在：%s ｜ 耳机：%s ｜ 变化 %d 次\n",
                ns->online ? "已联网" : "未联网",
                ns->headset ? "已连" : "未连",
                ns->changes);
  Serial.printf("[Net] 曾联网过：%s ｜ 曾连过耳机：%s\n",
                ns->ever_online ? "是" : "否",
                ns->ever_headset ? "是" : "否");
  if (!ns->ever_online)
    Serial.println("[Net] 从未联网过 —— 先查：配网页填的 WiFi、"
                   "PICO 与路由的距离、以及 PICO 自己的串口日志");
}

static __attribute__((noinline)) void repl_cmd_wifi_scan(void) {
  if (!hspi_master_ready()) {
    Serial.println("[WiFi] ❌ HSPI 未就绪");
    return;
  }
  static char scan_buf[1024];
  esp_err_t err = hspi_wifi_scan(scan_buf, sizeof(scan_buf));
  if (err != ESP_OK) {
    Serial.printf("[WiFi] ❌ 扫描失败 (err=%d)\n", (int)err);
    return;
  }
  JsonDocument doc;
  if (deserializeJson(doc, scan_buf) != DeserializationError::Ok) {
    Serial.printf("[WiFi] 扫描原始响应：%s\n", scan_buf);
  } else if (!doc["deferred"].isNull()) {
    Serial.printf("[WiFi] ⏸ 扫描延迟：%s\n", doc["deferred"] | "");
  } else {
    JsonArrayConst aps = doc["aps"].as<JsonArrayConst>();
    Serial.printf("[WiFi] 扫到 %u 个 2.4GHz AP：\n", (unsigned)aps.size());
    unsigned idx = 0;
    for (JsonVariantConst ap : aps) {
      const char* ap_ssid = ap["ssid"] | "";
      int rssi = ap["rssi"] | 0;
      int auth = ap["auth"] | 0;
      Serial.printf("  [%u] %-32s rssi=%d auth=%d%s\n",
                    idx++, ap_ssid, rssi, auth,
                    auth == 0 ? " (OPEN)" : "");
    }
  }
}

static __attribute__((noinline)) void repl_cmd_wifi_set(const String& line) {
  String rest = line.substring(5);
  rest.trim();
  if (rest.length() == 0) {
    Serial.println("[WiFi] 用法：WIFI SCAN | WIFI DEFAULT | WIFI PROV | WIFI <ssid> [password]");
  } else if (!hspi_master_ready()) {
    Serial.println("[WiFi] ❌ HSPI 未就绪");
  } else if (rest == "DEFAULT" || rest == "Campus-Open") {
    esp_err_t err = hspi_write_cfg_json("{\"wifi_default\":1}");
    if (err == ESP_OK) {
      Serial.println("[WiFi] ✅ 已恢复出厂默认开放网 SSID=Campus-Open → PICO 重连中");
    } else {
      Serial.printf("[WiFi] ❌ 恢复默认校园网失败 (err=%d)\n", (int)err);
    }
  } else if (rest == "PROV") {
    esp_err_t err = hspi_write_cfg_json("{\"prov\":1}");
    if (err == ESP_OK) {
      Serial.println("[WiFi] ✅ 已请求 PICO 开启配网热点 CyberPet-Setup (http://192.168.4.1/)");
    } else {
      Serial.printf("[WiFi] ❌ 开启配网热点失败 (err=%d)\n", (int)err);
    }
  } else {
    int sp = rest.indexOf(' ');
    String ssid = (sp < 0) ? rest : rest.substring(0, sp);
    String pass = (sp < 0) ? String("") : rest.substring(sp + 1);
    pass.trim();
    JsonDocument doc;
    doc["ssid"] = ssid;
    doc["pass"] = pass;
    String json;
    serializeJson(doc, json);
    esp_err_t err = hspi_write_cfg_json(json.c_str());
    if (err == ESP_OK) {
      Serial.printf("[WiFi] ✅ 已下发凭据 (ssid=%s, %s) → PICO 写 NVS 并重连\n",
                    ssid.c_str(), pass.length() ? "psk" : "open");
    } else {
      Serial.printf("[WiFi] ❌ 下发凭据失败 (err=%d)\n", (int)err);
    }
  }
}

static __attribute__((noinline)) void repl_cmd_ai_oneshot(const String& line, bool is_bt) {
  const char* kOneShotId = is_bt ? "ai_oneshot_bt" : "ai_oneshot";
  const char* sys_type   = is_bt ? "bt" : "rule";
  const char* tag        = is_bt ? "[BT]" : "[AI]";
  (void)app_sessions.remove(kOneShotId);
  if (!app_sessions.create(kOneShotId, sys_type)) {
    Serial.printf("%s 临时会话创建失败（会话表满？）\n", tag);
    return;
  }
  char why[192] = {0};
  const bool ok = ai_turn_build(kOneShotId, sys_type, line.substring(3).c_str(),
                                why, sizeof(why));
  if (ok) {
    if (is_bt) {
      const char* kBtDevId = "ai_dev_dsl";
      Serial.printf("[BT] 已装载到 %s（调试用中性名）, 输入 RUN %s 运行\n",
                    kBtDevId, kBtDevId);
      Serial.println("[BT] 要正式建一个你自己的应用，请用 CREATE <id> bt <需求>");
    } else {
      Serial.printf("[AI] 规则已落地 (%d 条)\n", io_engine.rule_count());
    }
  } else {
    Serial.printf("%s 失败：%s\n", tag, why[0] ? why : "(未知)");
  }
  (void)app_sessions.remove(kOneShotId);
}

static __attribute__((noinline)) void repl_cmd_prog(const String& line) {
  /* 手工灌一段 DSL 直接跑。同样先过入口校验器。 */
  String json = line.substring(5);
  /* 同 `cpet_ai_build` 的理由：8.4 KB 不能放栈 ⇒ PSRAM static。 */
  static EXT_RAM_BSS_ATTR build_payload::Result vr_prog;
  build_payload::Result& vr = vr_prog;
  if (!build_payload::validate(json.c_str(), "dsl", vr) ||
      vr.kind != build_payload::Kind::DSL) {
    Serial.printf("[VM] 程序不合法：%s\n", vr.error[0] ? vr.error : "(未知)");
    return;
  }
  /* SandboxVM::Program 约 9.3 KB，绝不能放栈，使用 RAII 堆分配（优先 PSRAM）。 */
  ReplHeapObj<SandboxVM::Program> prog;
  if (!prog) {
    Serial.println("[VM] 内存不足，无法分配 Program");
    return;
  }
  char err[128] = {0};
  if (sandbox_vm.compile(vr.json, strlen(vr.json), *prog, err, sizeof(err))) {
    auto res = sandbox_vm.run(*prog, HAL(), nullptr, 0,
                              []() -> uint32_t { return (uint32_t)millis(); });
    Serial.printf("[VM] %s ok=%d result=%d fault=%u insns=%u\n",
                  prog->name, res.ok, res.result, res.fault, res.insns);
  } else {
    Serial.printf("[VM] compile ERR: %s\n", err);
  }
}

static __attribute__((noinline)) void repl_cmd_install(const String& line) {
  String rest = line.substring(8);
  int sp = rest.indexOf(' ');
  String appid = sp < 0 ? rest : rest.substring(0, sp);
  String json = sp < 0 ? "" : rest.substring(sp + 1);
  char err[128] = {0};
  if (program_store.install(appid.c_str(), json.c_str(), json.length(), err, sizeof(err))) {
    Serial.printf("[Store] %s 已装载 (共 %d 个)\n", appid.c_str(), program_store.count());
  } else {
    Serial.printf("[Store] ERR: %s\n", err);
  }
}

static __attribute__((noinline)) void repl_cmd_run(const String& line) {
  String appid = line.substring(4);
  appid.trim();
  if (appid.length() == 0) {
    Serial.println("[Run] 用法：RUN <app_id>（见 APPS）");
  } else if (program_store.running()) {
    Serial.printf("[Run] 已有程序在跑（%s）—— 先等它结束或 RM <id>\n",
                  program_store.running_app());
  } else {
    ProgramStore::Limits cur = program_store.limits_of(appid.c_str());
    if (program_store.launch(appid.c_str(), HAL(),
                             []() -> uint32_t { return (uint32_t)millis(); })) {
      Serial.printf("[Run] ▶ %s 已点火（切片执行；配额 %u ms / %u 片）\n",
                    appid.c_str(),
                    (unsigned)cur.max_elapsed_ms, (unsigned)cur.max_ticks);
    } else {
      Serial.printf("[Run] ❌ %s 启动失败（未装载？）\n", appid.c_str());
    }
  }
}

static __attribute__((noinline)) void repl_cmd_runat(const String& line) {
  String rest = line.substring(6);
  rest.trim();
  int sp1 = find_space_from(rest, 0, 1);
  int sp2 = (sp1 < 0) ? -1 : find_space_from(rest, sp1 + 1, 1);
  if (sp1 < 0 || sp2 < 0) {
    Serial.println("[Run] 用法：RUNAT <app_id> <max_ms> <max_ticks>"
                   "（0 = 该维度不限制；不改持久配额）");
  } else if (program_store.running()) {
    Serial.printf("[Run] 已有程序在跑（%s）—— 先 HALT\n",
                  program_store.running_app());
  } else {
    ProgramStore::Limits lim;
    lim.max_elapsed_ms = (uint32_t)rest.substring(sp1 + 1, sp2).toInt();
    lim.max_ticks = (uint32_t)rest.substring(sp2 + 1).toInt();
    String appid = rest.substring(0, sp1);
    if (program_store.launch(appid.c_str(), HAL(),
                             []() -> uint32_t { return (uint32_t)millis(); }, &lim)) {
      Serial.printf("[Run] ▶ %s 已点火（一次性配额 %u ms / %u 片）\n",
                    appid.c_str(), (unsigned)lim.max_elapsed_ms,
                    (unsigned)lim.max_ticks);
    } else {
      Serial.printf("[Run] ❌ %s 启动失败（未装载？）\n", appid.c_str());
    }
  }
}

static __attribute__((noinline)) void repl_cmd_limits(const String& line) {
  String rest = line.substring(7);
  rest.trim();
  int sp1 = find_space_from(rest, 0, 1);
  int sp2 = (sp1 < 0) ? -1 : find_space_from(rest, sp1 + 1, 1);
  String appid = sp1 < 0 ? rest : rest.substring(0, sp1);
  if (appid.length() == 0) {
    Serial.println("[Quota] 用法：LIMITS <app_id> [<max_ms> <max_ticks>]"
                   "（0 = 不限制；见 APPS 的 app_id）");
  } else if (sp1 < 0) {
    ProgramStore::Limits l = program_store.limits_of(appid.c_str());
    Serial.printf("[Quota] %s：%u ms 模拟时间 / %u 片（0 = 不限制）\n",
                  appid.c_str(), (unsigned)l.max_elapsed_ms, (unsigned)l.max_ticks);
  } else if (sp2 < 0) {
    Serial.println("[Quota] 要设置请给两个值：LIMITS <id> <max_ms> <max_ticks>");
  } else {
    ProgramStore::Limits l;
    l.max_elapsed_ms = (uint32_t)rest.substring(sp1 + 1, sp2).toInt();
    l.max_ticks = (uint32_t)rest.substring(sp2 + 1).toInt();
    if (program_store.set_limits(appid.c_str(), l)) {
      Serial.printf("[Quota] ✅ %s 配额已设为 %u ms / %u 片（已持久化）\n",
                    appid.c_str(), (unsigned)l.max_elapsed_ms,
                    (unsigned)l.max_ticks);
    } else {
      Serial.printf("[Quota] ❌ %s 未安装，无法设配额\n", appid.c_str());
    }
  }
}

static __attribute__((noinline)) void repl_cmd_restart(const String& line) {
  String appid = line.substring(8);
  appid.trim();
  if (appid.length() == 0) {
    Serial.println("[Run] 用法：RESTART <app_id>");
    return;
  }
  if (program_store.running()) {
    String old = program_store.running_app();
    program_store.abort_run();
    Serial.printf("[Run] ⏹ 先停止 %s\n", old.c_str());
  }
  if (program_store.launch(appid.c_str(), HAL(),
                           []() -> uint32_t { return (uint32_t)millis(); })) {
    Serial.printf("[Run] ▶ %s 已重新点火\n", appid.c_str());
  } else {
    Serial.printf("[Run] ❌ %s 启动失败（未装载？）\n", appid.c_str());
  }
}

static __attribute__((noinline)) void repl_cmd_selftest(void) {
  static char stbuf[768];
  stbuf[0] = 0;
  const int ok = cpet_app_selftest(stbuf, sizeof(stbuf));
  Serial.printf("[SelfTest] %s\n%s", ok ? "✅ 全部通过" : "❌ 有失败项", stbuf);
  if (!ok) {
    Serial.println("[SelfTest] 🔴 自检失败：AI 产物可能未被正确校验，请先排查");
  }
}

static __attribute__((noinline)) void repl_cmd_unblock(const String& line) {
  String appid = line.substring(8);
  appid.trim();
  if (appid.length() == 0) {
    Serial.println("[App] 用法：UNBLOCK <app_id>（见 APPS 的 boot_blocked 字段）");
  } else if (!program_store.boot_blocked(appid.c_str())) {
    Serial.printf("[App] %s 未被挡（无需解挡）\n", appid.c_str());
  } else {
    program_store.clear_boot_block(appid.c_str());
    Serial.printf("[App] %s 已解挡。⚠️ 若它没有可运行版本，开机自启仍会失败 —— "
                  "请用 CREATE/REFINE 装一版，或 RMAPP 删掉它\n", appid.c_str());
  }
}

static __attribute__((noinline)) void repl_cmd_rm(const String& line) {
  String appid = line.substring(3);
  bool was_running = program_store.is_running(appid.c_str());
  bool ok = program_store.remove_app(appid.c_str());
  if (!ok) {
    Serial.printf("[Store] %s 不存在\n", appid.c_str());
  } else if (was_running) {
    Serial.printf("[Store] ⏹ %s 正在运行，已先停止；随后已删除\n", appid.c_str());
  } else {
    Serial.printf("[Store] %s 已删除\n", appid.c_str());
  }
}

static __attribute__((noinline)) void repl_cmd_create(const String& line) {
  /* ⚠️ repl_cmd_parts_t 只保存指向 tail 内部的切片指针，绝不可传入临时 String，
   *    否则临时 String 在分号处析构导致 cp.app_id 悬空指针、读出垃圾报 id 非法。 */
  const char* tail = (line.length() > 7) ? (line.c_str() + 7) : "";
  repl_cmd_parts_t cp;
  const repl_cmd_status_t cs = repl_cmd_parse(tail, &cp);
  if (cs != REPL_CMD_OK) {
    Serial.printf("[App] CREATE 参数不合法：%s\n", repl_cmd_status_name(cs));
    Serial.println("[App] 用法：CREATE <id> <rule|dsl|bt> <需求>");
    return;
  }
  struct CreateScratch {
    char appid[32] = {0};
    char type[8] = {0};
    char msg[512] = {0};
    char why_create[256] = {0};
    char why[192] = {0};
  };
  ReplHeapObj<CreateScratch> sc;
  if (!sc) {
    Serial.println("[App] 内存不足");
    return;
  }
  snprintf(sc->appid, sizeof(sc->appid), "%.*s", (int)cp.app_id_len, cp.app_id);
  snprintf(sc->type,  sizeof(sc->type),  "%.*s", (int)cp.type_len,   cp.type);
  snprintf(sc->msg,   sizeof(sc->msg),   "%.*s", (int)cp.message_len, cp.message);
  cpet_utf8_sanitize_inplace(sc->msg, true);
  if (app_sessions.create(sc->appid, sc->type, sc->why_create, sizeof(sc->why_create))) {
    bool ok = ai_turn_build(sc->appid, sc->type, sc->msg, sc->why, sizeof(sc->why));
    if (ok) {
      Serial.printf("[App] CREATE %s (%s) 完成, 输入 RUN %s\n", sc->appid, sc->type, sc->appid);
    } else {
      Serial.printf("[App] CREATE %s (%s) 失败：%s\n",
                    sc->appid, sc->type, sc->why[0] ? sc->why : "(未知)");
    }
  } else {
    Serial.printf("[App] 会话创建失败：%s\n",
                  sc->why_create[0] ? sc->why_create : "(未知)");
  }
}

static __attribute__((noinline)) void repl_cmd_refine(const String& line) {
  const char* tail = (line.length() > 7) ? (line.c_str() + 7) : "";
  repl_cmd_parts_t cp;
  const repl_cmd_status_t cs = repl_cmd_parse_refine(tail, &cp);
  if (cs != REPL_CMD_OK) {
    Serial.printf("[App] REFINE 参数不合法：%s\n", repl_cmd_status_name(cs));
    Serial.println("[App] 用法：REFINE <id> <补充需求>");
    return;
  }
  struct RefineScratch {
    char appid[32] = {0};
    char msg[512] = {0};
    char why[192] = {0};
  };
  ReplHeapObj<RefineScratch> sc;
  if (!sc) {
    Serial.println("[App] 内存不足");
    return;
  }
  snprintf(sc->appid, sizeof(sc->appid), "%.*s", (int)cp.app_id_len, cp.app_id);
  snprintf(sc->msg,   sizeof(sc->msg),   "%.*s", (int)cp.message_len, cp.message);
  cpet_utf8_sanitize_inplace(sc->msg, true);
  if (!app_sessions.exists(sc->appid)) {
    Serial.println("[App] 会话不存在, 先 CREATE");
  } else {
    JsonDocument doc;
    app_sessions.get(sc->appid, doc);
    String type = doc["system_type"] | "dsl";
    bool ok = ai_turn_build(sc->appid, type.c_str(), sc->msg, sc->why, sizeof(sc->why));
    Serial.printf("[App] REFINE %s %s%s%s\n", sc->appid, ok ? "完成" : "失败",
                  (ok || !sc->why[0]) ? "" : "：", ok ? "" : sc->why);
  }
}

static __attribute__((noinline)) void repl_cmd_rmapp(const String& line) {
  String appid = line.substring(6);
  bool was_running = program_store.is_running(appid.c_str());
  bool a = app_sessions.remove(appid.c_str());
  bool b = program_store.remove_app(appid.c_str());
  if (!(a || b)) {
    Serial.printf("[App] %s 不存在\n", appid.c_str());
  } else if (was_running) {
    Serial.printf("[App] ⏹ %s 正在运行，已先停止；随后已删除\n", appid.c_str());
  } else {
    Serial.printf("[App] %s 已删除\n", appid.c_str());
  }
}

static __attribute__((noinline)) void repl_cmd_get(const String& line) {
  int sp1 = find_space_from(line, 4, 1);
  int sp2 = (sp1 > 0) ? find_space_from(line, sp1 + 1, 1) : -1;
  if (sp1 < 0 || sp2 < 0) {
    Serial.println("[DL] 用法：GET <image|music|text> <名字> <url>");
    return;
  }
  String tname = line.substring(4, sp1);
  String name  = line.substring(sp1 + 1, sp2);
  String url   = line.substring(sp2 + 1);
  media_type_t mt = MEDIA_TYPE_MUSIC;
  bool type_ok = true;
  if (tname == "image")      mt = MEDIA_TYPE_IMAGE;
  else if (tname == "text")  mt = MEDIA_TYPE_TEXT;
  else if (tname == "music") mt = MEDIA_TYPE_MUSIC;
  else                       type_ok = false;

  if (!type_ok) {
    Serial.printf("[DL] 未知类型 %s（应为 image|music|text）\n", tname.c_str());
    return;
  }
  ReplHeapObj<media_dl_result_t> r;
  if (!r) {
    Serial.println("[DL] 内存不足");
    return;
  }
  Serial.printf("[DL] 开始下载：%s ← %s\n", name.c_str(), url.c_str());
  bool ok = media_download(url.c_str(), mt, 0, name.c_str(), 0, 20000, r.get());
  if (ok) {
    Serial.printf("[DL] ✅ 完成：%s（%u B / %u 块）\n",
                  r->path, (unsigned)r->bytes, (unsigned)r->chunks);
  } else {
    Serial.printf("[DL] ❌ 失败：%s（累计 %u B，HTTP %d）\n",
                  r->err, (unsigned)r->bytes, r->http_status);
  }
}

static __attribute__((noinline)) void repl_cmd_media_list(void) {
  media_stat_t st;
  if (!media_store_ready()) {
    Serial.println("[Media] 媒体库未就绪（TF 卡挂载？）");
  } else if (!media_store_stat(&st)) {
    Serial.println("[Media] 统计失败");
  } else {
    Serial.printf("[Media] 总 %llu MB / 剩 %llu MB\n",
                  (unsigned long long)(st.total_kb / 1024),
                  (unsigned long long)(st.free_kb / 1024));
    ReplHeapBuf buf(16 * 64);
    if (!buf) {
      Serial.println("[Media] 内存不足");
      return;
    }
    /* 遍历全部 MEDIA_TYPE_COUNT 种类型（包含 MEDIA_TYPE_VOICE，防止指针表缺项空指针解引用） */
    for (int i = 0; i < MEDIA_TYPE_COUNT; ++i) {
      const char* tname = media_type_name((media_type_t)i);
      if (!tname || !tname[0]) tname = "unknown";
      uint32_t n = media_store_list((media_type_t)i, buf.data(), 16, 64);
      Serial.printf("  %-5s %u 个\n", tname, (unsigned)n);
      for (uint32_t k = 0; k < n && k < 16; ++k) {
        Serial.printf("      %s\n", buf.data() + k * 64);
      }
    }
  }
}

static __attribute__((noinline)) void repl_cmd_play(const String& line) {
  String name = line.substring(5);
  name.trim();
  if (name.length() == 0) {
    Serial.println("[Play] 用法：PLAY <文件名>（支持 /sdcard/media/music、/sdcard/music、/sdcard）");
    return;
  }

  char path[288] = {0};
  bool found = false;
  struct stat st;
  if (name.startsWith("/sdcard/")) {
    snprintf(path, sizeof(path), "%s", name.c_str());
    found = (stat(path, &st) == 0 && !S_ISDIR(st.st_mode));
  } else {
    char mdir[160] = {0};
    const char* dirs[3] = { nullptr, "/sdcard/music", "/sdcard" };
    if (media_store_dir(MEDIA_TYPE_MUSIC, mdir, sizeof(mdir))) {
      dirs[0] = mdir;
    } else {
      dirs[0] = "/sdcard/media/music";
    }
    char cand[288];
    for (int i = 0; i < 3; ++i) {
      if (!dirs[i]) continue;
      const int pn = snprintf(cand, sizeof(cand), "%s/%s", dirs[i], name.c_str());
      if (pn > 0 && pn < (int)sizeof(cand) &&
          stat(cand, &st) == 0 && !S_ISDIR(st.st_mode)) {
        snprintf(path, sizeof(path), "%s", cand);
        found = true;
        break;
      }
    }
    if (!found) {
      snprintf(path, sizeof(path), "%s/%s", dirs[0], name.c_str());
    }
  }

  audioplay::Err e = audioplay::audio_out.play(path);
  if (e == audioplay::Err::OK) {
    Serial.printf("[Play] ▶ %s（44.1kHz/立体声/16bit → A2DP）\n", path);
  } else {
    const char* why = audioplay::audio_out.decoder_reason();
    Serial.printf("[Play] ❌ 失败：%s（%s）%s%s\n",
                  path, audioplay::err_name(e),
                  (why && why[0]) ? " -- " : "",
                  (why && why[0]) ? why : "");
  }
}

static __attribute__((noinline)) void repl_cmd_rmmedia(const String& line) {
  int sp = find_space_from(line, 8, 1);
  if (sp < 0) { Serial.println("[Media] 用法：RMMEDIA <image|music|text> <文件名>"); }
  else {
    String tname = line.substring(8, sp);
    String name  = line.substring(sp + 1);
    media_type_t mt = MEDIA_TYPE_MUSIC;
    if (tname == "image")     mt = MEDIA_TYPE_IMAGE;
    else if (tname == "text") mt = MEDIA_TYPE_TEXT;
    bool ok = media_store_delete(mt, name.c_str());
    Serial.printf("[Media] %s %s\n", ok ? "已删除" : "删除失败", name.c_str());
  }
}

static __attribute__((noinline)) void repl_cmd_caps(void) {
  static char caps_buf[768];
  const size_t need = cap_render(nullptr, 0);
  if (need + 1 > sizeof(caps_buf)) {
    Serial.printf("[Caps] 清单需要 %u 字节，缓冲只有 %u\n",
                  (unsigned)need, (unsigned)sizeof(caps_buf));
  } else {
    (void)cap_render(caps_buf, sizeof(caps_buf));
    Serial.print(caps_buf);
    Serial.printf("[Caps] 共 %d 项，其中对 AI 开放 %d 项\n",
                  cap_total_items(), cap_total_for_ai());
  }
}

static __attribute__((noinline)) void repl_cmd_chat(const String& line) {
  String umsg = line.substring(5);
  umsg.trim();
  char say_buf[192] = {0};
  if (cpet_chat_turn(umsg.c_str(), say_buf, sizeof(say_buf))) {
    Serial.printf("[Chat] %s\n", say_buf);
  } else {
    Serial.printf("[Chat] ❌ %s\n", say_buf[0] ? say_buf : "(失败)");
  }
}

static __attribute__((noinline)) void repl_cmd_paint(const String& line) {
  String prompt = line.substring(6);
  prompt.trim();
  char hint_buf[160] = {0};
  if (cpet_run_ai_painter(nullptr, prompt.c_str(), hint_buf, sizeof(hint_buf))) {
    Serial.printf("[Paint] ✅ %s\n", hint_buf);
  } else {
    Serial.printf("[Paint] ❌ %s\n", hint_buf[0] ? hint_buf : "(失败)");
  }
}

static __attribute__((noinline)) void repl_cmd_build2(const String& line) {
  String rest = line.substring(7);
  rest.trim();
  int sp = find_space_from(rest, 0, 1);
  if (sp < 0) {
    Serial.println("[Build2] 用法：BUILD2 <app_id> <需求描述>");
  } else {
    String appid = rest.substring(0, sp);
    String spec  = rest.substring(sp + 1);
    char why[192] = {0};
    if (cpet_run_build_pipeline(appid.c_str(), spec.c_str(), why, sizeof(why))) {
      Serial.printf("[Build2] ✅ %s 已通过静态编译+干跑自检并安装启动\n", appid.c_str());
    } else {
      Serial.printf("[Build2] ❌ %s：%s\n", appid.c_str(), why[0] ? why : "(失败)");
    }
  }
}

static const char* loc_mode_name(loc_privacy_mode_t m) {
  switch (m) {
    case LOC_PRIVACY_OFF:     return "off";
    case LOC_PRIVACY_GHOST:   return "ghost";
    case LOC_PRIVACY_FUZZY:   return "fuzzy";
    case LOC_PRIVACY_PRECISE: return "precise";
    default:                  return "unknown";
  }
}

static const char* loc_err_name(loc_status_t st) {
  switch (st) {
    case LOC_OK:                return "OK";
    case LOC_ERR_INVALID_ARG:   return "INVALID_ARG";
    case LOC_ERR_NOT_INIT:      return "NOT_INIT";
    case LOC_ERR_PRIVACY_OFF:   return "PRIVACY_OFF";
    case LOC_ERR_NO_SERVER_URL: return "NO_SERVER_URL";
    case LOC_ERR_HTTP_FAIL:     return "HTTP_FAIL";
    case LOC_ERR_AUTH_FAIL:     return "AUTH_FAIL";
    case LOC_ERR_BAD_RESPONSE:  return "BAD_RESPONSE";
    case LOC_ERR_INVALID_CODE:  return "INVALID_CODE";
    case LOC_ERR_NOT_FOUND:     return "NOT_FOUND";
    case LOC_ERR_PEERS_FULL:    return "PEERS_FULL";
    case LOC_ERR_COOLDOWN:      return "COOLDOWN";
    case LOC_ERR_NO_KEY:        return "NO_KEY";
    case LOC_ERR_CRYPTO_FAIL:   return "CRYPTO_FAIL";
    case LOC_ERR_REPLAY:        return "REPLAY";
    default:                    return "ERR";
  }
}

static __attribute__((noinline)) void repl_cmd_loc_status(void) {
  char srv[LOC_URL_MAX] = {0};
  (void)loc_share_get_server_url(srv, sizeof(srv));
  loc_fix_t fix = {};
  const bool has_fix = loc_share_get_effective_fix(&fix);
  const bool is_sim = loc_share_is_simulated_fix();
  char code[LOC_PAIR_CODE_LEN] = {0};
  uint32_t ttl = 0;
  const bool has_code = loc_share_get_pair_code(code, sizeof(code), &ttl);
  char pk_fp[LOC_FINGERPRINT_MAX] = {0};
  (void)loc_share_get_pubkey_fingerprint(pk_fp, sizeof(pk_fp));
  Serial.printf("[LOC] id=%s pet=%s mode=%s pk_fp=%s server=%s\n",
                loc_share_get_device_id(),
                loc_share_get_pet_name(),
                loc_mode_name(loc_share_get_privacy_mode()),
                pk_fp[0] ? pk_fp : "(未生成)",
                srv[0] ? srv : "(未设置)");
  Serial.println("[LOC] Cipher: PQC X25519+ML-KEM-512 (FIPS 203) + AES-256-GCM");
  char self_place[32] = {0};
  loc_share_get_self_place(self_place, sizeof(self_place));
  if (has_fix) {
    Serial.printf("[LOC] fix=%.6f,%.6f place=%s floor=%d src=%s cached=%d age=%us sats=%u\n",
                  fix.lat, fix.lon,
                  self_place[0] ? self_place : "-",
                  (int)loc_share_get_floor(),
                  is_sim ? "SIM" : (fix.is_cached ? "CACHE" : "GNSS"),
                  fix.is_cached ? 1 : 0, (unsigned)fix.cache_age_sec, (unsigned)fix.sats);
  } else {
    Serial.printf("[LOC] fix=无有效坐标 place=%s\n", self_place[0] ? self_place : "待定位");
  }
  loc_gnss_diag_t gnss_diag = {};
  (void)loc_share_get_gnss_diag(&gnss_diag);
  Serial.printf("[LOC] gnss_raw: poll=%u fix=%u sats=%u nmea=%u gga=%u flags=0x%02X age=%us\n",
                (unsigned)gnss_diag.poll_ok_cnt,
                (unsigned)gnss_diag.fix,
                (unsigned)gnss_diag.sats,
                (unsigned)gnss_diag.nmea_lines,
                (unsigned)gnss_diag.gga_lines,
                (unsigned)gnss_diag.flags,
                (unsigned)gnss_diag.age_sec);
  Serial.printf("[LOC] pair=%s (rem=%us)\n",
                has_code ? code : "(无)", (unsigned)ttl);
  static LocPeer peers[LOC_MAX_PEERS];
  const size_t n = loc_share_get_peers(peers, LOC_MAX_PEERS);
  Serial.printf("[LOC] peers=%u\n", (unsigned)n);
  for (size_t i = 0; i < n; ++i) {
    Serial.printf("  [%u] %s (%s) online=%d place=%s dist=%.1fm dir=%s(%u°) cached=%d e2ee=%d pqc=%d sas=%s msg=%s\n",
                  (unsigned)i, peers[i].device_id, peers[i].pet_name,
                  peers[i].online ? 1 : 0,
                  peers[i].place_label[0] ? peers[i].place_label : "-",
                  (double)peers[i].distance_m,
                  peers[i].bearing_dir, (unsigned)peers[i].bearing_deg,
                  peers[i].is_cached ? 1 : 0,
                  peers[i].has_e2ee ? 1 : 0,
                  peers[i].has_pqc ? 1 : 0,
                  (peers[i].has_e2ee && peers[i].sas_code[0]) ? peers[i].sas_code : "----",
                  peers[i].last_msg[0] ? peers[i].last_msg : "(无)");
  }
}

static __attribute__((noinline)) void repl_cmd_loc_add(const char* code6) {
  ReplHeapObj<LocPeer> peer;
  if (!peer) {
    Serial.println("[LOC] ❌ 内存不足");
    return;
  }
  memset(peer.get(), 0, sizeof(LocPeer));
  const loc_status_t st = loc_share_add_friend_by_code(code6, peer.get());
  if (st == LOC_OK) {
    Serial.printf("[LOC] ✅ 已添加好友: %s (%s)\n", peer->device_id, peer->pet_name);
  } else {
    Serial.printf("[LOC] ❌ ADD 失败: %s\n", loc_err_name(st));
  }
}

static __attribute__((noinline)) void repl_cmd_loc(const String& line) {
  String sub = (line.length() > 4) ? line.substring(4) : String("STATUS");
  sub.trim();
  const char* arg = sub.c_str();
  if (!loc_share_is_initialized()) {
    Serial.println("[LOC] ❌ 未初始化");
  } else if (strcmp(arg, "STATUS") == 0 || arg[0] == '\0') {
    repl_cmd_loc_status();
  } else if (strncmp(arg, "MODE ", 5) == 0) {
    const char* mstr = arg + 5;
    while (*mstr == ' ') ++mstr;
    loc_privacy_mode_t m = LOC_PRIVACY_FUZZY;
    bool ok = true;
    if (strcmp(mstr, "off") == 0 || strcmp(mstr, "OFF") == 0) m = LOC_PRIVACY_OFF;
    else if (strcmp(mstr, "ghost") == 0 || strcmp(mstr, "GHOST") == 0) m = LOC_PRIVACY_GHOST;
    else if (strcmp(mstr, "fuzzy") == 0 || strcmp(mstr, "FUZZY") == 0) m = LOC_PRIVACY_FUZZY;
    else if (strcmp(mstr, "precise") == 0 || strcmp(mstr, "PRECISE") == 0) m = LOC_PRIVACY_PRECISE;
    else ok = false;
    if (!ok) {
      Serial.println("[LOC] 用法：LOC MODE <off|ghost|fuzzy|precise>");
    } else {
      const loc_status_t st = loc_share_set_privacy_mode(m);
      if (st == LOC_OK && s_loc_change_fn) s_loc_change_fn();
      Serial.printf("[LOC] mode -> %s (%s)\n", loc_mode_name(m), loc_err_name(st));
    }
  } else if (strncmp(arg, "SERVER ", 7) == 0) {
    const char* url = arg + 7;
    while (*url == ' ') ++url;
    const loc_status_t st = loc_share_set_server_url(url);
    Serial.printf("[LOC] server -> %s (%s)\n", url, loc_err_name(st));
  } else if (strcmp(arg, "PAIR") == 0) {
    char code[LOC_PAIR_CODE_LEN] = {0};
    uint32_t ttl = 0;
    const loc_status_t st = loc_share_refresh_pair_code(code, sizeof(code), &ttl);
    if (st == LOC_OK) {
      Serial.printf("[LOC] ✅ pair_code=%s ttl=%us\n", code, (unsigned)ttl);
    } else {
      Serial.printf("[LOC] ❌ PAIR 失败: %s\n", loc_err_name(st));
    }
  } else if (strncmp(arg, "ADD ", 4) == 0) {
    const char* code6 = arg + 4;
    while (*code6 == ' ') ++code6;
    repl_cmd_loc_add(code6);
  } else if (strncmp(arg, "POKE ", 5) == 0) {
    const char* pid = arg + 5;
    while (*pid == ' ') ++pid;
    uint32_t retry = 0;
    const loc_status_t st = loc_share_send_poke(pid, &retry);
    if (st == LOC_OK) {
      Serial.printf("[LOC] ✅ 已拍一拍 %s\n", pid);
    } else if (st == LOC_ERR_COOLDOWN) {
      Serial.printf("[LOC] 拍一拍冷却中，剩余 %us\n", (unsigned)retry);
    } else {
      Serial.printf("[LOC] ❌ POKE 失败: %s\n", loc_err_name(st));
    }
  } else if (strncmp(arg, "SIM ", 4) == 0) {
    const char* p = arg + 4;
    while (*p == ' ') ++p;
    if (strcmp(p, "OFF") == 0 || strcmp(p, "off") == 0 || strcmp(p, "CLEAR") == 0 || strcmp(p, "clear") == 0) {
      loc_share_clear_simulated_fix();
      if (s_loc_change_fn) s_loc_change_fn();
      Serial.println("[LOC] 已清除模拟坐标");
    } else {
      double lat = 0.0, lon = 0.0;
      bool matched = false;
      if (strcmp(p, "校外") == 0 || strcmp(p, "outside") == 0 || strcmp(p, "OUTSIDE") == 0) {
        lat = 30.00450;
        lon = 120.00600;
        matched = true;
      } else if (campus_map_find_by_name(p, &lat, &lon)) {
        matched = true;
      } else if (sscanf(p, "%lf %lf", &lat, &lon) == 2) {
        matched = true;
      }
      if (matched) {
        const loc_status_t st = loc_share_set_simulated_fix(lat, lon);
        if (st == LOC_OK && s_loc_change_fn) s_loc_change_fn();
        char place[32] = {0};
        loc_share_get_self_place(place, sizeof(place));
        Serial.printf("[LOC] sim=%.6f,%.6f place=%s (%s)\n",
                      lat, lon, place[0] ? place : "-", loc_err_name(st));
      } else {
        Serial.println("[LOC] 用法：LOC SIM <楼名|校外|lat lon|CLEAR|OFF>");
      }
    }
  } else if (strncmp(arg, "MSG ", 4) == 0) {
    const char* p = arg + 4;
    while (*p == ' ') ++p;
    const char* sp = strchr(p, ' ');
    if (!sp) {
      Serial.println("[LOC] 用法：LOC MSG <peer_id> <text>");
    } else {
      String peer_id = String(p).substring(0, (int)(sp - p));
      peer_id.trim();
      const char* text = sp + 1;
      while (*text == ' ') ++text;
      if (peer_id.length() == 0 || *text == '\0') {
        Serial.println("[LOC] 用法：LOC MSG <peer_id> <text>");
      } else {
        const loc_status_t st = loc_share_send_msg(peer_id.c_str(), text);
        if (st == LOC_OK) {
          Serial.printf("[LOC] ✅ 已发送 E2EE 短消息给 %s\n", peer_id.c_str());
        } else {
          Serial.printf("[LOC] ❌ MSG 失败: %s\n", loc_err_name(st));
        }
      }
    }
  } else if (strncmp(arg, "SAS ", 4) == 0) {
    const char* pid = arg + 4;
    while (*pid == ' ') ++pid;
    char sas[LOC_SAS_MAX] = {0};
    const loc_status_t st = loc_share_get_peer_sas(pid, sas, sizeof(sas));
    if (st == LOC_OK) {
      char pk_fp[LOC_FINGERPRINT_MAX] = {0};
      (void)loc_share_get_pubkey_fingerprint(pk_fp, sizeof(pk_fp));
      Serial.printf("[LOC] SAS(%s)=%s (本机 pk_fp=%s，请面对面核对 4 位码)\n",
                    pid, sas, pk_fp[0] ? pk_fp : "-");
    } else {
      Serial.printf("[LOC] ❌ SAS 查询失败: %s\n", loc_err_name(st));
    }
  } else if (strcmp(arg, "SYNC") == 0) {
    const loc_status_t st = loc_share_sync();
    Serial.printf("[LOC] SYNC -> %s (peers=%u)\n",
                  loc_err_name(st), (unsigned)loc_share_get_peer_count());
  } else {
    Serial.println("[LOC] 用法：LOC <STATUS|MODE <off|ghost|fuzzy|precise>|SERVER <url>|PAIR|ADD <code6>|POKE <peer_id>|MSG <peer_id> <text>|SAS <peer_id>|SIM <lat> <lon>|SYNC>");
  }
}

static __attribute__((noinline)) void repl_cmd_pokefx_print(const cpet_poke_fx_t* fx) {
  if (!fx) return;
  Serial.printf("[POKEFX] mode=%s(%u) vib=%s(%u,%s/%umv) led=#%06lX(%s) screen=%s(%u) text=%s\n",
                config_store_poke_mode_name(fx->mode), (unsigned)fx->mode,
                config_store_vib_pattern_name(fx->vib_pattern), (unsigned)fx->vib_pattern,
                config_store_vib_level_name(fx->vib_level),
                (unsigned)config_store_vib_level_mv(fx->vib_level),
                (unsigned long)(fx->led_rgb & 0xFFFFFFu),
                config_store_poke_led_style_name(fx->led_style),
                config_store_poke_screen_style_name(fx->screen_style),
                (unsigned)fx->screen_style,
                fx->screen_text[0] ? fx->screen_text : "(默认:<好友名> 拍了拍你)");
}

static __attribute__((noinline)) void repl_cmd_pokefx(const String& line) {
  cpet_config_t* cfg = config_store_global();
  String sub = (line.length() > 6) ? line.substring(6) : String("");
  sub.trim();
  const char* arg = sub.c_str();
  if (arg[0] == '\0' || strcmp(arg, "STATUS") == 0 || strcmp(arg, "GET") == 0) {
    repl_cmd_pokefx_print(&cfg->poke_fx);
  } else if (strncmp(arg, "SET ", 4) == 0) {
    const char* json = arg + 4;
    while (*json == ' ') ++json;
    cpet_poke_fx_patch_t patch;
    if (!config_store_poke_fx_parse_patch(json, strlen(json), &patch) ||
        !config_store_poke_fx_apply_patch(&cfg->poke_fx, &patch)) {
      Serial.println("[POKEFX] ❌ 无效 JSON 或未包含有效字段");
    } else {
      if (patch.has_vib_level && cpet_hal()) {
        /* 仅安全切换 DLDO1 档位并保持马达关闭（先关断→等稳定→改压→保持关闭） */
        cpet_hal()->vibrate_set_level(cfg->poke_fx.vib_level);
      }
      cpet_save_cfg_nvs();
      Serial.println("[POKEFX] ✅ 已更新并持久化到 NVS");
      repl_cmd_pokefx_print(&cfg->poke_fx);
    }
  } else if (strcmp(arg, "TEST") == 0 || strncmp(arg, "TEST ", 5) == 0) {
    const char* sender = "测试好友";
    if (arg[4] == ' ') {
      const char* p = arg + 5;
      while (*p == ' ') ++p;
      if (*p != '\0') sender = p;
    }
    cpet_trigger_poke_fx_local(sender);
  } else {
    Serial.println("[POKEFX] 用法：POKEFX | POKEFX SET <json> | POKEFX TEST [sender]");
  }
}

static __attribute__((noinline)) void repl_cmd_rail(const String& line) {
  String sub = (line.length() > 4) ? line.substring(4) : String("");
  sub.trim();
  const char* arg = sub.c_str();
  if (arg[0] == '\0' || strcasecmp(arg, "STATUS") == 0) {
    Serial.println("[RAIL] PMIC 电源轨状态：");
    for (int i = 0; i < (int)TG28_RAIL_COUNT; ++i) {
      tg28_rail_t r = (tg28_rail_t)i;
      bool on = false, dis = false;
      uint16_t mv = 0;
      (void)tg28_get_rail_info(r, &mv, &on, &dis);
      const char* tag = "";
      if (tg28_rail_is_core(r)) tag = " [CORE/MAIN-I2C-CLAMP PROTECTED]";
      else if (tg28_rail_has_pico_i2c_clamp(r)) tag = " [PICO-I2C-WARN]";
      else if (tg28_rail_is_safe_all_ext(r)) tag = " [SAFE-EXT]";
      Serial.printf("  %-6s  %-3s  %4umV  %-8s%s\n",
                    tg28_rail_name(r), on ? "ON" : "OFF", (unsigned)mv,
                    dis ? "LOCKED" : "UNLOCKED", tag);
    }
    return;
  }

  bool turn_off = false;
  const char* target = nullptr;
  if (strncasecmp(arg, "OFF ", 4) == 0) {
    turn_off = true;
    target = arg + 4;
  } else if (strncasecmp(arg, "ON ", 3) == 0) {
    turn_off = false;
    target = arg + 3;
  } else {
    Serial.println("[RAIL] 用法：RAIL | RAIL OFF <轨名|ALL_EXT> [FORCE] | RAIL ON <轨名|ALL_EXT>");
    return;
  }
  while (*target == ' ') ++target;
  if (*target == '\0') {
    Serial.println("[RAIL] 请指定轨名（安全外设: ALDO3/ALDO4/BLDO1/DLDO1/DLDO2；受控传感器: ALDO1/ALDO2）或 ALL_EXT");
    return;
  }
  char rail_tok[16] = {0};
  const char* sp = strchr(target, ' ');
  size_t rlen = sp ? (size_t)(sp - target) : strlen(target);
  if (rlen >= sizeof(rail_tok)) rlen = sizeof(rail_tok) - 1;
  memcpy(rail_tok, target, rlen);
  rail_tok[rlen] = '\0';

  bool has_force = false;
  if (sp) {
    const char* opt = sp + 1;
    while (*opt == ' ') ++opt;
    if (*opt != '\0') {
      if (strcasecmp(opt, "FORCE") == 0) {
        has_force = true;
      } else {
        Serial.println("[RAIL] 用法：RAIL | RAIL OFF <轨名|ALL_EXT> [FORCE] | RAIL ON <轨名|ALL_EXT>");
        return;
      }
    }
  }

  if (strcasecmp(rail_tok, "ALL_EXT") == 0) {
    for (int i = 0; i < (int)TG28_RAIL_COUNT; ++i) {
      tg28_rail_t r = (tg28_rail_t)i;
      if (!tg28_rail_is_safe_all_ext(r)) continue;
      (void)tg28_set_rail_disabled(r, turn_off);
    }
    if (turn_off) {
      Serial.println("[RAIL] ✅ 已物理关断并软件锁定安全外设白名单轨 (ALDO3/ALDO4/BLDO1/DLDO1/DLDO2)；核心及 I2C 钳位轨已跳过");
    } else {
      Serial.println("[RAIL] ✅ 已解除安全外设白名单轨软件禁能锁（不会自动上电，由后续业务按需开启）");
    }
    return;
  }
  tg28_rail_t r = TG28_RAIL_ALDO1;
  if (!tg28_rail_from_name(rail_tok, &r)) {
    Serial.printf("[RAIL] ❌ 未知电源轨: %s\n", rail_tok);
    return;
  }
  if (turn_off && tg28_rail_is_core(r)) {
    Serial.printf("[RAIL] ❌ 拒绝禁能核心/主I2C保护轨 %s [CORE/MAIN-I2C-CLAMP PROTECTED]（关断将导致掉电或主 I2C 永久锁死！）\n",
                  tg28_rail_name(r));
    return;
  }
  if (turn_off && tg28_rail_has_pico_i2c_clamp(r) && !has_force) {
    Serial.printf("[RAIL] ⚠️ %s 挂载 PICO 共享 DPS_I2C 传感器，PICO 上电时关断会钳位传感器总线；如遇紧急短路需强切，请执行: RAIL OFF %s FORCE\n",
                  tg28_rail_name(r), tg28_rail_name(r));
    return;
  }
  esp_err_t err = tg28_set_rail_disabled(r, turn_off);
  if (err == ESP_OK) {
    if (turn_off) {
      Serial.printf("[RAIL] ✅ %s 已立即物理关断并加全局软件锁（后续上电将被硬拦截）\n", tg28_rail_name(r));
    } else {
      Serial.printf("[RAIL] ✅ %s 已解除软件禁能锁（不会自动上电，需由驱动按需开启）\n", tg28_rail_name(r));
    }
  } else {
    Serial.printf("[RAIL] ❌ 操作失败: %s (0x%x)\n", tg28_rail_name(r), (unsigned)err);
  }
}

static __attribute__((noinline)) void repl_cmd_led(const String& line) {
  cpet_config_t* cfg = config_store_global();
  String sub = (line.length() > 3) ? line.substring(3) : String("");
  sub.trim();
  if (sub.length() == 0) {
    Serial.printf("[LED] cfg.led_enabled=%s, runtime_locked=%s\n",
                  (!cfg || cfg->led_enabled) ? "ON" : "OFF",
                  cpet_hal_is_led_disabled() ? "YES" : "NO");
  } else if (strcasecmp(sub.c_str(), "OFF") == 0) {
    if (cfg) cfg->led_enabled = false;
    cpet_hal_set_led_disabled(true);
    cpet_save_cfg_nvs();
    Serial.println("[LED] ✅ 全局 WS2812 灯效锁已开启 (LED OFF，已发 3 次灭灯帧并持久化到 NVS)");
  } else if (strcasecmp(sub.c_str(), "ON") == 0) {
    if (cfg) cfg->led_enabled = true;
    cpet_hal_set_led_disabled(false);
    cpet_save_cfg_nvs();
    Serial.println("[LED] ✅ 全局 WS2812 灯效锁已解除 (LED ON，已持久化到 NVS，仅按事件触发)");
  } else {
    Serial.println("[LED] 用法：LED | LED ON | LED OFF");
  }
}

static __attribute__((noinline)) void repl_cmd_ai_switch(const String& line) {
  cpet_config_t* cfg = config_store_global();
  if (line == "AI") {
    Serial.printf("[AI] 全局开关=%s\n", (!cfg || cfg->ai_enabled) ? "ON" : "OFF");
  } else if (line == "AI OFF") {
    if (cfg) cfg->ai_enabled = false;
    net_proxy.set_ai_enabled(false);
    cpet_save_cfg_nvs();
    Serial.println("[AI] ✅ 云端 AI 总开关已关闭 (AI OFF)，已持久化到 NVS（0 请求/0 token）");
  } else if (line == "AI ON") {
    if (cfg) cfg->ai_enabled = true;
    net_proxy.set_ai_enabled(true);
    cpet_save_cfg_nvs();
    Serial.println("[AI] ✅ 云端 AI 总开关已开启 (AI ON)，已持久化到 NVS");
  }
}

static __attribute__((noinline)) void repl_cmd_trace(const String& line) {
  cpet_config_t* cfg = config_store_global();
  String sub = (line.length() > 5) ? line.substring(5) : String("");
  sub.trim();
  if (sub.length() == 0) {
    Serial.printf("[TRACE] show_build_trace=%s\n",
                  (!cfg || cfg->show_build_trace) ? "ON" : "OFF");
  } else if (strcasecmp(sub.c_str(), "OFF") == 0) {
    if (cfg) cfg->show_build_trace = false;
    cpet_save_cfg_nvs();
    Serial.println("[TRACE] ✅ 自编程 1/4~4/4 过程展示已关闭 (TRACE OFF)，已持久化到 NVS");
  } else if (strcasecmp(sub.c_str(), "ON") == 0) {
    if (cfg) cfg->show_build_trace = true;
    cpet_save_cfg_nvs();
    Serial.println("[TRACE] ✅ 自编程 1/4~4/4 过程展示已开启 (TRACE ON)，已持久化到 NVS");
  } else {
    Serial.println("[TRACE] 用法：TRACE | TRACE ON | TRACE OFF");
  }
}

EXT_RAM_BSS_ATTR static char s_repl_bt_json[1536];

static __attribute__((noinline)) bool repl_bt_exec(uint16_t op, const uint8_t* payload, size_t plen) {
  if (!hspi_master_ready()) {
    Serial.println("[BT] PICO HSPI 未就绪");
    return false;
  }
  s_repl_bt_json[0] = '\0';
  esp_err_t err = hspi_bt_ctrl(op, payload, plen, s_repl_bt_json, sizeof(s_repl_bt_json));
  if (err != ESP_OK) {
    Serial.printf("[BT] HSPI 错误: 0x%x\n", (unsigned)err);
    return false;
  }
  return true;
}

static __attribute__((noinline)) void repl_cmd_btaddr(void) {
  if (!repl_bt_exec(HSPI_BT_OP_STATUS, nullptr, 0)) return;
  JsonDocument doc;
  if (deserializeJson(doc, s_repl_bt_json) != DeserializationError::Ok) {
    Serial.printf("[BT] 状态: %s\n", s_repl_bt_json);
    return;
  }
  uint8_t st = doc["st"] | (uint8_t)0;
  uint8_t chime = doc["chime"] | (uint8_t)1;
  const char* mac = doc["mac"] | "";
  const char* name = doc["name"] | "";
  Serial.printf("[BT] st=%u peer=%s name=%s chime=%s\n",
                (unsigned)st, mac[0] ? mac : "(none)", name[0] ? name : "(none)",
                chime ? "ON" : "OFF");
}

static __attribute__((noinline)) void repl_cmd_btscan(void) {
  if (!repl_bt_exec(HSPI_BT_OP_SCAN, nullptr, 0)) return;
  Serial.println("[BT] 已发起蓝牙耳机扫描（12s，CoD/EIR 过滤），用 BTLIST 查看结果");
}

static __attribute__((noinline)) void repl_cmd_btlist(void) {
  if (!repl_bt_exec(HSPI_BT_OP_STATUS, nullptr, 0)) return;
  JsonDocument doc;
  if (deserializeJson(doc, s_repl_bt_json) != DeserializationError::Ok) {
    Serial.printf("[BT] 状态: %s\n", s_repl_bt_json);
    return;
  }
  uint8_t st = doc["st"] | (uint8_t)0;
  JsonArrayConst arr = doc["list"].as<JsonArrayConst>();
  Serial.printf("[BT] st=%u 扫描列表(%u):\n", (unsigned)st, arr.isNull() ? 0u : (unsigned)arr.size());
  if (!arr.isNull()) {
    unsigned idx = 0;
    for (JsonObjectConst item : arr) {
      Serial.printf("  [%u] %s  \"%s\"  rssi=%d\n",
                    idx++, item["mac"] | "", item["name"] | "", (int)(item["rssi"] | 0));
    }
  }
}

static __attribute__((noinline)) void repl_cmd_btconn(const String& line) {
  String arg = (line.length() > 7) ? line.substring(7) : String("");
  arg.trim();
  if (arg.length() == 0) {
    Serial.println("[BT] 用法：BTCONN <index|AA:BB:CC:DD:EE:FF>");
    return;
  }
  char target_mac[24] = {0};
  if (arg.indexOf(':') < 0) {
    char* endp = nullptr;
    unsigned long idx = strtoul(arg.c_str(), &endp, 10);
    if (!endp || *endp != '\0') {
      Serial.println("[BT] 参数需为列表序号或 AA:BB:CC:DD:EE:FF");
      return;
    }
    if (!repl_bt_exec(HSPI_BT_OP_STATUS, nullptr, 0)) return;
    JsonDocument doc;
    if (deserializeJson(doc, s_repl_bt_json) != DeserializationError::Ok) return;
    JsonArrayConst arr = doc["list"].as<JsonArrayConst>();
    if (arr.isNull() || idx >= arr.size()) {
      Serial.printf("[BT] 序号越界: %lu (当前 %u 台)\n", idx, arr.isNull() ? 0u : (unsigned)arr.size());
      return;
    }
    const char* m = arr[idx]["mac"] | "";
    snprintf(target_mac, sizeof(target_mac), "%s", m);
  } else {
    snprintf(target_mac, sizeof(target_mac), "%s", arg.c_str());
  }
  if (!target_mac[0]) {
    Serial.println("[BT] 目标 MAC 为空");
    return;
  }
  if (repl_bt_exec(HSPI_BT_OP_CONNECT, (const uint8_t*)target_mac, strlen(target_mac))) {
    Serial.printf("[BT] 正在连接 %s ...\n", target_mac);
  }
}

static __attribute__((noinline)) void repl_cmd_btdisc(void) {
  if (repl_bt_exec(HSPI_BT_OP_DISCONNECT, nullptr, 0)) {
    Serial.println("[BT] 已发送断开并清除自动回连指令");
  }
}

static __attribute__((noinline)) void repl_cmd_btchime(const String& line) {
  cpet_config_t* cfg = config_store_global();
  String sub = (line.length() > 7) ? line.substring(7) : String("");
  sub.trim();
  if (sub.length() == 0) {
    Serial.printf("[BT] chime=%s\n", (!cfg || cfg->bt_chime_enabled) ? "ON" : "OFF");
  } else if (strcasecmp(sub.c_str(), "ON") == 0 || strcasecmp(sub.c_str(), "OFF") == 0) {
    bool en = (strcasecmp(sub.c_str(), "ON") == 0);
    if (cfg) {
      cfg->bt_chime_enabled = en;
      cpet_save_cfg_nvs();
    }
    uint8_t v = en ? 1u : 0u;
    (void)repl_bt_exec(HSPI_BT_OP_CHIME_SET, &v, 1);
    Serial.printf("[BT] 《欢乐颂》连机提示音=%s（已持久化 NVS）\n", en ? "ON" : "OFF");
  } else if (strcasecmp(sub.c_str(), "TEST") == 0) {
    if (repl_bt_exec(HSPI_BT_OP_TEST_CHIME, nullptr, 0)) {
      Serial.println("[BT] 已触发《欢乐颂》试听");
    }
  } else {
    Serial.println("[BT] 用法：BTCHIME [ON|OFF|TEST]");
  }
}

static __attribute__((noinline)) void repl_dispatch_line(const String& line) {
  if (s_line_hook_fn && s_line_hook_fn(line.c_str())) {
    /* 已由系统命令钩子处理（如 PINCLEAR / LOCKNOW / WRIST / WP_*） */
  } else if (line[0] == '{') {
    repl_cmd_rule_json(line);
  } else if (line.length() == 4 && line.startsWith("KEY") &&
             line[3] >= '1' && line[3] <= '4') {
    repl_cmd_key_press(line);
  } else if (line == "LIST") {
    JsonDocument doc;
    io_engine.to_json(doc);
    serializeJsonPretty(doc, Serial);
    Serial.println();
  } else if (line == "SENSE") {
    const EnvironmentalSense& s = cyber_pet.sense();
    Serial.printf("[SENSE] T=%.1f P=%.1f RH=%.1f steps=%d shake=%d batt=%u\n",
                  s.temperature, s.pressure_hPa, s.humidity, s.steps,
                  s.shaking, s.battery_pct);
  } else if (line == "MOOD") {
    Serial.printf("[MOOD] 心情=%s 语气=%s\n", cyber_pet.mood_name(),
                  cyber_pet.tone_prompt().c_str());
  } else if (line.startsWith("EVENT ")) {
    repl_cmd_event(line);
  } else if (line == "KEYSYNC" || line == "KEY") {
    repl_cmd_keysync();
  } else if (line == "APIKEY" || line.startsWith("APIKEY ")) {
    repl_cmd_apikey(line);
  } else if (line == "ASRKEY" || line.startsWith("ASRKEY ")) {
    repl_cmd_asrkey(line);
  } else if (line == "VOICE" || line.startsWith("VOICE ")) {
    repl_cmd_voice(line);
  } else if (line == "KEYSTATE") {
    Serial.printf("[Key] %s｜endpoint=%s model=%s\n",
                  ai_engine.has_api_key() ? "已持有 key" : "无 key",
                  ai_engine.endpoint(), ai_engine.model());
  } else if (line == "NETSTAT") {
    repl_cmd_netstat();
  } else if (line == "WIFI") {
    Serial.println("[WiFi] 用法：WIFI SCAN | WIFI DEFAULT | WIFI PROV | WIFI <ssid> [password]");
  } else if (line == "WIFI SCAN") {
    repl_cmd_wifi_scan();
  } else if (line.startsWith("WIFI ")) {
    repl_cmd_wifi_set(line);
  } else if (line == "AI" || line == "AI ON" || line == "AI OFF") {
    repl_cmd_ai_switch(line);
  } else if (line.startsWith("AI ")) {
    repl_cmd_ai_oneshot(line, false);
  } else if (line == "RAIL" || line.startsWith("RAIL ")) {
    repl_cmd_rail(line);
  } else if (line == "LED" || line.startsWith("LED ")) {
    repl_cmd_led(line);
  } else if (line == "TRACE" || line.startsWith("TRACE ")) {
    repl_cmd_trace(line);
  } else if (line == "BTADDR") {
    repl_cmd_btaddr();
  } else if (line == "BTSCAN") {
    repl_cmd_btscan();
  } else if (line == "BTLIST") {
    repl_cmd_btlist();
  } else if (line.startsWith("BTCONN ")) {
    repl_cmd_btconn(line);
  } else if (line == "BTDISC") {
    repl_cmd_btdisc();
  } else if (line == "BTCHIME" || line.startsWith("BTCHIME ")) {
    repl_cmd_btchime(line);
  } else if (line.startsWith("BT ")) {
    repl_cmd_ai_oneshot(line, true);
  } else if (line.startsWith("PROG ")) {
    repl_cmd_prog(line);
  } else if (line.startsWith("INSTALL ")) {
    repl_cmd_install(line);
  } else if (line.startsWith("RUN ")) {
    repl_cmd_run(line);
  } else if (line.startsWith("RUNAT ")) {
    repl_cmd_runat(line);
  } else if (line.startsWith("LIMITS ")) {
    repl_cmd_limits(line);
  } else if (line == "RUNSTATE") {
    if (program_store.running()) {
      Serial.printf("[Run] 在跑：%s（已 %u 片）\n",
                    program_store.running_app(),
                    (unsigned)program_store.last_ticks());
    } else {
      Serial.printf("[Run] 空闲｜上次：%s（insns=%u elapsed=%ums）\n",
                    ProgramStore::stop_reason_name(program_store.last_stop_reason()),
                    (unsigned)program_store.last_insns(),
                    (unsigned)program_store.last_elapsed_ms());
    }
  } else if (line == "HALT") {
    if (!program_store.running()) {
      Serial.println("[Run] 当前没有程序在跑");
    } else {
      String id = program_store.running_app();
      program_store.abort_run();
      Serial.printf("[Run] ⏹ %s 已停止（不回滚、不记崩溃）\n", id.c_str());
    }
  } else if (line.startsWith("RESTART ")) {
    repl_cmd_restart(line);
  } else if (line == "SELFTEST") {
    repl_cmd_selftest();
  } else if (line == "APPS") {
    JsonDocument doc;
    program_store.list(doc);
    serializeJsonPretty(doc, Serial);
    Serial.println();
  } else if (line.startsWith("UNBLOCK ")) {
    repl_cmd_unblock(line);
  } else if (line.startsWith("RM ")) {
    repl_cmd_rm(line);
  } else if (line.startsWith("CREATE ")) {
    repl_cmd_create(line);
  } else if (line.startsWith("REFINE ")) {
    repl_cmd_refine(line);
  } else if (line == "SESSIONS") {
    JsonDocument doc;
    app_sessions.list(doc);
    serializeJsonPretty(doc, Serial);
    Serial.println();
  } else if (line.startsWith("RMAPP ")) {
    repl_cmd_rmapp(line);
  } else if (line.startsWith("GET ")) {
    repl_cmd_get(line);
  } else if (line == "MEDIA") {
    repl_cmd_media_list();
  } else if (line.startsWith("PLAY ")) {
    repl_cmd_play(line);
  } else if (line == "PAUSE") {
    audioplay::audio_out.pause();
    Serial.printf("[Play] ⏸ %s\n", audioplay::state_name(audioplay::audio_out.state()));
  } else if (line == "RESUME") {
    audioplay::audio_out.resume();
    Serial.printf("[Play] ▶ %s\n", audioplay::state_name(audioplay::audio_out.state()));
  } else if (line == "STOP") {
    audioplay::audio_out.stop();
    Serial.println("[Play] ⏹ 已停止");
  } else if (line == "NOWPLAYING") {
    audioplay::State st = audioplay::audio_out.state();
    Serial.printf("[Play] 状态=%s 曲目=%s 已下行=%u B（约 %u ms）远端水位=%u%%\n",
                  audioplay::state_name(st),
                  audioplay::audio_out.current()[0] ? audioplay::audio_out.current() : "(无)",
                  (unsigned)audioplay::audio_out.bytes_sent(),
                  (unsigned)audioplay::audio_out.played_ms(),
                  (unsigned)audioplay::audio_out.remote_fill());
  } else if (line.startsWith("RMMEDIA ")) {
    repl_cmd_rmmedia(line);
  } else if (line == "VERSION" || line == "VER") {
    Serial.printf("VERSION: %s (%s build)\n", CPET_VERSION_FULL, CPET_VERSION_STAGE);
  } else if (line == "RELOAD") {
    if (s_reload_fn) { s_reload_fn(); }
    else { Serial.println("[Cfg] 重载钩子未注册（这个构建没有接卡上配置）"); }
  } else if (line == "CAPS" || line == "CAPABILITIES") {
    repl_cmd_caps();
  } else if (line.startsWith("CHAT ")) {
    repl_cmd_chat(line);
  } else if (line.startsWith("PAINT ")) {
    repl_cmd_paint(line);
  } else if (line.startsWith("BUILD2 ")) {
    repl_cmd_build2(line);
  } else if (line == "LOC" || line.startsWith("LOC ")) {
    repl_cmd_loc(line);
  } else if (line == "POKEFX" || line.startsWith("POKEFX ")) {
    repl_cmd_pokefx(line);
  } else if (line == "HELP") {
    Serial.println("REPL: {rule json} | KEY1..4 | LIST | SENSE | MOOD | EVENT <praise|scold|play|feed|ignore|reunion|scare|soothe> | NETSTAT | WIFI SCAN | WIFI DEFAULT | WIFI PROV | WIFI <ssid> [pass] | BTADDR | BTSCAN | BTLIST | BTCONN <index|mac> | BTDISC | BTCHIME [ON|OFF|TEST] | OOBE [RESET] | CHAT <话> | PAINT <画> | BUILD2 <id> <语> | AI [ON|OFF|<语>] | TRACE [ON|OFF] | RAIL [<ON|OFF> <name|ALL_EXT> [FORCE]] | LED [ON|OFF] | PROG <json> | INSTALL <id> <json> | RUN <id> | RUNAT <id> <ms> <ticks> | LIMITS <id> [<ms> <ticks>] | RESTART <id> | HALT | RUNSTATE | SELFTEST | APPS | UNBLOCK <id> | RM <id> | CREATE <id> <rule|dsl|bt> <语> | REFINE <id> <语> | SESSIONS | RMAPP <id> | APIKEY <sk-...> | ASRKEY <key> | VOICE [sec] | KEYSYNC | KEYSTATE | GET <image|music|text> <名字> <url> | MEDIA | RMMEDIA <类型> <文件名> | PLAY <文件名> | PAUSE | RESUME | STOP | NOWPLAYING | LOC <STATUS|MODE|SERVER|PAIR|ADD|POKE|MSG|SAS|SIM|SYNC> | BARO [CAL [floor]] | POKEFX [SET <json>|TEST [sender]] | VERSION | RELOAD | CAPS | HELP");
  } else {
    Serial.println("未知命令, 输入 HELP");
  }
}

/* ---------------- 串口 REPL (自主调试入口) ---------------- */
extern "C" void repl_poll(void) {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      s_line.trim();
      if (s_line.length() > 0) {
        repl_dispatch_line(s_line);
      }
      s_line = "";
    } else if ((unsigned char)c >= 0x20u && (unsigned char)c != 0x7Fu) {
      s_line += c;
    }
  }
}

/* ══════════════════════════════════════════════════════════════════════════
 * MIG(ML-0304)：给"主动性"用的一次对话请求（**必须在自己的任务里调用**）
 * ══════════════════════════════════════════════════════════════════════════ */
extern "C" int cpet_proactive_chat(const char* message, char* out_reason, size_t reason_cap) {
  if (!message || !message[0]) return 0;
  /* 主动性对话绝不写入陪伴聊天流 (record_chat=false)，防止系统提示词冒充用户气泡发出消息 */
  extern bool cpet_chat_turn_ex(const char* user_msg, char* out_say, size_t say_cap, bool record_chat);
  return cpet_chat_turn_ex(message, out_reason, reason_cap, false) ? 1 : 0;
}
