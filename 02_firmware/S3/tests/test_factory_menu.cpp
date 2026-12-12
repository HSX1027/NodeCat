/**
 * @file test_factory_menu.cpp
 * @brief 实机内建到货自检菜单宿主机单元测试（T85）。
 */
#include <cstdio>
#include <cstring>
#include "factory_menu.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* msg) {
  if (c) { ++g_pass; printf("  PASS %s\n", msg); }
  else   { ++g_fail; printf("  FAIL %s\n", msg); }
}

int main() {
  printf("=== T85 factory_menu 单元测试 ===\n");

  /* 1. 开机按键触发判定 */
  check(!factory_should_enter_on_boot(false, 2000), "未按 KEY4 -> 不进工厂菜单");
  check(!factory_should_enter_on_boot(true, 1499),  "按住 1499ms < 1500ms -> 不进工厂菜单");
  check(factory_should_enter_on_boot(true, 1500),   "按住 1500ms -> 进入工厂菜单");

  /* 2. 全通过状态排版与颜色校验 */
  factory_status_t st = {};
  st.i2c_cst820 = true;
  st.i2c_tca9534 = true;
  st.i2c_tg28 = true;
  st.i2c_es7210 = true;
  st.pico_hspi_ok = true;
  st.pico_sensors_ok = true;
  st.flash_mb = 32;
  st.psram_kb = 8192;
  st.sdcard_mb = 16384;
  st.charging_status = 1;
  st.pwroff_disabled = true;
  st.touch_x = 205;
  st.touch_y = 251;
  st.key_mask = 0x05;
  st.mic_peak = 1234;
  st.wifi_state = 2;
  st.ble_status = 2;
  st.usb_routed_to_pico = false;

  factory_menu_view_t v = {};
  factory_menu_format(&st, &v);
  check(v.count == FACTORY_MENU_ROWS, "生成 8 行自检视图");
  check(strstr(v.line[1], "4/4") != nullptr, "S3 I2C 4/4 在位");
  check(strstr(v.line[2], "HSPI=OK") != nullptr, "PICO HSPI=OK");
  check(strstr(v.line[3], "FL=32M") != nullptr, "32MB Flash 显示正确");
  check(strstr(v.line[4], "GUARD=SAFE") != nullptr, "长按关机保护显示 SAFE");
  check(strstr(v.line[6], "S3_NATIVE") != nullptr, "默认 USB 路由为 S3_NATIVE");

  /* 3. 每一行都在 410×502 面板内且不重叠 */
  bool all_fit = true;
  bool no_overlap = true;
  for (int i = 0; i < v.count; ++i) {
    int w = ui_render_text_width_scaled(v.line[i], 2);
    if (w > UI_W || v.row_y[i] < 0 || v.row_y[i] + 14 > UI_H) all_fit = false;
    if (i > 0 && v.row_y[i] < v.row_y[i - 1] + 14) no_overlap = false;
  }
  check(all_fit, "所有自检行宽度与纵向位置均在 410x502 面板内");
  check(no_overlap, "相邻自检行无纵向重叠");

  /* 4. 切换 USB 到 PICO 烧录态显示 */
  st.usb_routed_to_pico = true;
  factory_menu_format(&st, &v);
  check(strstr(v.line[6], "PICO_CH340") != nullptr, "PICO 烧录模式显示 PICO_CH340");

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
