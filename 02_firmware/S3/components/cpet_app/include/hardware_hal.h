#ifndef HARDWARE_HAL_H
#define HARDWARE_HAL_H

/**
 * @file hardware_hal.h
 * @brief 统一硬件抽象层 (HAL) —— v1 规则动作 与 v2 DSL IO 指令共享的唯一能力面。
 *
 * 设计意图 (安全/扩展性红线):
 *  1. AI 产物 (规则 JSON / DSL 字节码) 只能落到这组方法上, 没有任何绕过的路径;
 *  2. "人格不可编辑" = 本接口里**不存在**写 persona/关系记忆/生命体征的方法;
 *  3. 新增硬件能力 = 扩枚举 + 加虚方法 + 在 io_engine/sandbox_vm 注册名字, 不改核心;
 *  4. 本头文件只依赖 <stdint.h>, 可脱离 Arduino 在宿主机做单元测试。
 */

#include <stdint.h>

/* 动作能力码 (v1 动作名 与 v2 DSL IO opcode 共用的索引) */
enum class ActionCode : uint8_t {
  LED_SET = 0,
  LED_FLASH,
  LED_PULSE,
  BEEP,
  UI_PAGE,
  UI_FACE,
  UI_TEXT,
  A2DP_MUTE,
  A2DP_VOLUME,
  MP3_CONTROL,
  BACKLIGHT,
  TIMER_SET,
  SYSTEM,
  /* MIG(ML-0273)：HID 动作（**追加在末尾**，保持既有编号不变）。
   *
   * 只加这两个，因为规则引擎是**纯事件驱动**的：一次事件 → 跑一遍 then → 结束，
   * 引擎里**没有任何"松开"的时机**（连触摸都只在 DOWN 时派发事件）。
   * 所以：
   *   · `hid_click` 是**自终止**的（pico 侧按下再抬起）⇒ 可以安全映射成一次性动作；
   *   · `hid_move` 是**相对位移**，发一次移动一段 ⇒ 也是自终止的；
   *   · 🔴 `hid_key`（键盘键）**故意没加** —— 它需要按下与松开两半，
   *     在这个模型里塞进去只会出现"按键按下后再也不抬起"的卡键。
   *     它需要的不是扩枚举，而是一个**"松开"触发器**（见 ML-0273 记录）。 */
  HID_CLICK,
  HID_MOVE,
  COUNT
};

enum class UiPage : uint8_t { HOME = 0, WATCH, ENV, ALBUM, MP3, FACE };
enum class Face : uint8_t { HAPPY = 0, SAD, TIRED, ANGRY, SLEEP, IDLE };
enum class Mp3Cmd : uint8_t { STOP = 0, PLAY, PAUSE, NEXT, PREV };
enum class SystemAction : uint8_t { DEEP_SLEEP = 0 };
enum class SensorId : uint8_t {
  TEMPERATURE = 0, PRESSURE, HUMIDITY, IMU_SHAKE, BATTERY, STEPS,
  GYRO_X, GYRO_Y, GYRO_Z,   /* 角速度 (milli-dps) */
  ACCEL_X, ACCEL_Y, ACCEL_Z,/* 加速度 (milli-g) */
  /* 🔴 以下为**追加**项 —— 必须排在末尾，保持既有编号不变，
   *    否则已发布的 DSL 程序里写死的 sensor(id) 数字会全部错位。*/
  TOUCH_X, TOUCH_Y,         /* 触摸坐标（面板原始值 0~4095）*/
  TOUCH_DOWN                /* 0/1 = 当前是否有触摸 */
};
enum class InputSrc : uint8_t { KEY1 = 0, KEY2, KEY3, KEY4, TOUCH };

/* MIG(ML-0292)：`meme_show()` 失败原因的细分码。
 *
 * ⚠️ **定义在类外，而不是 HardwareHal 里** —— `sandbox_vm.cpp` 要用它把
 *    "内容缺口"与"部署缺口"分开（见 sandbox_vm.h 里两个 fault 的说明），
 *    而那里没有 HardwareHal 的实例作用域。
 *
 * ⚠️ 取值与 `meme_render.h` 的 `meme_show_status_t` 一一对应，由
 *    `hal_bridge.cpp` 的 `static_assert` 钉住（那里两个头文件都可见）——
 *    HAL 保持不依赖表情库，而漂移仍会在**编译期**暴露。 */
enum {
  MEME_SHOW_STATUS_OK                  = 0,
  MEME_SHOW_STATUS_ERR_NO_CANDIDATE    = 1,
  MEME_SHOW_STATUS_ERR_NO_PROVIDER     = 2,
  MEME_SHOW_STATUS_ERR_ALL_UNREADABLE  = 3,
  MEME_SHOW_STATUS_ERR_ALL_UNDECODABLE = 4,
  MEME_SHOW_STATUS_ERR_NO_CANVAS       = 5
};

