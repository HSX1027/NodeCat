/**
 * @file sandbox_vm.cpp
 * @brief v2 受限 DSL 沙盒 VM 实现 (纯逻辑, 可宿主机单元测试)。
 */
#include "sandbox_vm.h"
#include "capability_gate.h"
#include "meme_library.h"   /* MIG(ML-0292)：编译期解析情绪/标签名（名字表唯一一份） */
#include "hardware_hal.h"   /* MIG(ML-0292)：MEME_SHOW_STATUS_* 在这里（HAL 不依赖表情库，
                             * 所以常量定义在 HAL 侧，取值对应关系由 hal_bridge.cpp 的
                             * static_assert 钉住）。见 v0.8.63 的说明。 */
#include "app_invoke.h"     /* MIG(ML-0295)：T3→T2 的白名单判定（纯逻辑，不需 HAL） */
#include "mcp_tool_policy.h"
#include "utf8_safe.h"
#include <memory>
#include <new>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define CPET_EXT_BSS EXT_RAM_BSS_ATTR
#else
#define CPET_EXT_BSS
#endif

SandboxVM sandbox_vm;

static const char* PAGE_NAMES[] = {"home", "watch", "env", "album", "mp3", "face"};
static const char* FACE_NAMES[] = {"happy", "sad", "tired", "angry", "sleep", "idle"};
static const char* MP3_NAMES[] = {"stop", "play", "pause", "next", "prev"};
static const char* SENSOR_NAMES[] = {"temperature", "pressure", "humidity", "imu_shake",
                                     "battery", "steps", "gyro_x", "gyro_y", "gyro_z",
                                     "accel_x", "accel_y", "accel_z",
                                     /* 🔴 v0.10.45：这三个是**补上的**，缺它们是本轮
                                      * 真模型实测发现的缺陷。
                                      *
                                      * `SensorId` 枚举有 **15** 项
                                      * （TOUCH_X/TOUCH_Y/TOUCH_DOWN 是后来追加的），
                                      * 而这张名字表一直只有 **12** 项
                                      * ⇒ AI 写 `sensor(id:"touch_x")` 会被判"未知传感器"。
                                      *
                                      * 而 `ai_prompts.h` 的 DSL 提示词**明确**告诉 AI
                                      * 可以读 touch_x/touch_y/touch_down。
                                      * ⇒ **提示词承诺了一项编译器不认识的能力**：
                                      *    AI 照提示词写，必然被拒，而错误只说
                                      *    "未知传感器"，看不出是"我们的表少了一行"。
                                      *
                                      * 后果很具体：**"触屏当触摸板"在 DSL 层面
                                      * 根本不可能实现** —— 不是模型写不出来，
                                      * 是它拿不到触摸坐标。
                                      *
                                      * ⚠️ 顺序**必须**与 `SensorId` 的枚举值一致
                                      *    （表的下标就是 id）。这三个在枚举里是追加在
                                      *    末尾的 12/13/14，所以也只能加在末尾。 */
                                     "touch_x", "touch_y", "touch_down"};
static const char* INPUT_NAMES[] = {"key1", "key2", "key3", "key4", "touch"};

/* 🔴 编译期守卫：名字表的条目数**必须**等于 `SensorId` 的枚举项数。
 *
 * 为什么需要它（这是本轮真模型实测的直接产物）：
 *   `SensorId` 从 12 项追加到 15 项，而 `SENSOR_NAMES` 忘了跟着加，
 *   于是 AI 照提示词写 `sensor(id:"touch_x")` 被判"未知传感器"。
 *
 *   这个缺口**活了一整轮**，而且期间：
 *     · 编译通过（表短一点也不影响编译）；
 *     · 提示词里明明写着 touch_x（提示词是对的）；
 *     · 宿主测试也没拦（T15 只核对到 `SensorId` 的语义一致，
 *       没有对"表长度 == 枚举项数"这条做断言）；
 *     · 真机上表现为"AI 写的触摸程序一律失败"。
 *
 *   ⇒ 用**编译期**断言把两者钉在一起：以后谁加了枚举项而忘了加名字，
 *      **构建直接失败**，而不是等 AI 在用户面前失败。
 *     `TOUCH_DOWN` 是最后一个枚举项，所以 `+1` 就是总项数。 */
static_assert(sizeof(SENSOR_NAMES) / sizeof(SENSOR_NAMES[0]) ==
                  (size_t)SensorId::TOUCH_DOWN + 1,
              "SENSOR_NAMES 与 SensorId 枚举项数不一致：给新传感器补上名字，"
              "否则 AI 写它的名字会被判'未知传感器'");

static int find_idx(const char* const* table, int n, const char* s) {
  if (!s) return -1;
  for (int i = 0; i < n; i++)
    if (strcmp(table[i], s) == 0) return i;
  return -1;
}

const char* SandboxVM::op_name(uint8_t op) {
  switch (op) {
    case OP_HALT: return "halt"; case OP_NOP: return "nop";
    case OP_LOADC: return "loadc"; case OP_LOAD: return "load"; case OP_STORE: return "store";
    case OP_DUP: return "dup"; case OP_DROP: return "drop"; case OP_SWAP: return "swap";
    case OP_ADD: return "add"; case OP_SUB: return "sub"; case OP_MUL: return "mul";
    case OP_DIV: return "div"; case OP_MOD: return "mod"; case OP_NEG: return "neg";
    case OP_ADDC: return "addc"; case OP_MULC: return "mulc";
    case OP_EQ: return "eq"; case OP_NE: return "ne"; case OP_LT: return "lt";
    case OP_GT: return "gt"; case OP_LE: return "le"; case OP_GE: return "ge";
    case OP_AND: return "and"; case OP_OR: return "or"; case OP_NOT: return "not";
    case OP_JMP: return "jmp"; case OP_JZ: return "jz"; case OP_JNZ: return "jnz";
    case OP_CALL: return "call"; case OP_RET: return "ret";
    case OP_WAIT: return "wait"; case OP_TICKS: return "ticks"; case OP_RAND: return "rand";
    case OP_LED_SET: return "led_set"; case OP_LED_FLASH: return "led_flash";
    case OP_BEEP: return "beep"; case OP_TEXT: return "text"; case OP_PAGE: return "page";
    case OP_FACE: return "face"; case OP_A2DP_VOL: return "a2dp_vol"; case OP_MP3_CTRL: return "mp3_ctrl";
    case OP_SENSOR: return "sensor"; case OP_INPUT: return "input";
    case OP_MEM_WR: return "mem_wr"; case OP_MEM_RD: return "mem_rd";
    case OP_NOTIFY: return "notify"; case OP_HID_MOVE: return "hid_move";
    case OP_HID_CLICK: return "hid_click"; case OP_HID_KEY: return "hid_key";
    case OP_DOWNLOAD: return "download";   /* MIG(ML-0180) */
    case OP_VIBRATE: return "vibrate";     /* MIG(ML-0287) */
    /* MIG(ML-0288)：规则引擎有、DSL 一直没有的三个动词 —— 补齐表面差 */
    case OP_LED_PULSE: return "led_pulse";
    case OP_A2DP_MUTE: return "a2dp_mute";
    case OP_BACKLIGHT: return "backlight";
    case OP_SHOW_MEME: return "show_meme";   /* MIG(ML-0292) */
    case OP_APP_INVOKE: return "app_invoke";  /* MIG(ML-0295) */
    case OP_CV_TEXT: return "cv_text";
    case OP_CV_VAL: return "cv_val";
    case OP_CV_COLOR: return "cv_color";
    case OP_OUT: return "out";
  }
  return "?";
}

static bool pack_rgb(JsonArrayConst rgb, int32_t* out) {
  if (rgb.isNull() || rgb.size() < 3) return false;
  int r = rgb[0].as<int>(), g = rgb[1].as<int>(), b = rgb[2].as<int>();
  if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255) return false;
  *out = ((r & 0xFF) << 16) | ((g & 0xFF) << 8) | (b & 0xFF);
  return true;
}

/* ============================================================================
 * 编译: JSON -> 字节码 (两遍: 先收标签, 再发射)
 * ========================================================================== */
