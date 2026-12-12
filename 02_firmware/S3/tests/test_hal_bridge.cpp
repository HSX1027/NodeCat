/**
 * @file test_hal_bridge.cpp
 * @brief S3 设备桥的**派发与转发**（T77）—— 首个覆盖 `hal_bridge.cpp` 的宿主套件。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 这一套件同时**更正了我在 v0.10.2 下的结论**
 * ══════════════════════════════════════════════════════════════════════════
 * v0.10.2 我试过给 `hal_bridge.cpp` 做宿主测试，结论是"不实际"，
 * 理由是链接它会牵连 `cpet_app_glue.cpp`，进而牵连大半个应用。
 * **那个结论对【胶水】是对的，对【桥】是错的。**
 *
 * 第 18 轮重新实测：在 v0.10.2 之后建好的 stub 之上，
 * `hal_bridge.cpp` **宿主编译 0 错误**，链接**只剩 6 个符号** ——
 * 而它们**全都是测试可以正当替身的边界**：
 * `hspi_transact`（总线）· `hspi_write_io_json` · `hspi_write_hid_json`（动作/HID 通道）·
 * `Serial`（日志）· `cpet_presence`（在场状态，归胶水所有）。
 *
 * ⇒ **"无法隔离"是"把胶水也算进去"的产物，不是桥自身的性质。**
 *    这一条已写进 `bridge_stub.cpp` 的注释，免得下次再得出同样的错结论。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 本套件测什么、不测什么
 * ══════════════════════════════════════════════════════════════════════════
 * ✅ **测**：桥**自己怎么决定** —— 传感器/输入派发、动作转发的 JSON 内容与参数、
 *    边界与非法输入。
 * ❌ **不测**：任何硬件是否真的响应。这些 stub **不实现总线、存储或音频**，
 *    所以没有一条断言能告诉你灯亮了、PCM 出声了。
 *
 * ⚠️ 这一层此前**从未有过断言**，而它的失败方式是"**发出去的 JSON 悄悄不对**"——
 *    不崩、不报错，只是外设行为与预期不符。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>

#include "cpet_host_platform.h"
#include "cpet_compat.h"

CpetSerial Serial;                       /* 按契约由**测试 TU**提供 */

#include "hardware_hal.h"

/* 替身记录（见 bridge_stub.cpp） */
extern std::string g_stub_last_io_json;
extern std::string g_stub_last_hid_json;
extern std::string g_stub_last_txn_payload;
extern int g_stub_io_json_calls;
extern int g_stub_hid_json_calls;
extern int g_stub_txn_calls;
/* 由 hal_stub.cpp 记录 */
#include "hal_s3.h"
extern int g_stub_backlight_level;
extern int g_stub_vibrate_ms;

extern "C" HardwareHal* cpet_hal(void);
extern "C" void cpet_on_key_gesture(uint8_t key_index, int gesture_code) {
  (void)key_index; (void)gesture_code;
}
extern "C" void cpet_on_touch_gesture(int ev_code, int tx, int ty, int gesture_code) {
  (void)ev_code; (void)tx; (void)ty; (void)gesture_code;
}

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static void reset_stubs() {
  g_stub_last_io_json.clear();
  g_stub_last_hid_json.clear();
  g_stub_last_txn_payload.clear();
  g_stub_io_json_calls = g_stub_hid_json_calls = g_stub_txn_calls = 0;
}