class HardwareHal {
public:
  virtual ~HardwareHal() = default;

  /* 灯 (WS2812, PICO 侧经 HSPI) */
  virtual void led_set(uint32_t rgb) = 0;
  virtual void led_flash(uint32_t rgb, uint16_t count, uint16_t period_ms) = 0;
  virtual void led_pulse(uint32_t rgb, uint16_t duration_ms) = 0;

  /* 蜂鸣 (S3 GPIO16 PWM) */
  virtual void beep(uint16_t freq_hz, uint16_t duration_ms) = 0;

  /* UI */
  virtual void ui_page(UiPage page) = 0;
  virtual void ui_face(Face face) = 0;
  virtual void ui_text(const char* text) = 0;
  virtual void ui_font_size(uint8_t scale) { (void)scale; }
  virtual void ui_screensaver(uint8_t mode) { (void)mode; }
  virtual void cv_text(uint8_t slot, const char* text) { (void)slot; (void)text; }
  virtual void cv_val(uint8_t slot, int32_t val) { (void)slot; (void)val; }
  virtual void cv_color(uint8_t slot, uint32_t rgb) { (void)slot; (void)rgb; }

  /* 音频输出 (A2DP, PICO 侧经 HSPI) */
  virtual void a2dp_mute(bool on) = 0;
  virtual void a2dp_volume(uint8_t vol) = 0;

  /* MP3 (SD 解码, S3 侧) */
  virtual void mp3_control(Mp3Cmd cmd) = 0;

  /* 背光 */
  virtual void backlight(uint8_t level) = 0;

  /* 定时器 (S3 调度, 到点发 TIMER 事件) */
  virtual void timer_set(const char* name, uint32_t seconds) = 0;

  /* 系统 */
  virtual void system_action(SystemAction a) = 0;

  /* 只读传感器/输入 (供 DSL 用) */
  virtual int32_t sensor_read(SensorId id) = 0;
  virtual int32_t input_read(InputSrc src) = 0;

  /* 充电状态（只读）：bit0=充电中 bit1=已充满。
   * v29 中由 PMIC 的 IRQ 寄存器推导（v27 的 TP4056 开漏已废）。
   * **非纯虚** —— 新增只读能力不破坏既有 HAL 实现。 */
  virtual uint8_t charging_status() { return 0; }

  /* 事件通知 (DSL NOTIFY): 只发事件, 由生命系统按自己规则解释 —— 人格边界 */
  virtual void notify(uint32_t event_id) = 0;

  /* 蓝牙 HID (鼠标/键盘, 经 PICO BLE 到电脑)。非纯虚=默认无操作, 新能力不破坏既有 HAL。
   * AI 可编程能力: 陀螺仪鼠标 = sensor(gyro) + hid_mouse_move 组合。 */
  virtual void hid_mouse_move(int16_t dx, int16_t dy) {}
  virtual void hid_mouse_click(uint8_t button) {}   /* 0=左 1=右 2=中 */
  virtual void hid_keyboard(uint8_t keycode, uint8_t press) {}

  /* ===== MIG(ML-0287)：震动 =====
   * 硬件早就有了（PMIC DLDO1，`power_vibrate` 在 power_mgr.c 里实现完整：
   * 开轨 + `esp_timer` 到期自动关轨），但它此前**零调用者** ——
   * 沙盒里没有动词，所以 AI 写不出"抖一下"。
   * 这是本项目第 10 次"能力在、而 AI 不知道"。
   *
   * ⚠️ **非纯虚**：与 `charging_status`/`hid_*` 同理，新增能力不破坏既有 HAL 实现。
   *
   * ⚠️ 这是**感觉类**能力，必须有硬上限：否则 AI 能写"一直震"，体验与功耗都不可接受。
   *    上限**不靠提示词劝**，而由上层 clamp（`sandbox_vm` 的 `VIBRATE_MS_MAX`）——
   *    提示词是约定，clamp 才是保证。
   *
   * @param duration_ms 震动时长；0 表示用设备默认值（见 power_vibrate） */
  virtual void vibrate(uint16_t duration_ms) { (void)duration_ms; }
  virtual void vibrate_set_level(uint8_t level) { (void)level; }
  virtual void vibrate_pattern(uint8_t pattern, uint8_t level) {
    (void)pattern; (void)level;
    vibrate(200);
  }