bool SandboxVM::compile(const char* json, size_t len, Program& out, char* err, size_t elen) { return compile_mode(json, len, out, MCP_AI_PERM_STANDARD, err, elen); }
bool SandboxVM::compile_mode(const char* json, size_t len, Program& out, uint8_t ai_perm_mode, char* err, size_t elen) {
  if (err && elen) err[0] = 0;
  memset(&out, 0, sizeof(out));

  JsonDocument doc;
  if (deserializeJson(doc, json, len)) {
    if (err && elen) { snprintf(err, elen, "JSON 解析失败"); utf8_trim_incomplete_tail(err); } return false;
  }

  /* MIG(ML-0303)：`version` 以前**完全没被读**。现在把它当成**上界**检查。
   *
   * 为什么是上界而不是"必须等于"：低版本 blob（或干脆没写 version 的老 blob）
   * **仍然必须能跑** —— 它们是已经落盘的 AI 产物，拒绝它们等于把用户的东西弄没。
   * 只有"比本固件新"才有真正的风险：已知 opcode 在新版本里**改了语义**时，
   * 旧固件会把新 blob **按旧语义跑完且不报错**。 */
  {
    const int ver = doc["version"].is<int>() ? doc["version"].as<int>() : 0;
    if (ver > CPET_DSL_VERSION) {
      if (err && elen) {
        snprintf(err, elen, "DSL 版本 %d 高于本固件支持的 %d（请升级固件）",
                 ver, (int)CPET_DSL_VERSION);
        utf8_trim_incomplete_tail(err);
      }
      return false;
    }
  }

  JsonArrayConst code = doc["code"].as<JsonArrayConst>();
  if (code.isNull() || code.size() == 0) {
    if (err && elen) { snprintf(err, elen, "code 缺失"); utf8_trim_incomplete_tail(err); } return false;
  }
  if (code.size() > MAX_CODE) {
    if (err && elen) { snprintf(err, elen, "code 超上限(%d)", MAX_CODE); utf8_trim_incomplete_tail(err); } return false;
  }

  const char* name = doc["name"] | "app";
  cpet_utf8_safe_copy(out.name, sizeof(out.name), name);
  const char* appid = doc["app_id"] | name;
  cpet_utf8_safe_copy(out.app_id, sizeof(out.app_id), appid);

  /* --- 符号表 (inputs 先占 regs 0..n-1) ---
   * ===== 生产版修复 MIG(ML-0095) =====
   * 原为栈上 `Sym syms[REGS]`(576B)。本函数**单任务串行调用**（cpet_main 任务），
   * 故改用函数级 static 驻留 BSS，把栈让给真正的调用链。
   * ⚠️ 若将来出现多任务并发编译，必须改为显式传入的上下文对象。 */
  struct Sym { char n[16]; int16_t r; };
  static Sym syms[REGS];
  int sym_count = 0;
  if (doc["inputs"].is<JsonObjectConst>()) {
    for (JsonPairConst kv : doc["inputs"].as<JsonObjectConst>()) {
      if (sym_count >= REGS) { if (err && elen) { snprintf(err, elen, "输入变量过多(%d/%d)", sym_count, REGS); utf8_trim_incomplete_tail(err); } return false; }
      cpet_utf8_safe_copy(syms[sym_count].n, sizeof(syms[sym_count].n), kv.key().c_str());
      syms[sym_count].n[sizeof(syms[sym_count].n) - 1] = 0;
      syms[sym_count].r = sym_count;
      cpet_utf8_safe_copy(out.var_names[sym_count], sizeof(out.var_names[0]), syms[sym_count].n);
      out.var_names[sym_count][sizeof(out.var_names[0]) - 1] = 0;
      out.input_defaults[sym_count] = kv.value().is<int>() ? kv.value().as<int>() : 0;
      sym_count++;
    }
  }
  out.input_count = (uint8_t)sym_count;
  auto find_sym = [&](const char* n) -> int16_t {
    for (int i = 0; i < sym_count; i++) if (strcmp(syms[i].n, n) == 0) return syms[i].r;
    return -1;
  };
  auto add_sym = [&](const char* n) -> int16_t {
    if (sym_count >= REGS) return -1;
    cpet_utf8_safe_copy(syms[sym_count].n, sizeof(syms[sym_count].n), n);
    syms[sym_count].n[sizeof(syms[sym_count].n) - 1] = 0;
    syms[sym_count].r = (int16_t)sym_count;
    strncpy(out.var_names[sym_count], syms[sym_count].n, sizeof(out.var_names[0]) - 1);
    out.var_names[sym_count][sizeof(out.var_names[0]) - 1] = 0;
    int16_t r = sym_count;
    sym_count++;
    return r;
  };

  /* --- 字符串表 (直接写入 out.strings，并去重复用槽位) --- */
  int str_count = 0;
  auto add_str = [&](const char* s) -> int16_t {
    char norm[STRING_LEN];
    cpet_utf8_safe_copy(norm, STRING_LEN, s ? s : "");
    norm[STRING_LEN - 1] = 0;
    for (int i = 0; i < str_count; ++i) {
      if (strcmp(out.strings[i], norm) == 0) return (int16_t)i;
    }
    if (str_count >= MAX_STRINGS) return -1;
    memcpy(out.strings[str_count], norm, STRING_LEN);
    return (int16_t)(str_count++);
  };
  if (doc["strings"].is<JsonArrayConst>()) {
    for (JsonVariantConst s : doc["strings"].as<JsonArrayConst>()) {
      if (add_str(s.as<const char*>()) < 0) {
        if (err && elen) { snprintf(err, elen, "strings超上限(%d/%d)", str_count, MAX_STRINGS); utf8_trim_incomplete_tail(err); }
        return false;
      }
    }
  }

  /* --- 第一遍: 收标签**名字** ---------------------------------------------
   * ===== 生产版修复 MIG(ML-0095) =====
   * 原为栈上 `Label labels[MAX_CODE]` = **18,432 B**！而任务栈仅 8,192 B
   * （main.c 的 cpet_main），app_main 更只有 3,584 B ⇒ 一编译就爆栈。
   * 实测 sizeof(Label)=18 ⇒ 单这一项就是任务栈的 2.25 倍。
   * 改为函数级 static（同一任务串行调用，无并发风险）。
   *
   * 🔴 v0.10.47 修：这一遍**只收名字，不收位置**。
   *
   * 原来这里用 `idx` 记位置，而 `idx` 是**每条 DSL 条目 +1**：
   *     if (op == "label") labels[..].idx = idx;  else idx++;
   * 但第二遍发射时，一条 DSL **可能发射多条字节码**
   * （`sensor` → LOADC+SENSOR，`led_flash` → 4 条，`hid_key` → 3 条 …）。
   * ⇒ 标签位置是**DSL 下标**，不是**字节码下标** ⇒ 只要标签前面出现过
   *   任何展开指令，**跳转就会落到错误的指令上**。
   *
   * 实测（真模型写的触控板程序，123 条 DSL）：`tick` 标签在前面用过 3 个
   * `sensor` 和 1 个 `hid_click` ⇒ 标签位置偏了 **4 条** ⇒ 所有指向 `tick`
   * 的跳转都落到 `le` 上。运行期会拿**空栈**做比较 ⇒ 栈下溢崩溃；
   * 而编译期的栈深检查会先一步把它拦下（报"第 112 条 le 栈深为 0"）——
   * 看起来像"模型的程序写错了"，其实是**编译器把标签算错了**。
   *
   * 现在：位置在**发射期**（第二遍）按 `out.code_len` 记录，
   * 前向引用的偏移在**第三遍之前的回填**里补 —— 与"展开几条"彻底解耦。 */
  struct Label { char n[16]; int16_t idx; };
  static CPET_EXT_BSS Label labels[MAX_CODE];
  int label_count = 0;
  for (JsonVariantConst v : code) {
    JsonObjectConst o = v.as<JsonObjectConst>();
    if (strcmp(o["op"] | "", "label") != 0) continue;
    const char* id = o["id"] | "";
    if (label_count >= MAX_CODE) { if (err && elen) { snprintf(err, elen, "标签过多"); utf8_trim_incomplete_tail(err); } return false; }
    memset(labels[label_count].n, 0, sizeof(labels[label_count].n));
    cpet_utf8_safe_copy(labels[label_count].n, sizeof(labels[label_count].n), id ? id : "");
    labels[label_count].idx = -1;          /* 位置待发射期填写 */
    label_count++;
  }
  auto find_label = [&](const char* n) -> int16_t {
    for (int i = 0; i < label_count; i++) if (strcmp(labels[i].n, n) == 0) return (int16_t)i;
    return -1;
  };

  /* --- 第二遍: 发射 --- */
  int dsl_idx = 0;
  auto set_op_err = [&](const char* opname, const char* fmt, ...) {
    if (!err || elen == 0) return;
    int n = snprintf(err, elen, "op#%d %s: ", dsl_idx, (opname && opname[0]) ? opname : "?");
    if (n < 0) { err[0] = 0; return; }
    if ((size_t)n < elen) {
      va_list ap;
      va_start(ap, fmt);
      vsnprintf(err + n, elen - (size_t)n, fmt, ap);
      va_end(ap);
    }
    err[elen - 1] = 0;
    utf8_trim_incomplete_tail(err);
  };
  auto emit = [&](Op op, int16_t a, int32_t b) -> bool {
    if (out.code_len >= MAX_CODE) { set_op_err(op_name(op), "code超上限(%d/%d)", (int)out.code_len, MAX_CODE); return false; }
    Insn& in = out.code[out.code_len++];
    in.op = op; in.flags = 0; in.a = a; in.b = b;
    return true;
  };
  auto emit_jump = [&](Op op, const char* target) -> bool {
    const char* opn = op_name(op);
    if (!target || !target[0]) {
      set_op_err(opn, "缺少target(须指向label的id;勿用label/name)");
      return false;
    }
    int16_t slot = find_label(target);
    if (slot < 0) { set_op_err(opn, "未知标签\"%s\"", target); return false; }
    return emit(op, 0, -(int32_t)(slot + 1));
  };
  auto gi = [&](JsonObjectConst o, const char* k, int d) {
    return o[k].is<int>() ? o[k].as<int>() : d;
  };
  auto require_int = [&](JsonObjectConst o, const char* k, const char* opname,
                         int32_t* out_v) -> bool {
    JsonVariantConst v = o[k];
    if (v.is<int>()) { *out_v = v.as<int>(); return true; }
    if (v.isNull()) set_op_err(opname, "缺必需整数参数%s(为空)", k);
    else            set_op_err(opname, "参数%s不是整数", k);
    return false;
  };

  /* 把"收到的 color 长什么样"渲染成一小段文字，供报错时使用。
   * 为什么值得写：真模型给的 `color` 可能根本不是数组（实测它把
   * `[r,g,b]` 当**栈上三次压栈**，于是这里收到空）。
   * 只说"color 非法"会让排障的人无从下手 —— 而**看见输入**是第一步。 */
  auto describe_color = [&](JsonVariantConst v, char* buf, size_t cap) {
    if (v.isNull())            snprintf(buf, cap, "缺失");
    else if (v.is<JsonArrayConst>()) {
      JsonArrayConst a = v.as<JsonArrayConst>();
      snprintf(buf, cap, "数组(长度 %u)", (unsigned)a.size());
    } else if (v.is<int>())    snprintf(buf, cap, "整数 %d", v.as<int>());
    else if (v.is<const char*>()) snprintf(buf, cap, "字符串");
    else                       snprintf(buf, cap, "其他类型");
  };

  /* 解析 `color` 数组成 0xRRGGBB。失败时把"收到的样子"写进 out_desc，
   * 由**调用方**决定怎么说 —— 因为三处（set / flash / pulse）的措辞必须不同：
   * `led_flash` 那处还要额外说明"这些是命名参数、不是栈上压值"。
   *
   * 🔴 原来这段在三个分支里各写一遍（`pack_rgb` + `describe_color`）。
   *    三份一模一样的解析代码，改一处忘两处的概率大于零 —— 而症状是
   *    "有的 led 指令能报出收到的颜色，有的只说 color 非法"。 */
  auto parse_color = [&](JsonObjectConst o, int32_t* out_c,
                         char* out_desc, size_t cap) -> bool {
    if (pack_rgb(o["color"].as<JsonArrayConst>(), out_c)) return true;
    describe_color(o["color"], out_desc, cap);
    return false;
  };

  /* 枚举参数: 接受名字(主)或数字索引(兼容) */
  auto eid = [&](JsonObjectConst o, const char* k, const char* const* names, int n) -> int {
    if (o[k].is<int>()) return o[k].as<int>();
    return find_idx(names, n, o[k] | "");
  };

  for (JsonVariantConst v : code) {
    struct DslIdxBump { int& i; ~DslIdxBump() { ++i; } } idx_bump{dsl_idx};
    JsonObjectConst o = v.as<JsonObjectConst>();
    const char* op = o["op"] | "";
    if (strcmp(op, "label") == 0) {
      const int16_t slot = find_label(o["id"] | "");
      if (slot >= 0) labels[slot].idx = (int16_t)out.code_len;
      continue;
    }
    auto require_var_key = [&](const char* opname) -> const char* {
      JsonVariantConst kv = o["k"];
      const char* ks = kv.as<const char*>();
      if (!kv.is<const char*>() || !ks || !ks[0]) {
        set_op_err(opname, "k须为非空变量名字符串(禁用整数如0)");
        return nullptr;
      }
      return ks;
    };

    if (strcmp(op, "loadc") == 0) {
      int32_t n;
      if (!require_int(o, "n", "loadc", &n)) return false;
      if (!emit(OP_LOADC, 0, n)) return false;
    }
    else if (strcmp(op, "load") == 0) {
      const char* k = require_var_key("load");
      if (!k) return false;
      int16_t r = find_sym(k); if (r < 0) r = add_sym(k);
      if (r < 0) { set_op_err("load", "变量超上限(%d/%d)", sym_count, REGS); return false; }
      if (!emit(OP_LOAD, r, 0)) return false;
    }
    else if (strcmp(op, "store") == 0) {
      const char* k = require_var_key("store");
      if (!k) return false;
      int16_t r = find_sym(k); if (r < 0) r = add_sym(k);
      if (r < 0) { set_op_err("store", "变量超上限(%d/%d)", sym_count, REGS); return false; }
      if (!emit(OP_STORE, r, 0)) return false;
    }
    else if (strcmp(op, "dup") == 0) { if (!emit(OP_DUP, 0, 0)) return false; }
    else if (strcmp(op, "drop") == 0) { if (!emit(OP_DROP, 0, 0)) return false; }
    else if (strcmp(op, "swap") == 0) { if (!emit(OP_SWAP, 0, 0)) return false; }
    else if (strcmp(op, "add") == 0) { if (!emit(OP_ADD, 0, 0)) return false; }
    else if (strcmp(op, "sub") == 0) { if (!emit(OP_SUB, 0, 0)) return false; }
    else if (strcmp(op, "mul") == 0) { if (!emit(OP_MUL, 0, 0)) return false; }
    else if (strcmp(op, "div") == 0) { if (!emit(OP_DIV, 0, 0)) return false; }
    else if (strcmp(op, "mod") == 0) { if (!emit(OP_MOD, 0, 0)) return false; }
    else if (strcmp(op, "neg") == 0) { if (!emit(OP_NEG, 0, 0)) return false; }
    else if (strcmp(op, "addc") == 0) {
      int32_t n;
      if (!require_int(o, "n", "addc", &n)) return false;
      if (!emit(OP_ADDC, 0, n)) return false;
    }
    else if (strcmp(op, "mulc") == 0) {
      int32_t n;
      if (!require_int(o, "n", "mulc", &n)) return false;
      if (!emit(OP_MULC, 0, n)) return false;
    }
    else if (strcmp(op, "eq") == 0) { if (!emit(OP_EQ, 0, 0)) return false; }
    else if (strcmp(op, "ne") == 0) { if (!emit(OP_NE, 0, 0)) return false; }
    else if (strcmp(op, "lt") == 0) { if (!emit(OP_LT, 0, 0)) return false; }
    else if (strcmp(op, "gt") == 0) { if (!emit(OP_GT, 0, 0)) return false; }
    else if (strcmp(op, "le") == 0) { if (!emit(OP_LE, 0, 0)) return false; }
    else if (strcmp(op, "ge") == 0) { if (!emit(OP_GE, 0, 0)) return false; }
    else if (strcmp(op, "and") == 0) { if (!emit(OP_AND, 0, 0)) return false; }
    else if (strcmp(op, "or") == 0) { if (!emit(OP_OR, 0, 0)) return false; }
    else if (strcmp(op, "not") == 0) { if (!emit(OP_NOT, 0, 0)) return false; }
    else if (strcmp(op, "jmp") == 0) { if (!emit_jump(OP_JMP, o["target"] | "")) return false; }
    else if (strcmp(op, "jz") == 0) { if (!emit_jump(OP_JZ, o["target"] | "")) return false; }
    else if (strcmp(op, "jnz") == 0) { if (!emit_jump(OP_JNZ, o["target"] | "")) return false; }
    else if (strcmp(op, "call") == 0) { if (!emit_jump(OP_CALL, o["target"] | "")) return false; }
    else if (strcmp(op, "ret") == 0) { if (!emit(OP_RET, 0, 0)) return false; }
    else if (strcmp(op, "halt") == 0) { if (!emit(OP_HALT, 0, 0)) return false; }
    else if (strcmp(op, "wait") == 0) { if (!emit(OP_WAIT, 0, gi(o, "ms", 0))) return false; }
    else if (strcmp(op, "ticks") == 0) { if (!emit(OP_TICKS, 0, 0)) return false; }
    else if (strcmp(op, "rand") == 0) { if (!emit(OP_RAND, 0, gi(o, "n", 2))) return false; }
    else if (strcmp(op, "out") == 0) { if (!emit(OP_OUT, 0, 0)) return false; }
    /* MIG(ML-0287)：震动。`ms` 走**立即数**（与 wait 同形），编译期就 clamp 到
     * `VIBRATE_MS_MAX`；执行期还会再夹一次 —— 两道都留着，
     * 因为**编译产物可能来自旧版本**（blob 是持久化的），不能只依赖编译期。 */
    else if (strcmp(op, "vibrate") == 0) {
      int32_t ms = gi(o, "ms", 0);
      if (ms < 0) ms = 0;
      if (ms > (int32_t)VIBRATE_MS_MAX) ms = (int32_t)VIBRATE_MS_MAX;
      if (!emit(OP_VIBRATE, 0, ms)) return false;
    }
    else if (strcmp(op, "led_set") == 0) {
      int32_t c; char d[48];
      if (!parse_color(o, &c, d, sizeof(d))) {
        set_op_err("led_set", "color须为[r,g,b](0..255),收到:%s", d);
        return false;
      }
      if (!emit(OP_LOADC, 0, c) || !emit(OP_LED_SET, 0, 0)) return false;
    }
    else if (strcmp(op, "led_flash") == 0) {
      int32_t c; char d[48];
      if (!parse_color(o, &c, d, sizeof(d))) {
        set_op_err("led_flash", "需{\"color\":[r,g,b],\"count\":n,\"period\":ms},非压栈;收到:%s", d);
        return false;
      }
      if (!emit(OP_LOADC, 0, c) || !emit(OP_LOADC, 0, gi(o, "count", 3)) ||
          !emit(OP_LOADC, 0, gi(o, "period", 150)) || !emit(OP_LED_FLASH, 0, 0)) return false;
    }
    else if (strcmp(op, "led_pulse") == 0) {
      int32_t c; char d[48];
      if (!parse_color(o, &c, d, sizeof(d))) {
        set_op_err("led_pulse", "color须为[r,g,b](0..255),收到:%s", d);
        return false;
      }
      int32_t ms = gi(o, "ms", 300);
      if (ms < 0) ms = 0;
      if (ms > 10000) ms = 10000;
      if (!emit(OP_LOADC, 0, c) || !emit(OP_LOADC, 0, ms) || !emit(OP_LED_PULSE, 0, 0)) return false;
    }
    /* MIG(ML-0288)：`a2dp_mute(on)` —— 立即数传 0/1，不必压栈 */
    else if (strcmp(op, "a2dp_mute") == 0) {
      const bool on = gi(o, "on", 1) != 0;
      if (!emit(OP_A2DP_MUTE, 0, on ? 1 : 0)) return false;
    }
    /* MIG(ML-0288)：`backlight(level 0~100)`，编译期 clamp */
    /* MIG(ML-0295)：`app_invoke` —— T3 调用 T2（受白名单约束）。
     *
     * JSON: {"op":"app_invoke","app":"music","action":"play"}
     *   app/action 都必填；两者都必须在 `app_invoke` 的白名单里。
     *
     * 🔴 **两个名字都在编译期解析**：不在白名单的组合直接**编译失败**，
     *    并把这个组合回给 AI。放到运行期就成了一次静默的"什么都没发生"。
     *    （与 `show_meme` 同一套做法 —— 名字写错的代价应当是"立刻看到"。） */
    else if (strcmp(op, "app_invoke") == 0) {
      const char* app = o["app"] | "";
      const char* action = o["action"] | "";
      mcp_policy_verdict_t mpv;
      if (!mcp_tool_check_app_invoke_mode(app, action, MCP_CALLER_AI, ai_perm_mode, nullptr, 0, &mpv)) {
        set_op_err("app_invoke", "%s.%s不被允许(%s)",
                   app[0] ? app : "?", action[0] ? action : "?",
                   mpv.reason[0] ? mpv.reason : "MCP policy denied");
        return false;
      }

      app_invoke_verdict_t v;
      if (!app_invoke_check(app, action, &v)) {
        set_op_err("app_invoke", "%s.%s不被允许(%s)",
                   app[0] ? app : "?", action[0] ? action : "?",
                   v.reason ? v.reason : "?");
        return false;
      }
      const int16_t sid_app = add_str(app);
      const int16_t sid_act = add_str(action);
      if (sid_app < 0 || sid_act < 0) {
        set_op_err("app_invoke", "字符串超上限(%d/%d)", str_count, MAX_STRINGS);
        return false;
      }
      /* 压栈顺序（先压的在栈底）：app, action —— 弹栈取反。 */
      if (!emit(OP_LOADC, 0, sid_app) || !emit(OP_LOADC, 0, sid_act)) return false;
      if (!emit(OP_APP_INVOKE, 0, 0)) return false;
    }
    else if (strcmp(op, "backlight") == 0) {
      int32_t lv = gi(o, "level", 100);
      if (lv < 0) lv = 0;
      if (lv > 100) lv = 100;
      if (!emit(OP_BACKLIGHT, 0, lv)) return false;
    }
    /* MIG(ML-0292)：`show_meme` —— AI 产物主动发一张图。
     *
     * JSON: {"op":"show_meme","mood":"bored","tag":"tease|funny","builtin_only":1}
     *   mood  必填，名字（见 meme_mood_name()）
     *   tag   可选，名字或 "a|b" 组合；省略/空串 = 不限标签
     *   builtin_only 可选，默认 0（没网时提示词会让 AI 写 1）
     *
     * 🔴 **两个名字都在编译期解析**，写错立刻编译失败并把名字回给 AI。
     *    放到运行期就变成一次静默的"没找到合适的图"，AI 无从修正。 */
    else if (strcmp(op, "show_meme") == 0) {
      const char* mood_name = o["mood"] | "";
      const int mood_idx = meme_mood_from_name(mood_name);
      if (mood_idx < 0) {
        set_op_err("show_meme", "未知情绪\"%s\"(excited/content/calm/curious/bored/tired/irritated/gloomy)", mood_name);
        return false;
      }
      const char* tag_name = o["tag"] | "";
      uint16_t tag_mask = 0;
      if (tag_name[0]) {
        tag_mask = meme_tag_from_name(tag_name);
        if (tag_mask == 0) {
          set_op_err("show_meme", "未知标签\"%s\"(funny/cute/cheer/comfort/tease/question/sleepy/angry/love/reply/self)", tag_name);
          return false;
        }
      }
      const int32_t builtin_only = gi(o, "builtin_only", 0) ? 1 : 0;
      const int16_t tag_id = add_str(tag_name);
      if (tag_id < 0) { set_op_err("show_meme", "字符串超上限(%d/%d)", str_count, MAX_STRINGS); return false; }
      if (!emit(OP_LOADC, 0, 0) ||                 /* mode = 0: 按情绪显示 */
          !emit(OP_LOADC, 0, mood_idx) ||
          !emit(OP_LOADC, 0, builtin_only) ||
          !emit(OP_LOADC, 0, (int32_t)tag_mask)) {
        return false;
      }
      if (!emit(OP_SHOW_MEME, tag_id, (int32_t)tag_mask)) return false;
    }
    else if (strcmp(op, "beep") == 0) {
      if (!emit(OP_LOADC, 0, gi(o, "freq", 880)) || !emit(OP_LOADC, 0, gi(o, "dur", 200)) ||
          !emit(OP_BEEP, 0, 0)) return false;
    }
    else if (strcmp(op, "text") == 0) {
      int16_t id;
      if (o["s"].is<const char*>()) id = add_str(o["s"].as<const char*>());
      else id = (int16_t)gi(o, "id", -1);
      if (id < 0 || id >= str_count) { set_op_err("text", "字符串非法或超上限(%d/%d)", str_count, MAX_STRINGS); return false; }
      if (!emit(OP_LOADC, 0, id) || !emit(OP_TEXT, 0, 0)) return false;
    }
    else if (strcmp(op, "page") == 0) {
      int p = eid(o, "id", PAGE_NAMES, 6);
      if (p < 0) {
        const char* got = o["id"] | "";
        set_op_err("page", "未知页面\"%s\";可用:home/watch/env/album/mp3/face", got[0] ? got : "(缺id)");
        return false;
      }
      if (!emit(OP_LOADC, 0, p) || !emit(OP_PAGE, 0, 0)) return false;
    }
    else if (strcmp(op, "face") == 0) {
      int f = eid(o, "id", FACE_NAMES, 6);
      if (f < 0) {
        const char* got = o["id"] | "";
        set_op_err("face", "未知情绪\"%s\";可用:happy/sad/tired/angry/sleep/idle(情绪灯+表情)", got[0] ? got : "(缺id)");
        return false;
      }
      if (!emit(OP_LOADC, 0, f) || !emit(OP_FACE, 0, 0)) return false;
    }
    else if (strcmp(op, "a2dp_vol") == 0) {
      if (!emit(OP_LOADC, 0, gi(o, "v", 50)) || !emit(OP_A2DP_VOL, 0, 0)) return false;
    }
    else if (strcmp(op, "mp3_ctrl") == 0) {
      int m = eid(o, "cmd", MP3_NAMES, 5);
      if (m < 0) { set_op_err("mp3_ctrl", "未知命令\"%s\"(stop/play/pause/next/prev)", o["cmd"] | "(缺cmd)"); return false; }
      if (!emit(OP_LOADC, 0, m) || !emit(OP_MP3_CTRL, 0, 0)) return false;
    }
    else if (strcmp(op, "sensor") == 0) {
      int s = eid(o, "id", SENSOR_NAMES, 15);
      if (s < 0) s = eid(o, "src", SENSOR_NAMES, 15);
      if (s < 0) {
        const char* got = (o["id"] | (const char*)nullptr);
        if (!got) got = (o["src"] | (const char*)nullptr);
        set_op_err("sensor", "未知或用错键(须id:,非src:),收到\"%s\";详见sensor清单", got ? got : "(缺失)");
        return false;
      }
      if (!emit(OP_LOADC, 0, s) || !emit(OP_SENSOR, 0, 0)) return false;
    }
    else if (strcmp(op, "input") == 0) {
      int s = eid(o, "src", INPUT_NAMES, 5);
      if (s < 0) { set_op_err("input", "未知输入\"%s\"(可用:key1/key2/key3/key4/touch)", o["src"] | "(缺src)"); return false; }
      if (!emit(OP_LOADC, 0, s) || !emit(OP_INPUT, 0, 0)) return false;
    }
    else if (strcmp(op, "mem_wr") == 0) {
      if (!emit(OP_LOADC, 0, gi(o, "key", 0)) || !emit(OP_LOADC, 0, gi(o, "value", 0)) ||
          !emit(OP_MEM_WR, 0, 0)) return false;
    }
    else if (strcmp(op, "mem_rd") == 0) {
      if (!emit(OP_LOADC, 0, gi(o, "key", 0)) || !emit(OP_MEM_RD, 0, 0)) return false;
    }
    else if (strcmp(op, "notify") == 0) {
      if (!emit(OP_LOADC, 0, gi(o, "event", 0)) || !emit(OP_NOTIFY, 0, 0)) return false;
    }
    /* ===== MIG(ML-0180)：媒体获取 =====
     * JSON: {"op":"download","s":"<url>","type":"image|music|text","name":"<可选>"}
     * 约定：URL 进 strings 表（用 LOADC 压索引），类型与文件名索引放立即数。
     * 安全：类型只认三个名字（映射到枚举），路径不来自 AI。 */
    else if (strcmp(op, "download") == 0) {
      const char* url = o["s"] | "";
      if (url[0] == '\0') { set_op_err("download", "缺少s(URL)"); return false; }
      int16_t uid = add_str(url);
      if (uid < 0) { set_op_err("download", "URL超字符串上限(%d/%d)", str_count, MAX_STRINGS); return false; }

      const char* tn = o["type"] | "music";
      int ty = 1;
      if (strcmp(tn, "image") == 0) ty = 0;
      else if (strcmp(tn, "music") == 0) ty = 1;
      else if (strcmp(tn, "text") == 0) ty = 2;
      else { set_op_err("download", "类型非法:%s(image/music/text)", tn); return false; }

      int16_t nid = -1;
      const char* nm = o["name"] | "";
      if (nm[0]) {
        nid = add_str(nm);
        if (nid < 0) { set_op_err("download", "name超字符串上限(%d/%d)", str_count, MAX_STRINGS); return false; }
      }
      int32_t imm = (int32_t)(ty & 0xFF) | ((int32_t)(nid & 0xFFFF) << 8);
      if (!emit(OP_LOADC, 0, uid) || !emit(OP_DOWNLOAD, 0, imm)) return false;
    }
    else if (strcmp(op, "cv_text") == 0) {
      int slot = o["id"].is<int>() ? o["id"].as<int>() : (o["slot"].is<int>() ? o["slot"].as<int>() : 0);
      if (slot < 0 || slot >= 4) { set_op_err("cv_text", "id须为0..3(收到%d)", slot); return false; }
      const char* txt = o["s"].is<const char*>() ? o["s"].as<const char*>()
                      : (o["text"].is<const char*>() ? o["text"].as<const char*>() : nullptr);
      if (!txt) { set_op_err("cv_text", "缺字符串参数s"); return false; }
      int16_t sid = add_str(txt);
      if (sid < 0) { set_op_err("cv_text", "字符串超上限(%d/%d)", str_count, MAX_STRINGS); return false; }
      if (!emit(OP_LOADC, 0, slot) || !emit(OP_LOADC, 0, sid) || !emit(OP_CV_TEXT, 0, 0)) return false;
    }
    else if (strcmp(op, "cv_val") == 0) {
      int slot = o["id"].is<int>() ? o["id"].as<int>() : (o["slot"].is<int>() ? o["slot"].as<int>() : 0);
      if (slot < 0 || slot >= 4) { set_op_err("cv_val", "id须为0..3(收到%d)", slot); return false; }
      const char* vk = !o["n"].isNull() ? "n" : (!o["v"].isNull() ? "v" : (!o["val"].isNull() ? "val" : nullptr));
      if (vk) {
        if (!o[vk].is<int>()) { set_op_err("cv_val", "参数%s须为整数", vk); return false; }
        if (!emit(OP_LOADC, 0, slot) || !emit(OP_LOADC, 0, o[vk].as<int>()) || !emit(OP_CV_VAL, 0, 0)) return false;
      } else {
        if (!emit(OP_LOADC, 0, slot) || !emit(OP_SWAP, 0, 0) || !emit(OP_CV_VAL, 0, 0)) return false;
      }
    }
    else if (strcmp(op, "cv_color") == 0) {
      int slot = o["id"].is<int>() ? o["id"].as<int>() : (o["slot"].is<int>() ? o["slot"].as<int>() : 0);
      if (slot < 0 || slot >= 4) { set_op_err("cv_color", "id须为0..3(收到%d)", slot); return false; }
      int32_t c; char d[48];
      if (!parse_color(o, &c, d, sizeof(d))) {
        set_op_err("cv_color", "color须[r,g,b](0..255),收到%s", d);
        return false;
      }
      if (!emit(OP_LOADC, 0, slot) || !emit(OP_LOADC, 0, c) || !emit(OP_CV_COLOR, 0, 0)) return false;
    }
    else if (strcmp(op, "hid_move") == 0) {   /* dx/dy 来自栈 */
      if (!emit(OP_HID_MOVE, 0, 0)) return false;
    }
    else if (strcmp(op, "hid_click") == 0) {
      if (!emit(OP_LOADC, 0, gi(o, "button", 0)) || !emit(OP_HID_CLICK, 0, 0)) return false;
    }
    else if (strcmp(op, "hid_key") == 0) {
      if (!emit(OP_LOADC, 0, gi(o, "keycode", 0)) || !emit(OP_LOADC, 0, gi(o, "press", 1)) ||
          !emit(OP_HID_KEY, 0, 0)) return false;
    }
    else if (strcmp(op, "nop") == 0) { if (!emit(OP_NOP, 0, 0)) return false; }
    else {
      set_op_err(op, "未知指令");
      return false;
    }
  }

  out.string_count = (uint16_t)str_count;
  /* out.strings 已就地填充 */

  /* ══════════════════════════════════════════════════════════════════════
   * 回填：把所有跳转的占位 `-(slot+1)` 换成真正的相对偏移
   * ══════════════════════════════════════════════════════════════════════
   * 🔴 v0.10.47 新增。这是"标签位置改成发射期记录"之后必须补的一步：
   *    前向引用（跳到一个**还没发射**的标签）在发射那一刻拿不到位置，
   *    只能先留占位符，等整段字节码发完再统一改写。
   *
   * 为什么值得这么做：原来的做法是"发射时按 DSL 下标算偏移"，
   * 而展开成多条字节码的指令会让这个下标失真 —— **跳转落到错误的指令上**。
   * 那种错在编译期只会表现为"某处栈深不对"，看起来像模型写错了程序。
   * 解耦之后，偏移只取决于**真实的字节码位置**，与展开几条无关。 */
  for (int i = 0; i < out.code_len; ++i) {
    const Op o = (Op)out.code[i].op;
    if (o != OP_JMP && o != OP_JZ && o != OP_JNZ && o != OP_CALL) continue;
    const int32_t slot = -(out.code[i].b) - 1;
    if (slot < 0 || slot >= label_count) {
      if (err && elen) { snprintf(err, elen, "跳转偏移占位损坏（第 %d 条）", i); utf8_trim_incomplete_tail(err); }
      return false;
    }
    if (labels[slot].idx < 0) {
      /* 名字收过、但发射期从没遇到 ⇒ 数据不一致（正常不会发生）。 */
      if (err && elen) { snprintf(err, elen, "标签 %s 没有落点", labels[slot].n); utf8_trim_incomplete_tail(err); }
      return false;
    }
    out.code[i].b = (int32_t)labels[slot].idx - (int32_t)i;   /* 与运行期 `pc += b` 一致 */
  }

  /* ══════════════════════════════════════════════════════════════════════
   * 第三遍：**栈深处检查**（v0.10.45，真模型实测逼出来的）
   * ══════════════════════════════════════════════════════════════════════
   * 🔴 为什么需要它 —— 这是本轮最重要的一次教训。
   *
   * 真模型为"触控板当鼠标"写的程序**逻辑完全正确**（读坐标、存上一帧、
   * 算差值、`hid_move`、循环），但它忘了在循环**之前**初始化"上一帧"。
   * 于是第一圈就 `load k:2` / `load k:3` 读到了空槽，
   * 算完差值栈被取空 ⇒ 下一条 `store` **栈下溢** ⇒ 运行期 fault
   * ⇒ 装载层按"崩溃"回滚并拉黑这个程序。
   *
   * 而在本轮**之前**，这件事的可见性是这样的：
   *   · 编译**通过**（编译器只翻译，不看栈）；
   *   · AI 收到"编译成功"，以为交付了；
   *   · 用户拿到的程序**一装就崩**，而且崩了会被拉黑。
   * ⇒ 一个"栈深算错"的错误，表现得像"程序质量差"，而不是"编译期能报的错"。
   *
   * 本遍做一个**保守**的栈深传播：
   *   · 从入口深度 0 出发，按顺序推每一条指令的净栈效果；
   *   · 跳转**不改变**顺序流（跳过的路径由目标处的会合处理）；
   *   · 只有**确定**深度（不是"未知"）时才判下溢；
   *   · 一旦某个会合点出现两个不同深度 ⇒ 标成"未知"，**不再报错** ——
   *     "不知道"不许报成"错"，否则会拦住本来能跑的程序。
   * 这样它只会拒绝**一定**会崩的程序，代价是不会拒绝"可能崩"的。
   */
  {
    /* 每条指令入口的栈深；-1 = 未知（不检查）。 */
    static int16_t depth[MAX_CODE];
    for (int i = 0; i < out.code_len; ++i) depth[i] = -2;   /* -2 = 还没到过 */
    depth[0] = 0;

    /* 🔴 这张表算的是**每条已发射指令的净栈效果**（push − pop），不是"它 pop 几个"。
     *
     * 我第一版把 `led_set` / `text` / `sensor` 这些写成了 `-1` —— **全错**。
     * 原因在于 DSL 层与字节码层不是一张脸：
     *   · DSL 的 `sensor(id:x)` 会发射 **两条**：`LOADC id`（+1）+ `SENSOR`（净 0）；
     *   · DSL 的 `led_set(color)` 发射 `LOADC rgb`（+1）+ `LED_SET`（净 0）。
     * ⇒ 在**字节码**这一层，这些操作的净效果是 **0**，只有 `store/drop`
     *   和二元算术才是真的从栈上取走东西。
     *
     * 这个错误很隐蔽：写成 -1 会让校验器把**任何**一次 `sensor` 之后都当成
     * 栈少了 1，于是正常程序在第 2~3 条指令就被判下溢（实测：BT 范例变红）。
     *
     * ⇒ 表必须按**字节码**语义写，不能按 DSL 的直觉写。
     *
     * 🔴 v0.10.47 大修：这张表原来是**照直觉手写**的，与 `step()` 的真实行为
     *    有 **17 处**不一致（把 `step()` 里的 `vm_pop_`/`vm_push_`/`s.sp--`
     *    逐条数出来对照才发现）。最要命的三处：
     *
     *      · 二元算术/比较写成 `pops=1` —— 注释却写"弹 2 推 1"。
     *        净效果碰巧都是 −1，所以**光看深度看不出来**，但"至少需要几个值"
     *        少算一个 ⇒ 真下溢会漏报。
     *      · `hid_move`/`hid_click`/`hid_key` 写成 `0/0`，实际是 `2/0`、`1/0`、`2/0`
     *        ⇒ 校验器的栈深**越算越高**，同样漏报。
     *      · `sensor`/`input`/`mem_rd`/`download` 写成 `0/0`，实际是 `1/1`。
     *
     * ⚠️ `pops` **不是净效果**，而是"这条指令至少要几个值"；`pushes` 是"推几个"。
     *    两者必须**各自**正确 —— 只保住 `pushes - pops` 是不够的。
     *
     * ⚠️ 这张表是 `step()` 的副本，天然会漂。改任何 opcode 的弹压行为时
     *    必须同步这里（T20 有针对 hid_move / sensor / 二元算术的行为用例兜底）。 */
    auto effect = [](Op o, int* pops, int* pushes) {
      switch (o) {
        /* 净 0：不碰栈 */
        case OP_HALT: case OP_NOP: case OP_JMP: case OP_RET:
        case OP_WAIT: case OP_VIBRATE: case OP_A2DP_MUTE:
        case OP_BACKLIGHT: case OP_OUT: case OP_CALL:
          *pops = 0; *pushes = 0; return;
        /* 净 0：弹 1 推 1 */
        case OP_NEG: case OP_NOT: case OP_ADDC: case OP_MULC:
        case OP_SENSOR: case OP_INPUT: case OP_DOWNLOAD: case OP_MEM_RD:
          *pops = 1; *pushes = 1; return;
        /* 净 0：需要栈上 2 个值，换位 */
        case OP_SWAP:
          *pops = 2; *pushes = 2; return;
        /* 净 +1 */
        case OP_LOADC: case OP_LOAD: case OP_TICKS: case OP_RAND:
          *pops = 0; *pushes = 1; return;
        /* 净 +1：需要栈上 1 个值，复制一份 */
        case OP_DUP:
          *pops = 1; *pushes = 2; return;
        /* 净 -1：弹 1 不推 */
        case OP_STORE: case OP_DROP: case OP_JZ: case OP_JNZ:
        case OP_LED_SET: case OP_TEXT: case OP_PAGE: case OP_FACE:
        case OP_A2DP_VOL: case OP_MP3_CTRL: case OP_NOTIFY: case OP_HID_CLICK:
          *pops = 1; *pushes = 0; return;
        /* 净 -1：二元 —— **弹 2 推 1**（原来写成弹 1，是漏报的根源） */
        case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD:
        case OP_EQ: case OP_NE: case OP_LT: case OP_GT: case OP_LE: case OP_GE:
        case OP_AND: case OP_OR:
          *pops = 2; *pushes = 1; return;
        /* 净 -2 */
        case OP_HID_MOVE: case OP_HID_KEY: case OP_LED_PULSE:
        case OP_BEEP: case OP_MEM_WR:
        case OP_CV_TEXT: case OP_CV_VAL: case OP_CV_COLOR:
          *pops = 2; *pushes = 0; return;
        /* 净 -3 */
        case OP_LED_FLASH:
          *pops = 3; *pushes = 0; return;
        /* 净 -3：弹 4 推 1 */
        case OP_SHOW_MEME:
          *pops = 4; *pushes = 1; return;
        /* 净 -1：弹 2 推 1 */
        case OP_APP_INVOKE:
          *pops = 2; *pushes = 1; return;
        default: *pops = 0; *pushes = 0; return;
      }
    };

    /* 🔴 必须是**工作表式**传播，不能是"从 0 到结尾扫一遍"。
     *
     * 我第一版就是单遍顺序扫描，而它**算不出循环体里的栈深**：
     * `jmp` 回跳到位置 0 时，位置 0..11 早就扫过了，
     * 登记进 `depth[]` 的新深度**不会被重新处理** ⇒ 循环体第二条指令
     * 看到的仍是入口时的旧深度 ⇒ 误报栈下溢。
     * （实测：`gyro_mouse` 这个**正确**的范例被判成编不过。）
     *
     * 工作表式传播：只要某条指令的深度**被更新**，就把它重新入队处理。
     * 每格最多被"首次定值"+"改判为未知"两次，所以一定会停。 */
    /* 🔴 v0.10.52 整理：循环栈报错**只在这一处生成**。
     *
     * 两条跳转（`jmp` 与 `jz/jnz`）都可能构成回跳，原来各写了一份**逐字相同**
     * 的 `snprintf`。那正是本项目反复记的"同类修复只改了一处"的形状：
     * 下次改文案时改了 A 忘了 B，就会让"同样的错有两条不同的说法"。
     * ⇒ 抽成一个 lambda，只此一份。
     *
     * ⚠️ 文案**必须能装进 160 字节**（`build_payload::Result::error` 的容量）。
     *    这个坑在本会话里犯了三次（传感器清单、程序太长、这条），
     *    所以 T20 里有一条 `strlen(err) < 160` 的断言守着。 */
    auto set_loop_depth_err = [&](int entry, int back) {
      if (err && elen) {
        snprintf(err, elen,
                 "循环体净栈效果不是 0（进入 %d，回到 %d）：每圈多/少压值；"
                 "检查 load 后是否有 store/drop", entry, back);
        utf8_trim_incomplete_tail(err);
      }
    };

    std::unique_ptr<int[]> work(new (std::nothrow) int[MAX_CODE]);
    if (!work) {
      if (err && elen) { snprintf(err, elen, "编译器工作缓冲分配失败"); utf8_trim_incomplete_tail(err); }
      return false;
    }
    int wn = 0;
    work[wn++] = 0;
    int guard = 0;
    while (wn > 0 && guard++ < MAX_CODE * 4) {
      const int i = work[--wn];
      const int16_t d0 = depth[i];
      if (d0 == -2 || d0 < 0) continue;      /* 没到过 / 未知：跳过 */
      const Insn& in = out.code[i];
      int pops = 0, pushes = 0;
      effect((Op)in.op, &pops, &pushes);
      if (d0 - pops < 0) {
        if (err && elen) {
          snprintf(err, elen,
                   "op#%d %s: 需栈至少%d个值,当前深度%d(缺loadc/初始化)",
                   i, op_name((Op)in.op), pops, (int)d0);
          utf8_trim_incomplete_tail(err);
        }
        return false;
      }
      const int16_t d1 = (int16_t)(d0 - pops + pushes);
      /* 跳转目标：把"跳过去之后"的深度登记到目标处。
       *
       * 🔴 偏移语义**必须与运行时一致**：运行期是 `s.pc += in.b`
       *    （见 step() 的 OP_JMP/OP_JZ），即目标是 **i + b**，
       *    而发射时算的是 `off = target - code_len`（code_len 就是本条下标）。
       *
       *    我第一版写成了 `i + 1 + in.b` —— **多算了一条**。
       *    后果很隐蔽：循环回跳会落到"目标的下一条"上，于是校验器在
       *    `mulc` 处看到栈深 0 而误报栈下溢，把一个**正确的**范例判成编不过。
       *    ⇒ 校验器和运行时的偏移语义必须**逐字一致**，否则守的是一个不存在的世界。
       *
       *    条件跳转有两条出路：跳（i+b）与不跳（i+1），两条都要登记。 */
      if (in.op == OP_JMP || in.op == OP_CALL) {
        const int tgt = i + in.b;
        if (tgt >= 0 && tgt < out.code_len) {
          if (depth[tgt] == -2)                    { depth[tgt] = d1; work[wn++] = tgt; }
          else if (depth[tgt] != d1 && depth[tgt] >= 0) {
            /* 🔴 v0.10.52：**回跳时栈深变了 = 循环体净栈效果不为 0**。
             *
             * 原来这里只把深度标成 -1（"未知"）然后**不再检查** ——
             * 于是一个"每圈多压一个值"的循环**编译通过、跑几百圈才栈溢出**。
             * 实测（番茄钟需求）：模型写的循环就是这个形状，而报错是运行期
             * `stack_overflow` —— 看起来像"模型不会写循环"，
             * 其实是**编译器放过了一个必然崩的程序**。
             *
             * 这类错误最阴的地方：它**跑得越久越像对的**（前几十圈完全正常），
             * 只有真机跑一会儿才崩，那时离"哪里写错了"已经很远。 */
            if (tgt <= i) {
              set_loop_depth_err((int)depth[tgt], (int)d1);
              return false;
            }
            depth[tgt] = -1;
          }
        }
      } else if (in.op == OP_JZ || in.op == OP_JNZ) {
        const int tgt = i + in.b;
        if (tgt >= 0 && tgt < out.code_len) {
          if (depth[tgt] == -2)                    { depth[tgt] = d1; work[wn++] = tgt; }
          else if (depth[tgt] != d1 && depth[tgt] >= 0) {
            if (tgt <= i) {          /* 条件回跳也是循环，同样判 */
              set_loop_depth_err((int)depth[tgt], (int)d1);
              return false;
            }
            depth[tgt] = -1;
          }
        }
        if (i + 1 < out.code_len) {
          if (depth[i + 1] == -2)                  { depth[i + 1] = d1; work[wn++] = i + 1; }
          else if (depth[i + 1] != d1 && depth[i + 1] >= 0) { depth[i + 1] = -1; }
        }
        continue;   /* 两条出路都已登记，不再走下面的"顺序流" */
      }
      if (in.op == OP_HALT || in.op == OP_RET || in.op == OP_JMP) continue;  /* 顺序流到此为止 */
      const int next = i + 1;
      if (next < out.code_len) {
        if (depth[next] == -2)                     { depth[next] = d1; work[wn++] = next; }
        else if (depth[next] != d1 && depth[next] >= 0) { depth[next] = -1; }
      }
    }
  }

  return true;
}