int main() {
  printf("========================================\n");
  printf("  T77 hal_bridge 派发与转发\n");
  printf("========================================\n");

  HardwareHal* h = cpet_hal();
  printf("\n[0] 单例可达\n");
  check(h != nullptr, "**cpet_hal() 非空**（桥可被宿主驱动）");

  /* ---- 1. 传感器派发（v0.10.8 抽出的映射表经桥走到这里）---- */
  printf("\n[1] sensor_read 经桥派发\n");
  {
    const int32_t t = h->sensor_read(SensorId::TEMPERATURE);
    const int32_t b = h->sensor_read(SensorId::BATTERY);
    const int32_t d = h->sensor_read(SensorId::TOUCH_DOWN);
    check(d == 0 || d == 1, "**TOUCH_DOWN 归一成 0/1**（不是任意非零值）");
    printf("       [info] TEMPERATURE=%d BATTERY=%d TOUCH_DOWN=%d\n", (int)t, (int)b, (int)d);
    /* ⚠️ 我第一版断言"无读数时 TEMPERATURE = 0"，**它失败了** —— 而产品是对的。
     * `life_system.h:29` 的默认值是 `temperature = 25.0f`（`battery_pct = 100`），
     * 所以 25.0 度经 ×100 定点后就是 **2500**。
     * ⇒ 正确的断言是"**读到的是 life_system 的默认值**"，而不是 0。
     *    这也顺带证明了桥确实**接通了** `cyber_pet.sense()`，而不是返回常量。 */
    check(t == 2500, "**TEMPERATURE = 2500**（= life_system.h 默认 25.0f ×100）");
    check(b == 100, "**BATTERY = 100**（= life_system.h 默认）");
    printf("       [info] 这两个值来自 life_system.h 的默认值，不是本套件注入的\n");
  }

  /* ---- 2. 只读输入 ---- */
  printf("\n[2] input_read\n");
  {
    const int32_t k1 = h->input_read(InputSrc::KEY1);
    const int32_t tch = h->input_read(InputSrc::TOUCH);
    check(k1 == 0, "KEY1 初值 0");
    check(tch == 0 || tch == 1, "**TOUCH 归一成 0/1**");
  }

  /* ---- 3. 动作转发：JSON 是否真的发出去、内容对不对 ---- */
  printf("\n[3] 动作转发 -> hspi_write_io_json\n");
  {
    reset_stubs();
    h->led_set(0x123456);
    check(g_stub_io_json_calls >= 1, "**led_set 真的发了一条 JSON**（不是空实现）");
    printf("       [info] io_json = %s\n", g_stub_last_io_json.c_str());
    check(g_stub_last_io_json.find("led") != std::string::npos,
          "**JSON 里含 led**（动作名被带上）");
    check(g_stub_last_io_json.find("1193046") != std::string::npos,
          "**RGB 原样带上**（0x123456 = 1193046）");

    /* ⚠️ 我第一版断言 `ui_face` / `ui_text` 会发 JSON，**三条都失败了** ——
     * 而产品是对的。实测 `hal_bridge.cpp:338-340`：
     *
     *     void ui_page(UiPage p) override { ui_engine.set_page(p); }
     *     void ui_face(Face f) override   { ui_engine.set_face(f); }
     *     void ui_text(const char* t) override { ui_engine.set_text(t); }
     *
     * ⇒ 这三者**改的是本地画布**，由 UI 自己的推屏路径（`hal_ui_flush`）上屏，
     *    **根本不经过 HSPI**。所以"没发 JSON"是**正确行为**，不是缺陷。
     *
     * 🔴 而这条区分**值得钉住**：`led_*` / `a2dp_*` 走 **JSON → PICO**，
     *    `ui_*` / `backlight` / `vibrate` 走**本地**。
     *    把两者搞混的人会去 PICO 侧找为什么"表情没动" —— 而 PICO 从不参与。
     *    这正是本项目反复出现的"**排查方向被引到错的一侧**"。 */
    reset_stubs();
    h->ui_face(Face::HAPPY);
    /* 🔴 v0.10.48（产品规格）：`ui_face` 的契约变了。
     *
     * 原来：只改本地画布 ⇒ **0 条 JSON**。
     * 现在：情绪由**指示灯**输出（灯在 PICO 侧，必须走 JSON）+ 屏幕放**表情包**
     *       （本地画布，不走 JSON）。
     *
     * ⇒ 断言从"0 条"改成**"恰好 1 条，且必须是 led 命令"**。
     *   它守的**原意一条没丢**：**绝不许**把"脸"推给 PICO ——
     *   屏幕上根本没有脸可推。 */
    check(g_stub_io_json_calls == 1,
          "**ui_face 恰好发 1 条 JSON**（情绪 → 指示灯，灯在 PICO 侧）");
    check(g_stub_last_io_json.find("led") != std::string::npos,
          "**那条 JSON 是 led 命令**");
    check(g_stub_last_io_json.find("face") == std::string::npos,
          "**JSON 里没有 face**（屏幕不画脸，PICO 从不参与表情）");
    check(g_stub_hid_json_calls == 0, "也不走 HID 通道");

    reset_stubs();
    h->ui_text("hello");
    check(g_stub_io_json_calls == 0, "**ui_text 不发 JSON**（同上）");

    reset_stubs();
    h->ui_page(UiPage::HOME);
    check(g_stub_io_json_calls == 0, "**ui_page 不发 JSON**（同上）");
  }

  /* ---- 4. HID 走**另一条**通道 ---- */
  printf("\n[4] HID 转发 -> hspi_write_hid_json\n");
  {
    reset_stubs();
    h->hid_mouse_move(10, -5);
    check(g_stub_hid_json_calls >= 1,
          "**hid_mouse_move 走 HID 通道**（不是 io 通道）");
    check(g_stub_io_json_calls == 0, "**没有串到 io 通道**");
    printf("       [info] hid_json = %s\n", g_stub_last_hid_json.c_str());
    check(g_stub_last_hid_json.find("10") != std::string::npos &&
          g_stub_last_hid_json.find("-5") != std::string::npos,
          "**两个轴的参数都带上了**");

    reset_stubs();
    h->hid_keyboard(0x04, 1);
    check(g_stub_hid_json_calls >= 1, "hid_keyboard 走 HID 通道");
    check(g_stub_io_json_calls == 0, "同样没串到 io 通道");
  }

  /* ---- 5. 背光 / 震动：走**本地**驱动，不走 JSON ---- */
  printf("\n[5] 背光与震动走本地驱动\n");
  {
    reset_stubs();
    g_stub_backlight_level = -1;
    h->backlight(40);
    check(g_stub_backlight_level == 40,
          "**backlight 直接落到 hal_s3**（不是发 JSON 给 PICO）");
    check(g_stub_io_json_calls == 0, "确实没发 JSON");

    reset_stubs();
    g_stub_vibrate_ms = -1;
    h->vibrate(250);
    check(g_stub_vibrate_ms == 250, "**vibrate 落到本地驱动**，毫秒数原样");
    check(g_stub_io_json_calls == 0, "没发 JSON");

    reset_stubs();
    g_stub_vibrate_pattern = -1;
    g_stub_vibrate_level = -1;
    h->vibrate_set_level(0);
    check(g_stub_vibrate_level == 0, "vibrate_set_level(0) 落到本地驱动");
    h->vibrate_set_level(9);
    check(g_stub_vibrate_level == 2, "vibrate_set_level 越界钳位到 2(strong)");
    h->vibrate_pattern(2, 1);
    check(g_stub_vibrate_pattern == 2 && g_stub_vibrate_level == 1,
          "**vibrate_pattern 落到本地驱动**，pattern 与离散档位传递");
    h->vibrate_pattern(1, 0);
    check(g_stub_vibrate_level == 0, "vibrate_pattern 支持 soft(0)");
    h->vibrate_pattern(3, 99);
    check(g_stub_vibrate_level == 2, "vibrate_pattern 越界档位钳位到 2(strong)");
    check(g_stub_io_json_calls == 0, "vibrate_pattern 不发 HSPI JSON");
  }

  /* ---- 6. 🔴 beep 的真实语义：**振动，不是声音** ---- */
  printf("\n[6] beep 的真实语义（承重）\n");
  {
    reset_stubs();
    g_stub_vibrate_ms = -1;
    h->beep(1000, 300);
    /* 本板**没有扬声器** —— beep(freq,ms) 的实现是 (void)freq_ms; vibrate(ms) */
    check(g_stub_vibrate_ms == 300,
          "**beep(1000,300) -> 振动 300 ms**（不是发声；本板无扬声器）");
    check(g_stub_io_json_calls == 0, "也没有绕道发 JSON 去让 PICO 发声");
    printf("       [info] beep 之后 stub 记录到的振动时长 = %d ms\n", g_stub_vibrate_ms);
  }

  /* ---- 7. 充电状态 ---- */
  printf("\n[7] charging_status\n");
  {
    const uint8_t c = h->charging_status();
    check((c & ~0x03u) == 0, "**只返回低两位**（bit0=充电中 bit1=已充满）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
