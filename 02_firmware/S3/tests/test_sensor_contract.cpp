/**
 * @file test_sensor_contract.cpp
 * @brief 传感器契约测试：**规则引擎名表 = SensorId 枚举 = 提示词**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 它为什么存在（实测缺口 ML-0272）
 * ══════════════════════════════════════════════════════════════════════════
 * 同一个"哪些传感器可用"的事实，项目里有**三份**：
 *
 *   ① `SensorId` 枚举（hardware_hal.h）      —— 真实能力，15 项
 *   ② `SENSOR_NAMES` 名表（io_engine.cpp）   —— 规则模式的入口白名单
 *   ③ DSL 提示词（ai_prompts.h）             —— 告诉 AI 能用什么
 *
 * 实测它们**互相矛盾**：① 有 15 项、hal_bridge 也**全部实现**，
 * ② 只有 6 项（于是 AI 按 ③ 写的 gyro_x/accel_z/touch_x 规则**被入口拒掉**）。
 * 受害的是 AI 自编程：模型完全按提示词写，却在入口被判"未知传感器"。
 *
 * 更隐蔽的一层：② 的**下标直接就是 ① 的值**（`out.sensor = (SensorId)si`），
 * 所以两者**顺序错位不会报错** —— 规则照常触发，只是"温度"读成了"气压"。
 * 这种错误无法靠运行发现，只有"把两份表并排逐项断言"才抓得住。
 *
 * 本测试就是那次并排断言，并且**双向**检查：
 *   · 名表每一项都与枚举同下标同名（顺序正确）
 *   · 枚举每一项都在名表里（没有"能用但写不出来"的传感器）
 *   · 名表每一项都在提示词里出现（没有"写得出但 AI 不知道"的名字）
 */
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "io_engine.h"
#include "hardware_hal.h"
#include "ai_prompts.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static const char* const* action_names() { return IoRuleEngine::action_names_all(); }
static int action_names_count() { return IoRuleEngine::action_names_count(); }

static bool contains(const char* hay, const char* needle) {
  return hay && needle && std::string(hay).find(needle) != std::string::npos;
}

/* 记录型 HAL：用来断言"规则动作**真的到达了**硬件接口"。
 * `sensor_read` 可由测试设定返回值（MIG(ML-0278) 的传感器阈值用例需要驱动它）。 */
struct RecHal : public HardwareHal {
  std::vector<std::string> calls;
  int32_t sensor_values[32] = {0};
  int     sensor_reads[32] = {0};        /* 每个传感器被读了几次 */
  void clear() { calls.clear(); }
  size_t count() const { return calls.size(); }
  const char* at(size_t i) const { return i < calls.size() ? calls[i].c_str() : ""; }

  void led_set(uint32_t) override {}
  void led_flash(uint32_t, uint16_t, uint16_t) override {}
  void led_pulse(uint32_t, uint16_t) override {}
  void beep(uint16_t, uint16_t) override { calls.push_back("beep"); }
  void ui_page(UiPage) override {}
  void ui_face(Face) override {}
  void ui_text(const char*) override {}
  void a2dp_mute(bool) override {}
  void a2dp_volume(uint8_t) override {}
  void mp3_control(Mp3Cmd) override {}
  void backlight(uint8_t) override {}
  void timer_set(const char*, uint32_t) override {}
  void system_action(SystemAction) override {}
  int32_t sensor_read(SensorId id) override {
    const int i = (int)id;
    if (i >= 0 && i < 32) { ++sensor_reads[i]; return sensor_values[i]; }
    return 0;
  }
  int32_t input_read(InputSrc) override { return 0; }
  void notify(uint32_t) override {}
  void hid_mouse_move(int16_t dx, int16_t dy) override {
    char b[48]; snprintf(b, sizeof(b), "hid_move:%d:%d", (int)dx, (int)dy);
    calls.push_back(b);
  }
  void hid_mouse_click(uint8_t button) override {
    char b[32]; snprintf(b, sizeof(b), "hid_click:%u", (unsigned)button);
    calls.push_back(b);
  }
};

/* SensorId 的**权威顺序表** —— 这就是"真相"。
 * 它必须与 hardware_hal.h 的枚举逐项一致；下面第一组断言就是在检查这一点
 * （用编译期数字对照，枚举改动而本表没改会立刻红）。 */