/* ============================================================================
 * 执行 —— MIG(ML-0263)：**单指令步进机**
 *
 * 历史：这里原本是一个"一次性跑到结束"的 while 循环，栈/寄存器/调用栈/私有 KV
 * 全是**局部变量**。那带来两条实测缺口：
 *   · 一次运行期间主循环全停（程序越长，用户越像死机）；
 *   · `OP_WAIT` 只是 `pc++`（不消耗时间），于是"wait 15; jmp 循环"这种写法
 *     会瞬间烧完指令预算 ⇒ 被判 FAULT_BUDGET ⇒ 装载层当崩溃回滚 + 拉黑。
 *
 * 现在把执行状态显式放进 `Resume`，指令语义**一条都没改**，但调用方可以
 * 只跑 N 条就交还控制权（run_slice），而 WAIT 有了真实语义（累计 elapsed_ms，
 * 且**不占指令预算**）。`run()` 仍是"跑到结束"，所以既有调用方行为不变。
 * ========================================================================== */

bool SandboxVM::vm_push_(Resume& s, int32_t v) {
  if (s.sp >= STACK_SIZE) { s.fault = FAULT_STACK_O; return false; }
  s.stack[s.sp++] = v;
  return true;
}

bool SandboxVM::vm_pop_(Resume& s, int32_t* v) {
  if (s.sp <= 0) { s.fault = FAULT_STACK_U; return false; }
  *v = s.stack[--s.sp];
  return true;
}

