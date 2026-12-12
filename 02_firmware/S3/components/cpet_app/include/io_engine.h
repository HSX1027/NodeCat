#ifndef IO_ENGINE_H
#define IO_ENGINE_H

/**
 * @file io_engine.h
 * @brief v1 软硬件映射引擎: 自然语言 -> JSON 规则表 -> 查表执行。
 *
 * 纯逻辑, 不依赖 Arduino.h (仅 ArduinoJson + hardware_hal), 可宿主机单元测试。
 * 规则 JSON schema 见 AI现场造功能_架构设计_V1.md 交付①。
 */

#include <stdint.h>
#include <ArduinoJson.h>
#include "hardware_hal.h"

class IoRuleEngine {
public:
  /* ---------------- 触发/比较枚举 ---------------- */
  enum class TriggerType : uint8_t { KEY_PRESS = 0, TOUCH, SENSOR_THRESHOLD, TIMER, SYSTEM_EVENT };
  enum class KeyMode : uint8_t { SINGLE = 0, LONG, DOUBLE, COMBO };
  enum class CmpOp : uint8_t { GT = 0, LT, GTE, LTE, EQ };

  /* ---------------- 容量上限 (执行期零动态分配) ---------------- */
  static constexpr int MAX_RULES = 64;
  static constexpr int MAX_ACTIONS = 256;
  static constexpr int MAX_ID_LEN = 24;
  static constexpr int MAX_TEXT_LEN = 64;
  /** MIG(ML-0278)：可求值的传感器种类上限（`SensorId` 当前 15 项）。
   *  仅用于 `evaluate_sensors()` 内部去重数组的容量 —— 写死一个上界，
   *  避免为了一个去重数组去依赖 `SensorId::COUNT` 之类的枚举尾值。 */
  static constexpr int SENSOR_LIMIT = 24;

  /* MIG(ML-0272)：暴露"规则模式能引用的传感器名"表，供契约测试使用。
   *
   * 为什么要暴露：这张表的下标**直接就是** `SensorId` 的值
   * （`out.sensor = (SensorId)si`），所以它必须与 `SensorId` 枚举**逐项对齐**。
   * 错位不会报错 —— 规则照常触发，只是"温度"读成了"气压"。
   * 这种错误只有"把表与枚举并排断言"才能抓住，因此表必须可见。 */
  static const char* const* sensor_names();
  static int sensor_names_count();

  /* MIG(ML-0277)：`system_event` 的**规范编号**。
   *
   * 🔴 为什么必须把它暴露出来，而不是让调用方写字面量数字：
   *    本枚举当初写完后，`hal_bridge.cpp` 里派发系统事件时按**自己以为的编号**
   *    写了 `charge_start=3 / charge_stop=4`，而引擎的 `SYS_EVENT_NAMES` 顺序是
   *    `boot/sleep/wake/charge_start/charge_stop/low_battery` ⇒ 3 其实是 `wake`、
   *    4 才是 `charge_start`。后果：**插上电会触发 `wake` 规则，而不是
   *    `charge_start` 规则**；拔电会触发 `charge_start`。
   *
   *    这类错位**不报错**，只是"规则触发在错误的事件上"。而固件是独立编译单元，
   *    写字面量数字时编译器**无法**替我们对照引擎的表 ——
   *    所以正确做法是：**编号只在一个地方定义，调用方引用它**。 */
  enum SystemEventCode : uint8_t {
    SYS_EV_BOOT          = 1,
    SYS_EV_SLEEP         = 2,
    SYS_EV_WAKE          = 3,
    SYS_EV_CHARGE_START  = 4,
    SYS_EV_CHARGE_STOP   = 5,
    SYS_EV_LOW_BATTERY   = 6
  };

  /** MIG(ML-0273)：动作名表。**下标即 `ActionCode`**，与传感器表同理 ——
   *  错位不会报错，只会让"点灯"变成"静音"。契约测试需要并排断言。 */
  static const char* const* action_names_all();
  static int action_names_count();

  /* v0.8.82：**触发类型名表**（下标即 `TriggerType`）。
   *
   * 🔴 为什么需要**枚举**接口，而不只是 `trigger_name(t)`：
   *    后者只能"给一个枚举值、拿一个名字"，**无法回答"一共有哪些"**。
   *    而"提示词是否漏了某个触发类型"这个问题的形状正是**枚举** ——
   *    只能拿一张表逐名比对。
   *
   *    ⚠️ 此前它**没有**这个接口，于是 T55 对触发类型只能**间接**守住
   *      （"提示词里必须出现 + 条数 == 5"），而不是逐名镜像。
   *      补上它之后，"新加一种触发类型而忘了写进提示词"才会红。
   *
   *    与 `SYS_EVENT_NAMES` 同理：**下标与枚举必须逐项对齐**，
   *    对齐错位不会报错，只会让规则注册到错误的触发类型上。 */
  static const char* const* trigger_names_all();
  static int trigger_names_count();

  /* ---------------- 运行时数据结构 ---------------- */
  struct Action {
    ActionCode code;
    int32_t a[4];                 /* 打包参数: color 压成 0xRRGGBB, 枚举压成 int */
    char text[MAX_TEXT_LEN];      /* ui_text 文案 / timer 名 */
  };

  struct Rule {
    char id[MAX_ID_LEN];
    uint16_t priority;
    bool enabled;
    TriggerType trigger;
    uint8_t key;                  /* KEY1..4 => 1..4; 触摸区域 */
    KeyMode mode;
    CmpOp cmp;
    SensorId sensor;              /* 仅 SENSOR_THRESHOLD 用 */
    int32_t value;                /* 阈值 / 系统事件码 / 定时匹配值 */
    uint8_t action_count;
    uint16_t action_start;        /* 动作池起始下标 */
  };

