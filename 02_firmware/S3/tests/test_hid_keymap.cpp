/**
 * @file test_hid_keymap.cpp
 * @brief HID 键盘映射与报告维护的宿主机单元测试（**纯逻辑，无需蓝牙**）。
 *
 * 为什么需要这组用例：HID 键盘报告不是"按下/松开事件"，而是
 * **一个 6 字节的"当前按下键位数组"**。于是错误的表现形式是：
 *   · 松开时清错槽位   -> **某个键卡住不放**（用户只能拔电池）
 *   · 按下时找错空槽   -> 两个键抢同一个槽，其中一个永远不出现
 *   · 带修饰位的键码没拆开 -> 打出来是错的字符（例如想打大写却出小写）
 *   · 六个槽满了不拒绝 -> 报告超长或覆盖已有键
 * 这些现象在真机上都要靠"手动敲键盘观察"才能发现，而且难以复现。
 *
 * 本文件测的正是"槽位与修饰位"这套纯数组逻辑；剩下只有
 * `esp_hidd_dev_input_set` 那一次外设调用需要真机（见 hid_keymap.h）。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include "hid_keymap.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("=== hid_keymap 单元测试（HID 键盘报告）===\n\n");
  uint8_t rep[HID_KEYBOARD_REPORT_LEN];

  /* ---- 1. ASCII -> usage/mod ---- */
  printf("[1] ASCII 映射\n");
  {
    uint8_t u = 0, m = 0;
    check(hid_keymap_from_ascii('a', &u, &m) && u == HID_KEY_A && m == 0,
          "'a' -> usage 0x04，无修饰");
    check(hid_keymap_from_ascii('z', &u, &m) && u == HID_KEY_Z && m == 0, "'z' -> 0x1D");
    /* 大写必须带 Shift，否则打出来是小写 —— 最常见的"能打字但大小写不对" */
    check(hid_keymap_from_ascii('A', &u, &m) && u == HID_KEY_A && m == HID_MOD_LSHIFT,
          "'A' -> 同一个 usage 但带 LSHIFT");
    check(hid_keymap_from_ascii('Z', &u, &m) && u == HID_KEY_Z && m == HID_MOD_LSHIFT,
          "'Z' 带 LSHIFT");

    check(hid_keymap_from_ascii('1', &u, &m) && u == HID_KEY_1 && m == 0, "'1' -> 0x1E");
    check(hid_keymap_from_ascii('0', &u, &m) && u == HID_KEY_0 && m == 0, "'0' -> 0x27");
    check(hid_keymap_from_ascii(' ', &u, &m) && u == HID_KEY_SPACE, "空格");
    check(hid_keymap_from_ascii('\n', &u, &m) && u == HID_KEY_ENTER, "换行 -> Enter");
    check(!hid_keymap_from_ascii((char)0x01, &u, &m), "控制字符不可映射（明确拒绝）");
  }

  /* ---- 2. 每个数字键上的 Shift 符号必须指向**正确**的数字键 ----
   * 这条是写实现时真实犯过的错：把 ! @ # $ % 全映射成了 HID_KEY_1，
   * 于是打 "!" 出来是对的、打 "#" 也出来 "!"。表驱动之后逐条断言。 */
  printf("\n[2] Shift 符号指向正确的数字键\n");
  {
    const struct { char ch; uint8_t want; } digits[] = {
      {'!', HID_KEY_1}, {'@', HID_KEY_2}, {'#', HID_KEY_3}, {'$', HID_KEY_4},
      {'%', HID_KEY_5}, {'^', HID_KEY_6}, {'&', HID_KEY_7}, {'*', HID_KEY_8},
      {'(', HID_KEY_9}, {')', HID_KEY_0},
    };
    bool all_ok = true;
    for (size_t i = 0; i < sizeof(digits) / sizeof(digits[0]); ++i) {
      uint8_t u = 0, m = 0;
      if (!hid_keymap_from_ascii(digits[i].ch, &u, &m) ||
          u != digits[i].want || m != HID_MOD_LSHIFT) {
        printf("      [diag] '%c' -> usage 0x%02X mod 0x%02X（期望 0x%02X + Shift）\n",
               digits[i].ch, u, m, digits[i].want);
        all_ok = false;
      }
    }
    check(all_ok, "! @ # $ % ^ & * ( ) 各自指向 1..9,0 且带 Shift");

    uint8_t u = 0, m = 0;
    check(hid_keymap_from_ascii('_', &u, &m) && u == HID_KEY_MINUS && m == HID_MOD_LSHIFT,
          "'_' -> MINUS + Shift");
    check(hid_keymap_from_ascii('-', &u, &m) && u == HID_KEY_MINUS && m == 0,
          "'-' -> MINUS 无 Shift（同键不同修饰）");
    check(hid_keymap_from_ascii('?', &u, &m) && u == HID_KEY_SLASH && m == HID_MOD_LSHIFT,
          "'?' -> SLASH + Shift");
  }

  /* ---- 3. 报告维护：找槽 / 占槽 / 重复按 ---- */
  printf("\n[3] 槽位维护\n");
  {
    hid_keyboard_clear(rep);
    check(hid_keyboard_is_idle(rep), "清空后为空闲");
    check(hid_keyboard_find(rep, HID_KEY_A) == -1, "空报告里找不到 A");

    check(hid_keyboard_add(rep, HID_KEY_A) == 0, "加入 A 成功");
    check(hid_keyboard_find(rep, HID_KEY_A) == 0, "A 落在槽 0");
    check(!hid_keyboard_is_idle(rep), "有键按下时非空闲");

    /* 重复按下同一个键：不该占第二个槽 */
    check(hid_keyboard_add(rep, HID_KEY_A) == 0, "重复按 A 返回成功");
    check(hid_keyboard_find(rep, HID_KEY_B) == -1, "重复按 A 不会占用槽 1");
    check(rep[2 + 1] == HID_KEY_NONE, "槽 1 仍为空");

    check(hid_keyboard_add(rep, HID_KEY_B) == 0 && hid_keyboard_find(rep, HID_KEY_B) == 1,
          "B 落在槽 1");
  }

  /* ---- 4. 松开必须清**对应的**槽位（否则键会卡住）---- */
  printf("\n[4] 松开清对应槽位（不卡键）\n");
  {
    hid_keyboard_clear(rep);
    hid_keyboard_add(rep, HID_KEY_A);
    hid_keyboard_add(rep, HID_KEY_B);
    hid_keyboard_add(rep, HID_KEY_C);
    check(hid_keyboard_remove(rep, HID_KEY_B) == 1, "移除 B 返回 1");
    check(hid_keyboard_find(rep, HID_KEY_B) == -1, "B 已不在报告里");
    /* A 与 C 必须**原地不动** —— 清错槽位就是"B 松开了结果 C 卡住" */
    check(hid_keyboard_find(rep, HID_KEY_A) == 0, "A 仍在槽 0（未被误清）");
    check(hid_keyboard_find(rep, HID_KEY_C) == 2, "C 仍在槽 2（未被误清）");
    check(hid_keyboard_remove(rep, HID_KEY_B) == 0, "重复移除返回 0（幂等）");
  }

  /* ---- 5. 六槽上限：第七个键必须明确拒绝，而不是覆盖 ---- */
  printf("\n[5] 六槽上限\n");
  {
    hid_keyboard_clear(rep);
    const uint8_t keys[7] = {HID_KEY_A, HID_KEY_B, HID_KEY_C, HID_KEY_D,
                             HID_KEY_E, HID_KEY_F, HID_KEY_Z};
    for (int i = 0; i < 6; ++i) check(hid_keyboard_add(rep, keys[i]) == 0, "前六个键可加入");
    check(hid_keyboard_add(rep, keys[6]) == -1, "第七个键被拒绝（协议上限）");
    /* 拒绝之后前六个必须原样保留 */
    bool intact = true;
    for (int i = 0; i < 6; ++i) if (hid_keyboard_find(rep, keys[i]) != i) intact = false;
    check(intact, "拒绝第七个键时前六个未被打乱");
  }

  /* ---- 6. apply：按下/松开与修饰位 ---- */
  printf("\n[6] apply（按下/松开 + 修饰位）\n");
  {
    hid_keyboard_clear(rep);
    /* 低 8 位 = usage，高 8 位 = 修饰位 */
    const uint16_t ctrl_c = (uint16_t)((HID_MOD_LCTRL << 8) | HID_KEY_C);
    check(hid_keyboard_apply(rep, ctrl_c, 1) == 0, "Ctrl+C 按下成功");
    check(rep[0] == HID_MOD_LCTRL, "修饰字节置为 LCTRL");
    check(hid_keyboard_find(rep, HID_KEY_C) == 0, "C 在槽 0");

    check(hid_keyboard_apply(rep, ctrl_c, 0) == 0, "Ctrl+C 松开成功");
    check(rep[0] == 0, "修饰字节被清");
    check(hid_keyboard_is_idle(rep), "松开后报告回到空闲");

    /* 只松 Ctrl 而 C 还按着：C 必须留下，修饰清掉 */
    hid_keyboard_clear(rep);
    hid_keyboard_apply(rep, ctrl_c, 1);
    check(hid_keyboard_apply(rep, (uint16_t)(HID_MOD_LCTRL << 8), 0) == -1,
          "usage=0 的松开被拒绝（无效键码）");
    check(rep[0] == HID_MOD_LCTRL && hid_keyboard_find(rep, HID_KEY_C) == 0,
          "被拒绝时有状态不变（不会误清）");

    /* 非法 usage：明确返回 -1，不发一个 0 出去 */
    check(hid_keyboard_apply(rep, 0x0000, 1) == -1, "usage=0 的按下被拒绝");
  }

  /* ---- 7. 空指针安全 ---- */
  printf("\n[7] 边界\n");
  {
    check(hid_keyboard_find(nullptr, HID_KEY_A) == -1, "find 空指针安全");
    check(hid_keyboard_add(nullptr, HID_KEY_A) == -1, "add 空指针安全");
    check(hid_keyboard_remove(nullptr, HID_KEY_A) == 0, "remove 空指针安全");
    check(hid_keyboard_apply(nullptr, HID_KEY_A, 1) == -1, "apply 空指针安全");
    check(hid_keyboard_is_idle(nullptr) == 1, "is_idle 空指针视为空闲");
    hid_keyboard_clear(nullptr);
    uint8_t u = 0, m = 0;
    check(!hid_keymap_from_ascii('a', nullptr, &m), "from_ascii 空指针安全");
    check(!hid_keymap_from_ascii('a', &u, nullptr), "from_ascii 空 mod 安全");
  }

  /* ---- 8. 修饰位是"或"上去的，多个修饰可叠加 ---- */
  printf("\n[8] 多修饰叠加\n");
  {
    hid_keyboard_clear(rep);
    const uint16_t ctrl_shift_a =
      (uint16_t)(((HID_MOD_LCTRL | HID_MOD_LSHIFT) << 8) | HID_KEY_A);
    check(hid_keyboard_apply(rep, ctrl_shift_a, 1) == 0, "Ctrl+Shift+A 按下");
    check(rep[0] == (HID_MOD_LCTRL | HID_MOD_LSHIFT), "两个修饰位都在");
    check(hid_keyboard_apply(rep, ctrl_shift_a, 0) == 0, "Ctrl+Shift+A 松开");
    check(rep[0] == 0 && hid_keyboard_is_idle(rep), "松开后修饰位与键位都清空");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