const char* SandboxVM::status_name(uint8_t st) {
  switch (st) {
    case STEP_OK:    return "ok";
    case STEP_WAIT:  return "wait";
    case STEP_DONE:  return "done";
    case STEP_FAULT: return "fault";
    default:         return "?";
  }
}

const char* SandboxVM::fault_name(uint8_t f) {
  switch (f) {
    case FAULT_OK:      return "none";
    case FAULT_STACK_U: return "stack_underflow";
    case FAULT_STACK_O: return "stack_overflow";
    case FAULT_DIV0:    return "div0";
    case FAULT_BAD_OP:  return "bad_opcode";
    case FAULT_CALL:    return "call_depth";
    case FAULT_BUDGET:  return "budget";
    case FAULT_JUMP:    return "jump_out_of_range";
    case FAULT_BAD_REG: return "bad_register";
    case FAULT_MEM:     return "mem_index";
    case FAULT_MEM_UNINIT: return "mem_uninitialized";   /* v0.10.45 */
    case FAULT_BAD_STR: return "bad_string";
    case FAULT_RESOURCE_BUSY: return "resource_busy";
    /* MIG(ML-0292)：两个"设备现在给不了"的 fault，与 resource_busy 同族 */
    case FAULT_NO_PROVIDER:   return "no_provider";
    case FAULT_NO_MATCH:      return "no_match";   /* MIG(ML-0290) */
    case FAULT_NOT_AUTHORIZED: return "not_authorized";   /* MIG(ML-0295) */
    default:            return "?";
  }
}