  struct RuleSet {
    uint16_t rule_count = 0;
    uint16_t action_count = 0;
    Rule rules[MAX_RULES];
    Action actions[MAX_ACTIONS];
    /* MIG(ML-0278)：`SENSOR_THRESHOLD` 的**边沿状态**（每条规则 1 位）。
     *
     * 为什么不放在 `Rule` 里：`RuleSet` 是一个 static 缓冲区，`Rule` 已经不小，
     * 64 条各加字段是白花内存；用位图只占 8 字节。
     *
     * 为什么必须有它：传感器阈值是**水平**判据（温度 > 30）。若每轮读数都触发，
     * 条件成立期间会**每秒触发十几次**（主循环 100ms），用户看到"灯一直在闪"，
     * 而不是"超过 30 度时闪一下"。正确语义是**只在跨越阈值的那一刻**触发，
     * 于是必须记住"上轮是否为真"。 */
    uint8_t  last_true[(MAX_RULES + 7) / 8] = {0};

    bool was_true(uint16_t i) const {
      return i < MAX_RULES && (last_true[i >> 3] & (uint8_t)(1u << (i & 7))) != 0;
    }
    void set_true(uint16_t i, bool v) {
      if (i >= MAX_RULES) return;
      const uint8_t bit = (uint8_t)(1u << (i & 7));
      if (v) last_true[i >> 3] |= bit;
      else   last_true[i >> 3] &= (uint8_t)~bit;
    }
  };

  /* ---------------- 事件输入 ---------------- */
  struct Event {
    TriggerType type;
    uint8_t key = 0;              /* KEY1..4 => 1..4; 触摸区域 */
    KeyMode mode = KeyMode::SINGLE;
    SensorId sensor = SensorId::TEMPERATURE;
    int32_t value = 0;
  };

  struct DispatchResult { bool matched = false; bool ok = true; int code = 0; };

  explicit IoRuleEngine(HardwareHal& hal) : hal_(&hal) {}

  void bind(HardwareHal& hal) { hal_ = &hal; }

  /* 装载: 校验 + 解析 + 原子换装。失败则现有规则集保持不变。 */
  bool load(const char* json, size_t len, char* err, size_t err_len);

  /* 事件分发: 所有匹配且 enabled 的规则按 (priority 降序, index 升序) 执行;
   * 单条规则内动作顺序执行, 首个失败即停该规则。 */
  DispatchResult dispatch(const Event& ev);

  /* ==========================================================================
   * MIG(ML-0278)：**传感器阈值求值**（边沿触发）
   *
   * 为什么需要单独一个方法：`SENSOR_THRESHOLD` 此前**从来没有被派发过** ——
   * 引擎里有名字表、提示词也列着，而驱动侧零调用，规则永远是死的。
   *
   * 但**不能照抄系统事件**（记录跳变后 dispatch）：系统事件天生是**边沿**
   * （充上电），而传感器阈值是**水平**（温度 > 30）。若每轮读数都派发，
   * 条件成立期间会每秒触发十几次 —— 用户看到"灯一直在闪"。
   *
   * 所以本方法做**上升沿检测**：条件由假变真时触发一次，之后保持为真**不再触发**，
   * 直到它变回假、再次跨过阈值。
   *
   * ⚠️ **比"上升沿"更精确的一点**：当某个**传感器**的读数发生变化时，
   *    本方法会派发一个携带新值的事件，让**所有**读这个传感器的规则各自用
   *    自己的 `cmp` 重新判定边沿。这样"温度 > 30"与"温度 < 10"两条规则
   *    都能正确工作 —— 若只挑"刚变为真的那条规则"去触发，另一条就永远收不到。
   *
   * @param sensors 要看的传感器列表（去重后逐个读一次）
   * @param n       列表长度
   * @param max_fire 本轮最多触发多少条规则（防止一次求值把动作池打满）
   * @return 实际触发的规则数
   *
   * 调用时机由调用方决定（建议与传感器/内务轮询同频）。**没有节流**：
   * 边沿语义本身就保证了"条件持续成立时只触发一次"，无需再做时间节流。
   * ========================================================================== */
  int evaluate_sensors(const SensorId* sensors, int n, int max_fire = 8);

  int rule_count() const { return current_->rule_count; }
  bool set_enabled(const char* id, bool en);
  void to_json(JsonDocument& out) const;      /* 导出当前规则集 (供 UI/审计) */

  static const char* action_name(ActionCode c);
  static const char* trigger_name(TriggerType t);

private:
  HardwareHal* hal_;
  RuleSet buf_[2];
  RuleSet* current_ = &buf_[0];
  RuleSet* staging_ = &buf_[1];

  bool parse_rule(JsonObjectConst r, Rule& out, Action* pool, uint16_t& used,
                  char* err, size_t err_len);
  bool parse_action(JsonObjectConst a, Action& out, char* err, size_t err_len);
  bool match(const Rule& r, const Event& ev) const;
  bool exec(const Action& a) const;
  static bool cmp_true(CmpOp op, int32_t lhs, int32_t rhs);
  static bool pack_rgb(JsonArrayConst rgb, int32_t* out);
};

/* 全局实例 (默认 NullHal, 由 main 在启动时 bind 真实 HAL) */
extern IoRuleEngine io_engine;

#endif /* IO_ENGINE_H */