struct Expect { SensorId id; const char* name; };
static const Expect kExpect[] = {
  { SensorId::TEMPERATURE, "temperature" },
  { SensorId::PRESSURE,    "pressure"    },
  { SensorId::HUMIDITY,    "humidity"    },
  { SensorId::IMU_SHAKE,   "imu_shake"   },
  { SensorId::BATTERY,     "battery"     },
  { SensorId::STEPS,       "steps"       },
  { SensorId::GYRO_X,      "gyro_x"      },
  { SensorId::GYRO_Y,      "gyro_y"      },
  { SensorId::GYRO_Z,      "gyro_z"      },
  { SensorId::ACCEL_X,     "accel_x"     },
  { SensorId::ACCEL_Y,     "accel_y"     },
  { SensorId::ACCEL_Z,     "accel_z"     },
  { SensorId::TOUCH_X,     "touch_x"     },
  { SensorId::TOUCH_Y,     "touch_y"     },
  { SensorId::TOUCH_DOWN,  "touch_down"  },
};
static const int kExpectN = (int)(sizeof(kExpect) / sizeof(kExpect[0]));

int main() {
  printf("=== 传感器契约测试（名表 = 枚举 = 提示词）===\n\n");

  const char* const* names = IoRuleEngine::sensor_names();
  const int n = IoRuleEngine::sensor_names_count();

  /* ---- 1. 枚举编号本身没被改动（追加项必须在末尾）---- */
  printf("[1] SensorId 编号稳定\n");
  {
    /* 前 6 项是 v0.8.x 就存在的，编号**绝不能变** ——
     * 已装好的 DSL 程序里写死的 sensor(id) 数字会全部错位。 */
    check((int)SensorId::TEMPERATURE == 0, "TEMPERATURE 仍为 0");
    check((int)SensorId::PRESSURE == 1, "PRESSURE 仍为 1");
    check((int)SensorId::HUMIDITY == 2, "HUMIDITY 仍为 2");
    check((int)SensorId::IMU_SHAKE == 3, "IMU_SHAKE 仍为 3");
    check((int)SensorId::BATTERY == 4, "BATTERY 仍为 4");
    check((int)SensorId::STEPS == 5, "STEPS 仍为 5");
    check((int)SensorId::TOUCH_DOWN == kExpectN - 1, "TOUCH_DOWN 是最后一项（追加段在末尾）");
  }

  /* ---- 2. 名表下标 == SensorId 值（顺序正确）---- */
  printf("\n[2] 名表与枚举逐项对齐\n");
  {
    check(n == kExpectN, "名表项数与枚举项数一致");
    if (n != kExpectN) printf("       实测名表 %d 项 / 期望 %d 项\n", n, kExpectN);
    for (int i = 0; i < kExpectN && i < n; ++i) {
      const bool num_ok = ((int)kExpect[i].id == i);
      const bool name_ok = names[i] && strcmp(names[i], kExpect[i].name) == 0;
      char buf[128];
      snprintf(buf, sizeof(buf), "下标 %2d = %-12s（枚举值 %d）", i, kExpect[i].name, (int)kExpect[i].id);
      check(num_ok && name_ok, buf);
      if (!num_ok || !name_ok) {
        printf("       [diag] 名表写的是 '%s'\n", names[i] ? names[i] : "(null)");
      }
    }
  }

  /* ---- 3. 没有重名（重名会让 find_str 永远只命中第一个）---- */
  printf("\n[3] 无重名\n");
  {
    bool dup = false;
    for (int i = 0; i < n && !dup; ++i)
      for (int j = i + 1; j < n; ++j)
        if (names[i] && names[j] && strcmp(names[i], names[j]) == 0) {
          dup = true; printf("       [diag] 重名：'%s'（%d 与 %d）\n", names[i], i, j);
        }
    check(!dup, "名表无重名");
    /* 也不能有空项 —— find_str 会拿 nullptr 比较，空项等于白占一个编号 */
    bool empty = false;
    for (int i = 0; i < n; ++i) if (!names[i] || !names[i][0]) empty = true;
    check(!empty, "名表无空项");
  }

  /* ---- 4. 每种提示词都要覆盖它自己那套入口能用的名字 ----
   *
   * ⚠️ 这里刻意**分模式**检查，而不是把所有提示词拼起来查一遍。
   * 第一版就是拼接检查的，于是它漏掉了一个真实缺口：规则模式的名表扩容到
   * 15 项之后，`SYSTEM_RULE` 仍然**一个传感器名都没列**（它只给了 key_press
   * 一个例子）。拼接检查因为 DSL 提示词里有这些名字就通过了 ——
   * **测试看着绿，而规则模式下的 AI 依旧不知道能用 gyro_x**。
   * 契约必须按"谁写规则、谁被检查"来断言。 */
  printf("\n[4] 提示词按模式覆盖\n");
  {
    /* 规则模式：名表 15 项**必须全部**出现在 SYSTEM_RULE 里 */
    int missing_rule = 0;
    for (int i = 0; i < n; ++i) {
      if (!contains(ai_prompts::SYSTEM_RULE, names[i])) {
        ++missing_rule;
        printf("       [diag] SYSTEM_RULE 里没有 '%s'\n", names[i]);
      }
    }
    check(missing_rule == 0, "SYSTEM_RULE 列出全部传感器名（规则模式才写得出来）");

    /* 规则模式的触发类型也要齐全 —— 少列一种，AI 就不会用那种触发器 */
    const char* trig[] = { "key_press", "touch_gesture", "sensor_threshold", "timer", "system_event" };
    int missing_trig = 0;
    for (const char* t : trig) if (!contains(ai_prompts::SYSTEM_RULE, t)) {
      ++missing_trig; printf("       [diag] SYSTEM_RULE 里没有触发类型 '%s'\n", t);
    }
    check(missing_trig == 0, "SYSTEM_RULE 列出全部 5 种触发类型");

    /* DSL 模式：沙盒侧的 15 个传感器名也必须在 SYSTEM_DSL 里 */
    int missing_dsl = 0;
    for (int i = 0; i < n; ++i) {
      if (!contains(ai_prompts::SYSTEM_DSL, names[i])) {
        ++missing_dsl;
        printf("       [diag] SYSTEM_DSL 里没有 '%s'\n", names[i]);
      }
    }
    check(missing_dsl == 0, "SYSTEM_DSL 列出全部传感器名");
  }

  /* ---- 5. 反向：提示词里不该出现"名表里没有"的传感器名 ----
   * 这一条防的是相反方向的漂移：提示词写了一堆，入口不认。 */
  printf("\n[5] 提示词不承诺能力之外的东西\n");
  {
    /* 只检查明确的 gyro_/accel_/touch_ 前缀，避免把普通文本误判 */
    const char* probes[] = { "gyro_x", "gyro_y", "gyro_z",
                             "accel_x", "accel_y", "accel_z",
                             "touch_x", "touch_y", "touch_down" };
    const std::string all = std::string(ai_prompts::SYSTEM_DSL) + "\n" + ai_prompts::SYSTEM_BT;
    int unknown = 0;
    for (const char* p : probes) {
      if (all.find(p) == std::string::npos) continue;   /* 提示词没提，无需检查 */
      bool in_table = false;
      for (int i = 0; i < n; ++i) if (strcmp(names[i], p) == 0) { in_table = true; break; }
      if (!in_table) { ++unknown; printf("       [diag] 提示词承诺了 '%s'，但名表里没有\n", p); }
    }
    check(unknown == 0, "提示词提到的 gyro/accel/touch 传感器都在名表内");
  }

  /* ---- 6. 动作侧契约（MIG(ML-0273)）----
   * 与传感器同一形状：动作名表的**下标就是 ActionCode**，
   * 而 `SYSTEM_RULE` 必须列出规则模式真正支持的动作。 */
  printf("\n[6] 动作侧契约\n");
  {
    /* ActionCode 的既有编号**绝不能变** —— 名字表下标直接当动作码用 */
    check((int)ActionCode::LED_SET == 0, "LED_SET 仍为 0");
    check((int)ActionCode::SYSTEM == 12, "SYSTEM 仍为 12（既有 13 项编号未动）");
    check((int)ActionCode::HID_CLICK == 13, "HID_CLICK 追加在 13");
    check((int)ActionCode::HID_MOVE == 14, "HID_MOVE 追加在 14");
    check((int)ActionCode::COUNT == 15, "COUNT = 15（名字表项数须与之一致）");

    /* 名字表项数必须等于 COUNT，否则 find_str 的 n 与枚举脱节：
     * 表里多出的项永远解析不到，少了的项永远找不到。 */
    check(action_names_count() == (int)ActionCode::COUNT,
          "动作名表项数 == ActionCode::COUNT");

    /* 规则模式**必须**能表达 HID 鼠标（此前一个 HID 动作都没有）*/
    check(contains(ai_prompts::SYSTEM_RULE, "hid_click"),
          "SYSTEM_RULE 列出 hid_click");
    check(contains(ai_prompts::SYSTEM_RULE, "hid_move"),
          "SYSTEM_RULE 列出 hid_move");

    /* 🔴 反向**必须不承诺** hid_key：规则引擎没有"松开"时机，
     * 提了它就会让 AI 写出必然卡键的规则。
     * 注意查的是 `hid_key` 这个**动作名**；`hid_keyboard` 是 HAL 方法名，
     * 出现在说明文字里是允许的（这里用冒号+名字的紧邻形式来判定）。 */
    const std::string rule_prompt = ai_prompts::SYSTEM_RULE;
    const bool promises_key =
        rule_prompt.find("hid_key(") != std::string::npos ||
        rule_prompt.find("hid_key,") != std::string::npos ||
        rule_prompt.find("hid_key/") != std::string::npos ||
        rule_prompt.find("hid_key。") != std::string::npos;
    check(!promises_key, "SYSTEM_RULE **不**承诺 hid_key（规则模式无松开时机）");

    /* 反过来：提示词里出现的 hid_xxx 动作名都必须真的在名表里 */
    const char* probes[] = { "hid_click", "hid_move", "hid_key", "hid_keyboard" };
    int unknown = 0;
    for (const char* p : probes) {
      if (rule_prompt.find(p) == std::string::npos) continue;
      bool in_table = false;
      const char* const* an = action_names();
      for (int i = 0; i < action_names_count(); ++i)
        if (strcmp(an[i], p) == 0) { in_table = true; break; }
      /* hid_keyboard 是 HAL 方法名而非动作名，允许出现在解释性文字里 */
      if (!in_table && strcmp(p, "hid_keyboard") != 0) {
        ++unknown;
        printf("       [diag] 提示词提到动作 '%s'，但名表里没有\n", p);
      }
    }
    check(unknown == 0, "提示词提到的 hid 动作名都在名表内");
  }

  /* ---- 7. 行为：按键规则**真的会触发**（MIG(ML-0274)）----
   *
   * 上面几组都是"表对表"的静态契约。这一组是**行为**断言，因为它守的断链
   * 是静态检查看不见的：`hal_poll_keys()` 原来只更新按键快照、从不派发事件，
   * 于是 `key_press` 规则在真机上**永不触发**而没有任何报错。
   *
   * 这里复现驱动层的**事件形状**（hal_bridge 的 hal_key_event_bridge：
   * `ev.key = key_index + 1`，`ev.mode = SINGLE`），断言它确实命中规则。
   * 如果有人改了"按键编号约定"（例如把 +1 去掉），这组会立刻红。 */
  printf("\n[7] 按键规则行为（key_press 触发链路）\n");
  {
    RecHal hal;
    IoRuleEngine eng(hal);
    const char* json =
      "{\"schema_version\":\"1.0.0\",\"name\":\"k\",\"rules\":["
      "{\"id\":\"r1\",\"enabled\":true,\"priority\":0,"
      "\"when\":{\"type\":\"key_press\",\"key\":\"KEY1\",\"mode\":\"single\"},"
      "\"then\":[{\"do\":\"beep\",\"freq_hz\":880,\"duration_ms\":50}]}]}";
    char err[160] = {0};
    check(eng.load(json, strlen(json), err, sizeof(err)), "装载 key_press 规则成功");
    if (err[0]) printf("       [diag] %s\n", err);

    /* 驱动层为 KEY1 发出的事件：key_index(0) + 1 = 1 */
    hal.clear();
    IoRuleEngine::Event ev1;
    ev1.type = IoRuleEngine::TriggerType::KEY_PRESS;
    ev1.key  = 1;                                  /* = 0 + 1，见 hal_key_event_bridge */
    ev1.mode = IoRuleEngine::KeyMode::SINGLE;
    auto d1 = eng.dispatch(ev1);
    check(d1.matched && d1.ok, "KEY1 按下事件命中规则并执行成功");
    check(hal.count() == 1, "恰好一次 HAL 调用");
    check(std::string(hal.at(0)) == std::string("beep"), "动作确实到达了 HAL（beep）");

    /* 另一个键**不该**触发这条规则（编号约定错了就会在这里露出来） */
    hal.clear();
    IoRuleEngine::Event ev2 = ev1;
    ev2.key = 2;                                   /* KEY2 */
    auto d2 = eng.dispatch(ev2);
    check(!d2.matched, "KEY2 不触发 KEY1 的规则");

    /* 模式不匹配也不该触发（驱动层只派发 SINGLE，所以 long 规则要靠引擎自己比） */
    hal.clear();
    IoRuleEngine::Event ev3 = ev1;
    ev3.mode = IoRuleEngine::KeyMode::LONG;
    auto d3 = eng.dispatch(ev3);
    check(!d3.matched, "LONG 模式不触发 single 规则（引擎自己做模式比较）");
  }

  /* ---- 8. 行为：HID 规则真的到达 HAL（MIG(ML-0273)）---- */
  printf("\n[8] HID 规则行为\n");
  {
    RecHal hal;
    IoRuleEngine eng(hal);
    const char* json =
      "{\"schema_version\":\"1.0.0\",\"name\":\"h\",\"rules\":["
      "{\"id\":\"c\",\"enabled\":true,\"when\":{\"type\":\"key_press\",\"key\":\"KEY2\"},"
      "\"then\":[{\"do\":\"hid_click\",\"button\":1},{\"do\":\"hid_move\",\"dx\":12,\"dy\":-7}]}]}";
    char err[160] = {0};
    check(eng.load(json, strlen(json), err, sizeof(err)), "装载 HID 规则成功");
    if (err[0]) printf("       [diag] %s\n", err);

    hal.clear();
    IoRuleEngine::Event ev;
    ev.type = IoRuleEngine::TriggerType::KEY_PRESS;
    ev.key  = 2;                                   /* KEY2 */
    auto d = eng.dispatch(ev);
    check(d.matched && d.ok, "KEY2 命中 HID 规则");
    check(hal.count() == 2, "两个动作都执行了");
    check(hal.count() >= 1 && std::string(hal.at(0)) == std::string("hid_click:1"),
          "hid_click button=1 到达 HAL");
    check(hal.count() >= 2 && std::string(hal.at(1)) == std::string("hid_move:12:-7"),
          "hid_move dx=12 dy=-7 到达 HAL");

    /* clamp：越界位移必须被夹到 ±127（规则是"一次动作"，不是持续移动） */
    const char* json2 =
      "{\"schema_version\":\"1.0.0\",\"name\":\"h2\",\"rules\":["
      "{\"id\":\"c\",\"enabled\":true,\"when\":{\"type\":\"key_press\",\"key\":\"KEY3\"},"
      "\"then\":[{\"do\":\"hid_move\",\"dx\":9999,\"dy\":-9999},"
      "{\"do\":\"hid_click\",\"button\":99}]}]}";
    RecHal hal2;
    IoRuleEngine eng2(hal2);
    check(eng2.load(json2, strlen(json2), err, sizeof(err)), "装载越界值规则成功");
    hal2.clear();
    IoRuleEngine::Event e3; e3.type = IoRuleEngine::TriggerType::KEY_PRESS; e3.key = 3;
    eng2.dispatch(e3);
    check(hal2.count() >= 1 && std::string(hal2.at(0)) == std::string("hid_move:127:-127"),
          "dx/dy 被夹到 ±127");
    check(hal2.count() >= 2 && std::string(hal2.at(1)) == std::string("hid_click:2"),
          "button 被夹到 0..2");
  }

  /* ---- 9. 行为：系统事件规则真的到达 HAL（MIG(ML-0277)）----
   *
   * `system_event` 触发器此前**从来没有任何地方派发**，而 io_engine 有
   * `SYS_EVENT_NAMES` 表、提示词也列着那 6 个事件名 ⇒ 规则永远是死的。
   *
   * ⚠️ 这条测试**第一版是假的**，必须记下来：
   *    它自己列了一张 "名字 → 编号" 表（boot=1..low_battery=6），然后拿这张表
   *    既写规则、又派发事件 —— **等于拿引擎的表测引擎自己**，永远通过。
   *    而固件侧（hal_bridge）当时写的是 `charge_start=3 / charge_stop=4`，
   *    真实编号是 `wake=3 / charge_start=4` ⇒ **插上电触发的是 wake 规则**。
   *    测试全绿，产品是错的。
   *
   *    现在改成：用**枚举常量**（`SYS_EV_*`，固件引用的同一套）与**名字**双向核对，
   *    并断言二者一致。枚举与名字表对不上就红 —— 那才是这条契约的意义。 */
  printf("\n[9] 系统事件编号契约 + 行为\n");
  {
    /* 9a. **枚举 ⇄ 名字表**双向核对。
     *     名字表的编号约定是 index+1（见 io_engine.cpp 的 sys_event_code）。 */
    struct SysCase { const char* name; int code; };
    const SysCase cases[] = {
      { "boot",         IoRuleEngine::SYS_EV_BOOT         },
      { "sleep",        IoRuleEngine::SYS_EV_SLEEP        },
      { "wake",         IoRuleEngine::SYS_EV_WAKE         },
      { "charge_start", IoRuleEngine::SYS_EV_CHARGE_START },
      { "charge_stop",  IoRuleEngine::SYS_EV_CHARGE_STOP  },
      { "low_battery",  IoRuleEngine::SYS_EV_LOW_BATTERY  },
    };
    check(IoRuleEngine::SYS_EV_BOOT == 1 && IoRuleEngine::SYS_EV_LOW_BATTERY == 6,
          "SystemEventCode 覆盖 1..6");
    int ok_cases = 0;
    for (const SysCase& sc : cases) {
      char json[320];
      snprintf(json, sizeof(json),
        "{\"schema_version\":\"1.0.0\",\"name\":\"s\",\"rules\":["
        "{\"id\":\"r\",\"enabled\":true,\"when\":{\"type\":\"system_event\",\"event\":\"%s\"},"
        "\"then\":[{\"do\":\"beep\",\"freq_hz\":440,\"duration_ms\":10}]}]}", sc.name);
      RecHal h;
      IoRuleEngine e(h);
      char err[160] = {0};
      if (!e.load(json, strlen(json), err, sizeof(err))) {
        printf("       [diag] %s 装载失败: %s\n", sc.name, err);
        continue;
      }
      IoRuleEngine::Event ev;
      ev.type  = IoRuleEngine::TriggerType::SYSTEM_EVENT;
      ev.value = (uint8_t)sc.code;
      auto d = e.dispatch(ev);
      if (d.matched && h.count() == 1) ++ok_cases;
      else printf("       [diag] 名字 '%s' 与枚举值 %d 不匹配（未命中）\n", sc.name, sc.code);
    }
    check(ok_cases == 6,
          "6 个 SystemEventCode 枚举值与对应事件名一致（枚举⇄名字表未错位）");

    /* 9b. 编号**互不串台**：某事件的编号不该触发另一个事件的规则。
     *     这正是 ML-0277 那个事故的形状（charge_start 的编号触发了 wake 规则）。 */
    {
      RecHal h;
      IoRuleEngine e(h);
      const char* json =
        "{\"schema_version\":\"1.0.0\",\"name\":\"s\",\"rules\":["
        "{\"id\":\"r\",\"enabled\":true,\"when\":{\"type\":\"system_event\",\"event\":\"charge_start\"},"
        "\"then\":[{\"do\":\"beep\",\"freq_hz\":440,\"duration_ms\":10}]}]}";
      char err[160] = {0};
      check(e.load(json, strlen(json), err, sizeof(err)), "装载 charge_start 规则");
      IoRuleEngine::Event ev;
      ev.type = IoRuleEngine::TriggerType::SYSTEM_EVENT;
      ev.value = (uint8_t)IoRuleEngine::SYS_EV_WAKE;      /* 3 —— 曾经被误当成 charge_start */
      auto d = e.dispatch(ev);
      check(!d.matched, "SYS_EV_WAKE(3) **不**触发 charge_start 规则（这正是事故编号）");
      ev.value = (uint8_t)IoRuleEngine::SYS_EV_CHARGE_START;
      auto d2 = e.dispatch(ev);
      check(d2.matched, "SYS_EV_CHARGE_START(4) 触发 charge_start 规则");
    }

    /* 9c. 未知事件名必须被拒。
     *     `sys_event_code` 对未知名返回 -1；若被静默当成 0，而 match() 里
     *     `value==0` 表示**通配** ⇒ 那条规则会被**任何**系统事件触发。 */
    {
      RecHal h;
      IoRuleEngine e(h);
      const char* json =
        "{\"schema_version\":\"1.0.0\",\"name\":\"s\",\"rules\":["
        "{\"id\":\"r\",\"enabled\":true,\"when\":{\"type\":\"system_event\",\"event\":\"explode\"},"
        "\"then\":[{\"do\":\"beep\",\"freq_hz\":440,\"duration_ms\":10}]}]}";
      char err[160] = {0};
      check(!e.load(json, strlen(json), err, sizeof(err)), "未知系统事件名被拒绝（不会退化成通配）");
    }
  }

  /* ---- 10. 传感器阈值：**边沿触发**（MIG(ML-0278)）----
   *
   * `SENSOR_THRESHOLD` 此前从来没有被派发过 ⇒ 规则永远是死的。
   * 修它的关键是**语义选择**：阈值是"水平"判据，若每轮读数都触发，
   * 条件成立期间会每秒触发十几次（用户看到"灯一直在闪"）。
   * 所以必须只在**跨越阈值**时触发一次。
   *
   * 这组用例就是把这个语义钉死的地方 —— 而"重复触发"这类错误
   * 在真机上表现为"灯闪得不对"，几乎无法据此定位。 */
  printf("\n[10] 传感器阈值边沿触发\n");
  {
    const SensorId kTemp[] = { SensorId::TEMPERATURE };
    const char* json =
      "{\"schema_version\":\"1.0.0\",\"name\":\"t\",\"rules\":["
      "{\"id\":\"hot\",\"enabled\":true,\"when\":{\"type\":\"sensor_threshold\","
      "\"sensor\":\"temperature\",\"op\":\"gt\",\"value\":30},"
      "\"then\":[{\"do\":\"beep\",\"freq_hz\":880,\"duration_ms\":10}]}]}";

    /* 10a. 低于阈值不触发；首次越过触发一次；**持续高烧不再触发** */
    {
      RecHal h; IoRuleEngine e(h);
      char err[160] = {0};
      check(e.load(json, strlen(json), err, sizeof(err)), "装载温度阈值规则");
      if (err[0]) printf("       [diag] %s\n", err);

      h.sensor_values[(int)SensorId::TEMPERATURE] = 20;
      check(e.evaluate_sensors(kTemp, 1) == 0, "20 度（未越阈值）-> 不触发");

      h.sensor_values[(int)SensorId::TEMPERATURE] = 30;
      check(e.evaluate_sensors(kTemp, 1) == 0, "30 度（等于阈值，gt 不成立）-> 不触发");

      h.sensor_values[(int)SensorId::TEMPERATURE] = 31;
      check(e.evaluate_sensors(kTemp, 1) == 1, "31 度 -> **首次触发**");
      check(h.count() == 1, "动作执行了一次");

      /* 🔴 最关键的一条：还在高温区，不能反复触发 */
      h.sensor_values[(int)SensorId::TEMPERATURE] = 35;
      check(e.evaluate_sensors(kTemp, 1) == 0, "35 度（仍为真）-> **不再触发**");
      h.sensor_values[(int)SensorId::TEMPERATURE] = 40;
      check(e.evaluate_sensors(kTemp, 1) == 0, "40 度（仍为真）-> **不再触发**");
      check(h.count() == 1, "高温持续期间动作总数仍为 1（没有反复触发）");

      /* 回到阈值以下 -> 解除武装，但**本身不触发**（这是上升沿语义） */
      h.sensor_values[(int)SensorId::TEMPERATURE] = 25;
      check(e.evaluate_sensors(kTemp, 1) == 0, "降回 25 度 -> 不触发（只记状态）");
      /* 再次越过 -> 重新触发 */
      h.sensor_values[(int)SensorId::TEMPERATURE] = 33;
      check(e.evaluate_sensors(kTemp, 1) == 1, "再次越过阈值 -> 重新触发（已重新武装）");
      check(h.count() == 2, "动作总数 = 2");
    }

    /* 10b. 同一传感器的**两条相反**规则都要能工作。
     *      这守的是"广播新值让每条规则各自判边沿"，而不是"只触发刚变真的那条"。 */
    {
      const char* two =
        "{\"schema_version\":\"1.0.0\",\"name\":\"t2\",\"rules\":["
        "{\"id\":\"hot\",\"enabled\":true,\"when\":{\"type\":\"sensor_threshold\","
        "\"sensor\":\"temperature\",\"op\":\"gt\",\"value\":30},"
        "\"then\":[{\"do\":\"beep\",\"freq_hz\":880,\"duration_ms\":10}]},"
        "{\"id\":\"cold\",\"enabled\":true,\"when\":{\"type\":\"sensor_threshold\","
        "\"sensor\":\"temperature\",\"op\":\"lt\",\"value\":10},"
        "\"then\":[{\"do\":\"beep\",\"freq_hz\":440,\"duration_ms\":10}]}]}";
      RecHal h; IoRuleEngine e(h);
      char err[160] = {0};
      check(e.load(two, strlen(two), err, sizeof(err)), "装载 高/低 两条相反规则");

      h.sensor_values[(int)SensorId::TEMPERATURE] = 20;   /* 都不成立 */
      check(e.evaluate_sensors(kTemp, 1) == 0, "20 度 -> 两条都不触发");

      h.sensor_values[(int)SensorId::TEMPERATURE] = 35;   /* 只有 hot 变真 */
      check(e.evaluate_sensors(kTemp, 1) == 1, "35 度 -> 只 hot 触发");

      h.sensor_values[(int)SensorId::TEMPERATURE] = 5;    /* hot 变假、cold 变真 */
      check(e.evaluate_sensors(kTemp, 1) == 1, "5 度 -> 只 cold 触发");

      h.sensor_values[(int)SensorId::TEMPERATURE] = 35;   /* 再回高温 */
      check(e.evaluate_sensors(kTemp, 1) == 1, "回到 35 度 -> 只 hot 再次触发");
      check(h.count() == 3, "动作总数 = 3（边沿各自独立）");
    }

    /* 10c. 去重：同一个传感器在列表里出现两次，只读一次 */
    {
      RecHal h; IoRuleEngine e(h);
      char err[160] = {0 };
      e.load(json, strlen(json), err, sizeof(err));
      const SensorId twice[] = { SensorId::TEMPERATURE, SensorId::TEMPERATURE };
      h.sensor_values[(int)SensorId::TEMPERATURE] = 35;
      check(e.evaluate_sensors(twice, 2) == 1, "列表里重复的传感器只求值一次");
      check(h.sensor_reads[(int)SensorId::TEMPERATURE] == 1, "传感器只被读了一次");
    }

    /* 10d. 其它传感器的事件不该触发本规则 */
    {
      RecHal h; IoRuleEngine e(h);
      char err[160] = {0};
      e.load(json, strlen(json), err, sizeof(err));
      const SensorId kOther[] = { SensorId::HUMIDITY };
      h.sensor_values[(int)SensorId::HUMIDITY] = 99;
      check(e.evaluate_sensors(kOther, 1) == 0, "湿度再高也不触发温度规则");
    }

    /* 10e. 换装规则集必须**清零边沿状态**。
     *
     *     ⚠️ 这条用例的**构造**很讲究，我写错了两版才让它真的能区分实现。
     *     原因是 bug 藏在**双缓冲的复用顺序**里：
     *
     *       `load()` 末尾做 `current_ = st; staging_ = old;`
     *       ⇒ 下一次装载复用的是 `old`，也就是**上一次的 current_** —— 只有它
     *         才可能带着旧的 last_true 位。
     *
     *     · 第 1 次 load：staging 是 buf[1]（初始全 0），求值把 buf[1] 的位设上，
     *       交换后 staging = buf[0]（也是全 0）。
     *     · 第 2 次 load：往 buf[0] 装，它本来就是 0 ⇒ **即使不清零也看不出问题**。
     *
     *     所以**必须第 3 次装载**，才会复用"上一次求值设过位"的那个缓冲区：
     *       A 装载并求值（设位）→ B 装载并求值（把它设位）→ A 再装载（复用 B 的缓冲区）
     *     此时若没清零，A 的第 0 条规则带着"已为真"启动 ⇒ 首次越阈值**不触发**。
     */
    {
      const char* setA = json;      /* 规则 id=hot，索引 0 */
      const char* setB =
        "{\"schema_version\":\"1.0.0\",\"name\":\"b\",\"rules\":["
        "{\"id\":\"cold\",\"enabled\":true,\"when\":{\"type\":\"sensor_threshold\","
        "\"sensor\":\"temperature\",\"op\":\"lt\",\"value\":10},"
        "\"then\":[{\"do\":\"beep\",\"freq_hz\":440,\"duration_ms\":10}]}]}";

      RecHal h; IoRuleEngine e(h);
      char err[160] = {0};

      check(e.load(setA, strlen(setA), err, sizeof(err)), "装载 A");
      h.sensor_values[(int)SensorId::TEMPERATURE] = 35;
      check(e.evaluate_sensors(kTemp, 1) == 1, "A 首装：35 度触发（buf 位被设真）");

      check(e.load(setB, strlen(setB), err, sizeof(err)), "装载 B");
      h.clear();
      h.sensor_values[(int)SensorId::TEMPERATURE] = 5;
      check(e.evaluate_sensors(kTemp, 1) == 1, "B：5 度触发（B 所在缓冲区第 0 位被设真）");

      /* 🔴 第三次装载：这一次复用的正是刚被 B 设过位的缓冲区。
       *    若 last_true 没被清零，A 的第 0 条规则会带着"已为真"启动 ⇒ 不触发。 */
      check(e.load(setA, strlen(setA), err, sizeof(err)), "再次装载 A（复用 B 用过的缓冲区）");
      h.clear();
      h.sensor_values[(int)SensorId::TEMPERATURE] = 35;
      check(e.evaluate_sensors(kTemp, 1) == 1,
            "第三次装载后 35 度**仍触发**（复用缓冲区里的旧边沿位已清零）");
    }

    /* 10f. 空参数不崩 */
    {
      RecHal h; IoRuleEngine e(h);
      check(e.evaluate_sensors(nullptr, 1) == 0, "sensors=nullptr -> 0（不崩）");
      const SensorId one[] = { SensorId::TEMPERATURE };
      check(e.evaluate_sensors(one, 0) == 0, "n=0 -> 0（不崩）");
    }
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