/* 运行期字符串变量插值：{var} 与 {var:02}，未命中则保留字面量，安全截断 */
static const char* format_vm_string(const SandboxVM::Program& prog,
                                    const SandboxVM::Resume& s,
                                    const char* tmpl,
                                    char* out, size_t out_cap) {
  if (!tmpl) return "";
  if (!out || out_cap == 0) return tmpl;
  if (strchr(tmpl, '{') == nullptr) return tmpl;
  size_t w = 0;
  const size_t max_w = out_cap - 1;
  for (size_t i = 0; tmpl[i] && w < max_w; ) {
    if (tmpl[i] == '{') {
      size_t j = i + 1;
      while (tmpl[j] && tmpl[j] != '}' && tmpl[j] != '{' && (j - i) < 24) ++j;
      if (tmpl[j] == '}') {
        char key[16] = {0};
        char fmt[8] = {0};
        size_t colon = j;
        for (size_t k = i + 1; k < j; ++k) {
          if (tmpl[k] == ':') { colon = k; break; }
        }
        size_t klen = colon - (i + 1);
        size_t flen = (colon < j) ? (j - colon - 1) : 0;
        if (klen > 0 && klen < sizeof(key) && flen < sizeof(fmt)) {
          memcpy(key, tmpl + i + 1, klen); key[klen] = 0;
          if (flen > 0) { memcpy(fmt, tmpl + colon + 1, flen); fmt[flen] = 0; }
          int reg = -1;
          for (int r = 0; r < SandboxVM::REGS; ++r) {
            if (prog.var_names[r][0] && strcmp(prog.var_names[r], key) == 0) {
              reg = r; break;
            }
          }
          if (reg >= 0 && (flen == 0 || strcmp(fmt, "02") == 0)) {
            char num[20];
            int n = snprintf(num, sizeof(num),
                             (flen > 0) ? "%02d" : "%d",
                             (int)s.regs[reg]);
            if (n > 0) {
              size_t copy_n = (size_t)n;
              if (copy_n > max_w - w) copy_n = max_w - w;
              memcpy(out + w, num, copy_n);
              w += copy_n;
            }
            i = j + 1;
            continue;
          }
        }
      }
    }
    unsigned char c = (unsigned char)tmpl[i];
    size_t clen = 1;
    if ((c & 0xE0) == 0xC0) clen = 2;
    else if ((c & 0xF0) == 0xE0) clen = 3;
    else if ((c & 0xF8) == 0xF0) clen = 4;
    for (size_t b = 1; b < clen; ++b) {
      if (!tmpl[i + b]) { clen = b; break; }
    }
    if (w + clen > max_w) break;
    memcpy(out + w, tmpl + i, clen);
    w += clen;
    i += clen;
  }
  out[w] = 0;
  utf8_trim_incomplete_tail(out);
  return out;
}