  /* ===== 媒体获取能力 MIG(ML-0180) =====
   * 让 AI 产物**也能下载内容**（"我让它下首歌/换张壁纸"）。
   *
   * 安全边界（与"AI 不能乱控硬件"同一原则，但网络更危险）：
   *   · **不暴露任意文件写入**：只给"取一个媒体"这一个动词；
   *   · 类型必须来自 {image, music, text} 枚举 ⇒ 落盘目录与扩展名白名单
   *     由 media_download_core 强制（AI 无法指定任意路径）；
   *   · 上限/剩余空间/原子落盘同样由 media_store 强制；
   *   · 实现方（hal_bridge）负责把 deadline 转成实际超时，避免阻塞主循环过久。
   *
   * 非纯虚=默认不支持，新增能力不破坏既有 HAL 实现与既有 DSL 程序的编号。
   * @param url     http/https URL
   * @param type    0=image 1=music 2=text（与 media_store 的 media_type_t 对齐）
   * @param name_hint 文件名建议（会被清洗）；可为空
   * @return true = 已受理（不保证下载完成，异步或同步由实现方决定） */
  virtual bool media_fetch(const char* url, uint8_t type, const char* name_hint) {
    (void)url; (void)type; (void)name_hint;
    return false;
  }

  /* ── MIG(ML-0292)：显示一张表情/梗图 ──────────────────────────────────
   *
   * 为什么参数是**纯数字**而不是 `meme_mood_t` / 位掩码类型：
   *   · 本头文件是整个 HAL 的地基，**不该依赖表情库的枚举**；
   *   · 名字→索引/掩码的解析在**编译期**由 DSL 编译器用表情库完成，
   *     所以到这里只剩数字，HAL 不需要知道"funny 是哪一位"。
   *
   * 为什么默认返回"不支持"（非纯虚）：与 `media_fetch` 同一理由 ——
   *   新增能力不破坏既有 HAL 实现与既有 DSL 程序的编号。
   *   而没有实现的设备上，AI 程序会拿到明确的 `FAULT_NO_PROVIDER`，
   *   而不是一次静默的空操作。
   *
   * @param mode        0 = 按情绪显示一张（扩展位：以后按 id 显示时不必改签名）
   * @param mood        `meme_mood_t` 的索引（0..7）
   * @param tag_mask    标签位掩码（0 = 不限）
   * @param builtin_only 1 = 只要内置（没网时用）
   * @param out_status  **失败原因的细分**（可传 nullptr）。见下面的说明。
   * @return 1 = 已显示；0 = 未显示（原因见 `out_status`）
   *
   * 🔴 **v0.8.63：为什么要多一个 `out_status`。**
   *
   * 原来只有 `0/1`，于是 `sandbox_vm` 把**所有**失败都报成 `FAULT_NO_MATCH`
   * （内容缺口）。但"取不到字节"/"解不开"根本不是内容缺口 ——
   * 它们是**部署缺口**，按本头文件自己的分类应报 `FAULT_NO_PROVIDER`。
   *
   * 后果很具体：一个完全正确的 AI 程序发不出图时，日志说"该情绪下没有匹配的图"，
   * 用户于是去**补素材**；而真正的原因可能是**卡没插**或**文件坏了**。
   * 方向被指反了，且没有任何地方会露出来。
   *
   * ⚠️ 只加参数、不改默认返回值：既有 HAL 实现仍编译得过，
   *    且它们返回 0 时会得到默认的 `no_provider`（正是"没接通路"的语义）。
   *
   * ⚠️ **`out_status` 用数字而不是 `meme_show_status_t`**：
   *    理由与本函数其它参数用数字一样 —— 本头文件是整个 HAL 的地基，
   *    **不该依赖表情库/渲染层的枚举**。两套取值的对应关系由
   *    `hal_bridge.cpp` 里的 `static_assert` 钉住（在那里两个头文件都可见），
   *    所以"两边悄悄漂开"会在**编译期**被抓住。
   */
  virtual int meme_show(int mode, int mood, uint16_t tag_mask, int builtin_only,
                        int* out_status = nullptr) {
    (void)mode; (void)mood; (void)tag_mask; (void)builtin_only;
    if (out_status) *out_status = MEME_SHOW_STATUS_ERR_NO_PROVIDER;
    return 0;
  }
};

/* 空实现: 测试/无硬件占位 */
class NullHal : public HardwareHal {
public:
  void led_set(uint32_t) override {}
  void led_flash(uint32_t, uint16_t, uint16_t) override {}
  void led_pulse(uint32_t, uint16_t) override {}
  void beep(uint16_t, uint16_t) override {}
  void ui_page(UiPage) override {}
  void ui_face(Face) override {}
  void ui_text(const char*) override {}
  void ui_font_size(uint8_t) override {}
  void ui_screensaver(uint8_t) override {}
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

#endif /* HARDWARE_HAL_H */