SandboxVM::StepStatus SandboxVM::step(Resume& s, const RunCtl& ctl) {
  const Program& prog = *ctl.prog;
  HardwareHal& hal = *ctl.hal;

  /* 首次进入：装载 inputs 与随机种子。放在这里而不是构造函数，
   * 是为了让 Resume 可以是一个普通的 static/成员变量（无需初始化顺序保证）。 */
  if (!s.started) {
    s.started = true;
    s.rng = ctl.clock ? ctl.clock() : 0x12345678u;
    const int32_t* in = ctl.inputs ? ctl.inputs : prog.input_defaults;
    uint8_t n = ctl.inputs ? ctl.input_count : prog.input_count;
    for (uint8_t i = 0; i < n && i < REGS; i++) s.regs[i] = in[i];
  }

  if (s.ended) return STEP_DONE;

  /* 自然结束：pc 越界且从未 out/halt ⇒ 取栈顶为结果。
   * 这一段必须在**每条指令之前**判定，否则切片模式下"最后一条指令执行完"
   * 与"程序结束"之间会差一次调用，调用方就可能永远等不到 DONE。 */
  if (s.pc < 0 || s.pc >= (int32_t)prog.code_len) {
    s.ended = true;
    s.result = (s.sp > 0) ? s.stack[s.sp - 1] : 0;
    return STEP_DONE;
  }

  /* MIG(ML-0265)：总预算只在**有限模式**下判故障。
   * 长驻程序（unlimited）把停止执行的责任交给切片调度方 —— 否则一个
   * `wait` 后重复的正常长驻程序会因总预算耗尽被判 FAULT_BUDGET，
   * 进而被装载层当崩溃回滚并拉黑。 */
  if (!s.unlimited && s.budget == 0) { s.fault = FAULT_BUDGET; return STEP_FAULT; }

  const Insn& in = prog.code[s.pc];
  int32_t x = 0, y = 0, z = 0;
  bool faulted = false;
  bool is_wait = false;

  /* 单条指令派发。`faulted` 取代了原来的 `goto fault`：
   * 步进机不能靠跳转离开函数，否则状态无法保存。 */
  switch (in.op) {
    case OP_NOP: s.pc++; break;
    case OP_LOADC: if (!vm_push_(s, in.b)) faulted = true; else s.pc++; break;
    case OP_LOAD:
      if (in.a < 0 || in.a >= REGS) { s.fault = FAULT_BAD_REG; faulted = true; }
      else { if (!vm_push_(s, s.regs[in.a])) faulted = true; else s.pc++; }
      break;
    case OP_STORE:
      if (in.a < 0 || in.a >= REGS) { s.fault = FAULT_BAD_REG; faulted = true; }
      else { if (!vm_pop_(s, &x)) faulted = true; else { s.regs[in.a] = x; s.pc++; } }
      break;
    case OP_DUP:
      if (s.sp <= 0) { s.fault = FAULT_STACK_U; faulted = true; }
      else { if (!vm_push_(s, s.stack[s.sp - 1])) faulted = true; else s.pc++; }
      break;
    case OP_DROP:
      if (s.sp <= 0) { s.fault = FAULT_STACK_U; faulted = true; } else { s.sp--; s.pc++; }
      break;
    case OP_SWAP:
      if (s.sp < 2) { s.fault = FAULT_STACK_U; faulted = true; }
      else { x = s.stack[s.sp-1]; s.stack[s.sp-1] = s.stack[s.sp-2]; s.stack[s.sp-2] = x; s.pc++; }
      break;
    case OP_ADD: if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,x+y)) faulted=true; else s.pc++; } break;
    case OP_SUB: if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,x-y)) faulted=true; else s.pc++; } break;
    case OP_MUL: if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,x*y)) faulted=true; else s.pc++; } break;
    case OP_DIV:
      if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) { faulted = true; }
      else if (y == 0) { s.fault = FAULT_DIV0; faulted = true; }
      else { if (!vm_push_(s, x/y)) faulted = true; else s.pc++; }
      break;
    case OP_MOD:
      if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) { faulted = true; }
      else if (y == 0) { s.fault = FAULT_DIV0; faulted = true; }
      else { if (!vm_push_(s, x%y)) faulted = true; else s.pc++; }
      break;
    case OP_NEG: if (!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,-x)) faulted=true; else s.pc++; } break;
    case OP_ADDC: if (!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,x+in.b)) faulted=true; else s.pc++; } break;
    case OP_MULC: if (!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,x*in.b)) faulted=true; else s.pc++; } break;
    case OP_EQ: if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,x==y?1:0)) faulted=true; else s.pc++; } break;
    case OP_NE: if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,x!=y?1:0)) faulted=true; else s.pc++; } break;
    case OP_LT: if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,x<y?1:0)) faulted=true; else s.pc++; } break;
    case OP_GT: if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,x>y?1:0)) faulted=true; else s.pc++; } break;
    case OP_LE: if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,x<=y?1:0)) faulted=true; else s.pc++; } break;
    case OP_GE: if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,x>=y?1:0)) faulted=true; else s.pc++; } break;
    case OP_AND: if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,(x&&y)?1:0)) faulted=true; else s.pc++; } break;
    case OP_OR: if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,(x||y)?1:0)) faulted=true; else s.pc++; } break;
    case OP_NOT: if (!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,x?0:1)) faulted=true; else s.pc++; } break;
    case OP_JMP: s.pc += in.b; break;
    case OP_JZ: if (!vm_pop_(s,&x)) faulted=true; else { s.pc += (x==0) ? in.b : 1; } break;
    case OP_JNZ: if (!vm_pop_(s,&x)) faulted=true; else { s.pc += (x!=0) ? in.b : 1; } break;
    case OP_CALL:
      if (s.cp >= CALL_DEPTH) { s.fault = FAULT_CALL; faulted = true; }
      else { s.call_stack[s.cp++] = (uint16_t)(s.pc + 1); s.pc += in.b; }
      break;
    case OP_RET:
      if (s.cp <= 0) { s.fault = FAULT_CALL; faulted = true; }
      else { s.pc = s.call_stack[--s.cp]; }
      break;
    /* ===== MIG(ML-0263)：WAIT 的真实语义 =====
     * 原为 `pc++;`（既不消耗时间、也不消耗预算，形同虚设；全树也没有"固件层
     * 计时"那一层）。现在：
     *   · 时长累加进 `elapsed_ms` ⇒ "等一会儿再做一次"成为**可观测语义**；
     *   · **照常计入指令预算**（它就是一条被执行的指令）。
     *     ⚠️ 这一点是被测试 ③ 逼出来的：若 WAIT 不耗预算，`wait; jmp` 就
     *     既不结束、又不耗预算 ⇒ 连 `run_slice` 的循环都退不出来，比原来的
     *     行为更糟。计入预算后，"有界但带等待"能跑完，"无界"仍被拦下。
     * ⚠️ 它**不阻塞**。真正的让出由调度方按 run_slice 的切片长度表达 ——
     *    在只有一个调用栈的固件里"边等边让出"不能靠 VM 睡眠。 */
    case OP_WAIT:
      s.elapsed_ms += (in.b > 0) ? (uint32_t)in.b : 0;
      s.pc++;
      is_wait = true;
      break;
    case OP_TICKS: if(!vm_push_(s,(int32_t)(ctl.clock ? ctl.clock() : 0))) faulted=true; else s.pc++; break;
    case OP_RAND:
      s.rng = s.rng * 1664525u + 1013904223u;
      z = (int32_t)(s.rng & 0x7FFFFFFF);
      if (in.b > 1) z = z % in.b;
      else z = 0;
      if (!vm_push_(s, z)) faulted = true; else s.pc++;
      break;
    case OP_LED_SET: if(!vm_pop_(s,&x)) faulted=true; else { hal.led_set((uint32_t)x); s.pc++; } break;
    case OP_LED_FLASH: if(!vm_pop_(s,&z)||!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { hal.led_flash((uint32_t)x,(uint16_t)y,(uint16_t)z); s.pc++; } break;
    case OP_BEEP: if(!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { hal.beep((uint16_t)x,(uint16_t)y); s.pc++; } break;
    case OP_TEXT:
      if (!vm_pop_(s,&x)) { faulted = true; }
      else if (x < 0 || x >= prog.string_count) { s.fault = FAULT_BAD_STR; faulted = true; }
      else {
        char fbuf[128];
        hal.ui_text(format_vm_string(prog, s, prog.strings[x], fbuf, sizeof(fbuf)));
        s.pc++;
      }
      break;
    case OP_CV_TEXT:
      if (!vm_pop_(s,&y) || !vm_pop_(s,&x)) { faulted = true; }
      else if (y < 0 || y >= prog.string_count) { s.fault = FAULT_BAD_STR; faulted = true; }
      else {
        int32_t slot = (x < 0) ? 0 : (x > 3 ? 3 : x);
        char fbuf[128];
        hal.cv_text((uint8_t)slot, format_vm_string(prog, s, prog.strings[y], fbuf, sizeof(fbuf)));
        s.pc++;
      }
      break;
    case OP_CV_VAL:
      if (!vm_pop_(s,&y) || !vm_pop_(s,&x)) { faulted = true; }
      else {
        int32_t slot = (x < 0) ? 0 : (x > 3 ? 3 : x);
        hal.cv_val((uint8_t)slot, y);
        s.pc++;
      }
      break;
    case OP_CV_COLOR:
      if (!vm_pop_(s,&y) || !vm_pop_(s,&x)) { faulted = true; }
      else {
        int32_t slot = (x < 0) ? 0 : (x > 3 ? 3 : x);
        hal.cv_color((uint8_t)slot, (uint32_t)y);
        s.pc++;
      }
      break;
    case OP_PAGE: if(!vm_pop_(s,&x)) faulted=true; else { hal.ui_page((UiPage)x); s.pc++; } break;
    case OP_FACE: if(!vm_pop_(s,&x)) faulted=true; else { hal.ui_face((Face)x); s.pc++; } break;
    case OP_A2DP_VOL: if(!vm_pop_(s,&x)) faulted=true; else { hal.a2dp_volume((uint8_t)x); s.pc++; } break;
    case OP_MP3_CTRL: if(!vm_pop_(s,&x)) faulted=true; else { hal.mp3_control((Mp3Cmd)x); s.pc++; } break;
    case OP_SENSOR: if(!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,hal.sensor_read((SensorId)x))) faulted=true; else s.pc++; } break;
    case OP_INPUT: if(!vm_pop_(s,&x)) faulted=true; else { if(!vm_push_(s,hal.input_read((InputSrc)x))) faulted=true; else s.pc++; } break;
    case OP_MEM_WR:
      if (!vm_pop_(s,&y)||!vm_pop_(s,&x)) { faulted = true; }
      else if (x < 0 || x >= VM_MEM_SIZE) { s.fault = FAULT_MEM; faulted = true; }
      else { s.mem[x] = y; s.mem_ready[x] = 1; s.pc++; }
      break;
    case OP_MEM_RD:
      if (!vm_pop_(s,&x)) { faulted = true; }
      else if (x < 0 || x >= VM_MEM_SIZE) { s.fault = FAULT_MEM; faulted = true; }
      /* 🔴 v0.10.45：**读一个从未写过的槽**要单独报，而且要说清是哪个槽。
       *
       * 实测（真模型为"触控板当鼠标"写的程序）：它把"上一帧坐标"存在 k:2/k:3，
       * 但**忘了在循环之前初始化**，于是第一圈就读到了空槽。
       * 原来这一条会直接读出一个 0（`s.mem[]` 是零初始化的）——
       * 于是**不报错**，程序照跑，只是第一帧算出一个巨大的假位移，
       * 表现为"鼠标猛地一跳"。这类"读未初始化"在嵌入式里最难查，
       * 因为现象远离原因。
       *
       * 现在：读未写过的槽 ⇒ `FAULT_MEM_UNINIT`，并且 `fault_slot` 记住是哪个槽
       * ⇒ 上层能把它写进纠偏提示，模型下一轮就能自己补上初始化。 */
      else if (x < VM_MEM_SIZE && !s.mem_ready[x]) { s.fault = FAULT_MEM_UNINIT; s.fault_slot = (int16_t)x; faulted = true; }
      else { if (!vm_push_(s, s.mem[x])) faulted = true; else s.pc++; }
      break;
    case OP_NOTIFY: if(!vm_pop_(s,&x)) faulted=true; else { hal.notify((uint32_t)x); s.pc++; } break;
    /* MIG(ML-0287)：震动时长来自**立即数**（不是栈），与 OP_WAIT 同形。
     * 🔴 越界时**夹住而不是报错**：调用方是 AI 产物，
     *    它写 `ms: 999999` 属于"要求过头"，不是"程序坏了" ⇒
     *    给一个 2 秒的上限比让整个程序 fault 掉更合理（也更省电）。
     *    负数同样按 0 处理（0 = 设备默认时长）。 */
    case OP_VIBRATE: {
      int32_t ms = in.b;
      if (ms < 0) ms = 0;
      if (ms > (int32_t)VIBRATE_MS_MAX) ms = (int32_t)VIBRATE_MS_MAX;
      hal.vibrate((uint16_t)ms);
      s.pc++;
    } break;
    /* MIG(ML-0288)：三个补齐动词。前两个从栈取参（与 led_set/a2dp_vol 同形），
     * backlight 走立即数（值域 0~100，压栈是多余的）。 */
    case OP_LED_PULSE: if(!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { hal.led_pulse((uint32_t)x,(uint16_t)y); s.pc++; } break;
    case OP_A2DP_MUTE: hal.a2dp_mute(in.b != 0); s.pc++; break;
    case OP_BACKLIGHT: {
      int32_t lv = in.b;
      if (lv < 0) lv = 0;
      if (lv > 100) lv = 100;
      hal.backlight((uint8_t)lv);
      s.pc++;
    } break;
    /* MIG(ML-0292)：`show_meme`。四个操作数从栈取（压栈顺序 mode,mood,builtin_only,tag），
     * 所以弹出顺序相反。
     *
     * 🔴 三道检查的顺序是有讲究的：**先准入、再能力、最后内容**。
     *    反过来的话，"卡被占着"会被报成 `no_match`（内容缺口），
     *    而用户该做的是等一会儿，不是去补素材。 */
    /* MIG(ML-0295)：`app_invoke`。两个操作数是**字符串池索引**，从栈取（先弹 action）。
     *
     * 三道检查与 `show_meme` 同一个顺序：**先准入、再白名单、最后动作**。
     * 白名单在编译期已经过了，这里是**第二道**（blob 是持久化的，
     * 编译产物可能比当前白名单旧）—— 与 `vibrate` 的 clamp 两道都留同理。 */
    case OP_APP_INVOKE: {
      int32_t sid_act = 0, sid_app = 0;
      if (!vm_pop_(s, &sid_act) || !vm_pop_(s, &sid_app)) { faulted = true; break; }
      if (sid_app < 0 || sid_app >= (int32_t)prog.string_count ||
          sid_act < 0 || sid_act >= (int32_t)prog.string_count) {
        s.fault = FAULT_BAD_STR; faulted = true; break;
      }
      const char* app = prog.strings[sid_app];
      const char* action = prog.strings[sid_act];

      mcp_policy_verdict_t mpv;
      if (!mcp_tool_check_app_invoke_mode(app, action, MCP_CALLER_AI, ctl.ai_perm_mode,
                                          ctl.mcp_auth, ctl.mcp_now_ms, &mpv)) {
        s.fault = FAULT_NOT_AUTHORIZED;
        faulted = true;
        break;
      }

      app_invoke_verdict_t v;
      /* `app_invoke_admit()` = 判定 + 过资源准入。
       * 它**不执行**任何应用动作（"只能请求、不能篡改"），
       * 执行由 `ctl.app_invoke_sink` 转交给 T2 层。 */
      if (!app_invoke_admit(ctl.arbiter, app, action, &v)) {
        /* 区分"没授权"与"资源忙"：
         *   没授权是**权限**问题（这件事本来就不该做）；
         *   资源忙是**时序**问题（等一会儿就行）。
         * 两者让 AI 采取的行动完全不同，混成一个码就没法区分。 */
        s.fault = (v.code == APP_INVOKE_OK) ? FAULT_RESOURCE_BUSY
                                            : FAULT_NOT_AUTHORIZED;
        faulted = true;
        break;
      }

      /* 🔴 v0.8.83：**把请求真的交出去**。
       *
       * 此前这里直接压 1 入栈就 `pc++` —— 于是 AI 拿到"成功"，
       * 而**没有任何东西被执行**。而 `app_invoke.cpp` 的注释又警告
       * "播放资源永远不释放"，那件事只有在真执行过时才会发生 ⇒
       * 两条注释**互相矛盾**，而这个矛盾一直没人发现，
       * 因为两处都"看起来正常"。
       *
       * ⚠️ 汇点返回 0 = 有出口但拒绝 ⇒ `FAULT_NO_PROVIDER`（正常终态），
       *    **不压 1**：谎报成功会让 AI 以为事情做成了，
       *    而它拿不到任何可用来纠正的信号。 */
      if (ctl.app_invoke_sink) {
        if (!ctl.app_invoke_sink(app, action, ctl.app_invoke_user)) {
          s.fault = FAULT_NO_PROVIDER;
          faulted = true;
          break;
        }
      }
      /* 受理：把 1 压栈，供程序继续用（与其它 IO 动词一致）。 */
      if (!vm_push_(s, 1)) { faulted = true; break; }
      s.pc++;
    } break;

    case OP_SHOW_MEME: {
      int32_t tag_mask = 0, builtin_only = 0, mood_idx = 0, mode = 0;
      if (!vm_pop_(s, &tag_mask) || !vm_pop_(s, &builtin_only) ||
          !vm_pop_(s, &mood_idx) || !vm_pop_(s, &mode)) { faulted = true; break; }

      /* ① 资源准入：显示要读 TF 卡取图片字节。归属固定 OWNER_AI_PROGRAM ⇒
       *    "AI 抢不走基座正在用的卡"由仲裁表自动成立。 */
      if (ctl.arbiter) {
        capability_verdict_t v;
        if (!capability_acquire(ctl.arbiter, CAP_SD_ACCESS, OWNER_AI_PROGRAM, &v)) {
          s.fault = FAULT_RESOURCE_BUSY;
          faulted = true;
          break;
        }
      }

      /* ② 能力/内容：**必须把两种缺口分开**（见 sandbox_vm.h 里两个 fault 的说明）。
       *
       * 🔴 v0.8.63 修：原来这里把所有失败都报成 `FAULT_NO_MATCH`（内容缺口），
       *    于是"卡没插"/"文件坏了"在日志里显示成"该情绪下没有匹配的图"，
       *    把用户指向**补素材**，而真正该做的是**插卡或换文件**。
       *    方向被指反，且没有任何地方会露出来。
       *
       * 映射规则（与两个 fault 的定义逐条对应）：
       *   · 请求本身不成立（情绪越界）      -> NO_MATCH（内容缺口）
       *   · 该情绪+标签下检索为空            -> NO_MATCH（内容缺口：补素材）
       *   · 取字节通路没接 / 取不到 / 解不开 -> NO_PROVIDER（部署缺口：查固件与卡）*/
      if (mood_idx < 0 || mood_idx >= MEME_MOOD__COUNT) { s.fault = FAULT_NO_MATCH; faulted = true; break; }

      int st = MEME_SHOW_STATUS_ERR_NO_PROVIDER;   /* 保守默认：说"部署缺口" */
      const int shown = hal.meme_show((int)mode, (int)mood_idx,
                                      (uint16_t)(tag_mask & 0xFFFF),
                                      builtin_only ? 1 : 0, &st);
      if (!shown) {
        /* ⚠️ 只有"检索为空"算内容缺口，其余一律算部署缺口 ——
         *    **宁可把内容问题报成部署问题，也不要把部署问题报成内容问题**：
         *    前者让人去查卡与固件（查得出真相），
         *    后者让人去补一堆本来就在的素材（白费功夫且查不出来）。 */
        s.fault = (st == MEME_SHOW_STATUS_ERR_NO_CANDIDATE)
                    ? FAULT_NO_MATCH
                    : FAULT_NO_PROVIDER;
        faulted = true;
        break;
      }

      /* 与其它 IO 动词一致：把"成功"压栈，供程序继续用（例如 out 出来）。 */
      if (!vm_push_(s, shown)) { faulted = true; break; }
      s.pc++;
    } break;
    case OP_HID_MOVE: if(!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { hal.hid_mouse_move((int16_t)x,(int16_t)y); s.pc++; } break;
    case OP_HID_CLICK: if(!vm_pop_(s,&x)) faulted=true; else { hal.hid_mouse_click((uint8_t)x); s.pc++; } break;
    case OP_HID_KEY: if(!vm_pop_(s,&y)||!vm_pop_(s,&x)) faulted=true; else { hal.hid_keyboard((uint8_t)x,(uint8_t)y); s.pc++; } break;
    /* MIG(ML-0180)：媒体获取 —— 栈顶是 strings 表里的 URL 索引；
     * 立即数 b 低 8 位=类型，高 16 位=name 索引（0xFFFF 表示无）。
     * 与 OP_TEXT 同样做字符串越界检查（失败关闭）。 */
    case OP_DOWNLOAD: {
      if (!vm_pop_(s, &x)) { faulted = true; break; }
      if (x < 0 || x >= prog.string_count) { s.fault = FAULT_BAD_STR; faulted = true; break; }
      uint8_t ty = (uint8_t)(in.b & 0xFF);
      int16_t nidx = (int16_t)((in.b >> 8) & 0xFFFF);
      const char* nm = (nidx >= 0 && nidx < prog.string_count) ? prog.strings[nidx] : "";

      /* ── MIG(ML-0290)：**资源准入** ────────────────────────────────────
       * `download` 是整个 DSL 里**唯一**消耗被仲裁资源的操作（它要写 TF 卡）。
       * 在真正去动卡之前问一次：现在能不能用卡？
       *
       * 拒绝时置 `FAULT_RESOURCE_BUSY`，而不是"压 0 继续" ——
       * 理由：这是一个**可解释的失败**，AI 与用户都该看到"卡被别人占着"，
       * 而不是一个静默的 false（那看起来像"下载源坏了"）。
       *
       * ⚠️ 该 fault **不应触发回滚**：程序没错，是现在不能用。
       *    归属者固定 `OWNER_AI_PROGRAM` ⇒ "AI 抢不走基座正在用的卡"
       *    由仲裁表自动成立，不需要在这里再判一次。 */
      if (ctl.arbiter) {
        capability_verdict_t v;
        if (!capability_acquire(ctl.arbiter, CAP_SD_ACCESS, OWNER_AI_PROGRAM, &v)) {
          s.fault = FAULT_RESOURCE_BUSY;
          faulted = true;
          break;
        }
      }

      bool ok = hal.media_fetch(prog.strings[x], ty, nm);
      /* 不受理不算故障（例如未联网、TF 卡不在）——AI 程序不应因此崩掉 */
      if (!vm_push_(s, ok ? 1 : 0)) faulted = true; else s.pc++;
      break;
    }
    case OP_OUT:
    case OP_HALT:
      s.result = (s.sp > 0) ? s.stack[s.sp - 1] : 0;
      s.ended = true;
      return STEP_DONE;
    default:
      s.fault = FAULT_BAD_OP;
      faulted = true;
      break;
  }

  if (faulted) return STEP_FAULT;
  /* 预算按"执行了几条指令"扣。**WAIT 也扣**（见 OP_WAIT 注释：不扣会让
   * `wait; jmp` 永不终止，连切片循环都退不出来）。
   * 用 `budget != 0` 而不是 `> 0`：budget 是**无符号**，若无条件自减，
   * 长驻模式跑过 INSN_BUDGET 条之后会回绕成 0xFFFFFFFF，于是"已经跑了多少"
   * 这个可观测值会突然变得毫无意义。到 0 就停在那里。 */
  s.insns++;
  if (s.budget != 0) s.budget--;
  if (s.pc < 0 || s.pc > (int32_t)prog.code_len) { s.fault = FAULT_JUMP; return STEP_FAULT; }
  if (is_wait) return STEP_WAIT;
  return STEP_OK;
}

SandboxVM::StepStatus SandboxVM::run_slice(Resume& s, const RunCtl& ctl, uint32_t max_insns) {
  if (max_insns == 0) max_insns = 1;
  for (uint32_t i = 0; i < max_insns; ++i) {
    StepStatus st = step(s, ctl);
    /* WAIT 不消耗预算，所以**不能**在这里循环下去 —— 否则一个
     * `label: wait 0; jmp label` 的程序会让本函数永远不返回，正是要避免的
     * "程序独占主循环"。切片长度是调用方的承诺，WAIT 也必须遵守。 */
    if (st != STEP_OK) return st;
  }
  return STEP_OK;
}

SandboxVM::RunResult SandboxVM::finish(const Resume& s) {
  RunResult r;
  r.fault = s.fault;
  r.insns = s.insns;
  r.elapsed_ms = s.elapsed_ms;
  if (s.fault != FAULT_OK) {
    r.ok = false;
    r.result = 0;
    return r;
  }
  if (!s.ended) {
    /* 预算耗尽但没 fault（预算耗尽本身会置 FAULT_BUDGET）——保守判失败。 */
    r.ok = false;
    return r;
  }
  r.ok = true;
  r.result = s.result;
  return r;
}

SandboxVM::RunResult SandboxVM::run(const Program& prog, HardwareHal& hal,
                                    const int32_t* inputs, uint8_t input_count,
                                    uint32_t (*clock)()) {
  /* Resume 约 1.2 KB，**必须** static：本函数的调用链上任务栈只有 8192 B
   * （见 program_store.cpp 里同一个 9,408 B 局部变量的教训）。 */
  static Resume s;
  memset(&s, 0, sizeof(s));
  s.budget = INSN_BUDGET;
  s.rng = 0x12345678u;
  s.fault = FAULT_OK;
  /* MIG(ML-0265)：同步入口是"跑到结束拿结果"的契约，**必须**有总上限，
   * 否则一个死循环会把调用它的任务永久卡住。长驻模式只属于切片调度方。 */
  s.unlimited = false;

  RunCtl ctl;
  ctl.prog = &prog;
  ctl.hal = &hal;
  ctl.inputs = inputs;
  ctl.input_count = input_count;
  ctl.clock = clock;

  /* 一路跑到结束（与历史语义完全一致）。上限用指令预算兜底：死循环会在
   * step 里被 FAULT_BUDGET 拦下，故这里最多循环 INSN_BUDGET 次。 */
  for (uint32_t guard = 0; guard <= INSN_BUDGET; ++guard) {
    StepStatus st = step(s, ctl);
    if (st == STEP_DONE || st == STEP_FAULT) break;
  }
  return finish(s);
}
