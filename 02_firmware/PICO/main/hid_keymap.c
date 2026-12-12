/**
 * @file hid_keymap.c
 * @brief HID 键盘映射与报告维护（纯逻辑，可宿主机单元测试）。
 */
#include "hid_keymap.h"
#include <string.h>

/* 报告布局：[0]=修饰位 [1]=保留 [2..7]=6 个 usage 槽 */
#define OFF_MOD 0
#define OFF_KEYS 2

/* 需要 Shift 的符号 -> (usage, mod)。用表而不是 switch 里的长串 if：
 * 这类映射最容易出现"抄错一个 usage"，表驱动让错误一眼可见，
 * 且测试可以逐条走过整张表。US 布局。 */
typedef struct { char ch; uint8_t usage; uint8_t mod; } AsciiMap;
static const AsciiMap kShifted[] = {
  { '!', HID_KEY_1,          HID_MOD_LSHIFT },
  { '@', HID_KEY_2,          HID_MOD_LSHIFT },
  { '#', HID_KEY_3,          HID_MOD_LSHIFT },
  { '$', HID_KEY_4,          HID_MOD_LSHIFT },
  { '%', HID_KEY_5,          HID_MOD_LSHIFT },
  { '^', HID_KEY_6,          HID_MOD_LSHIFT },
  { '&', HID_KEY_7,          HID_MOD_LSHIFT },
  { '*', HID_KEY_8,          HID_MOD_LSHIFT },
  { '(', HID_KEY_9,          HID_MOD_LSHIFT },
  { ')', HID_KEY_0,          HID_MOD_LSHIFT },
  { '_', HID_KEY_MINUS,      HID_MOD_LSHIFT },
  { '+', HID_KEY_EQUAL,      HID_MOD_LSHIFT },
  { '{', HID_KEY_LEFTBRACE,  HID_MOD_LSHIFT },
  { '}', HID_KEY_RIGHTBRACE, HID_MOD_LSHIFT },
  { '|', HID_KEY_BACKSLASH,  HID_MOD_LSHIFT },
  { ':', HID_KEY_SEMICOLON,  HID_MOD_LSHIFT },
  { '"', HID_KEY_APOSTROPHE, HID_MOD_LSHIFT },
  { '~', HID_KEY_GRAVE,      HID_MOD_LSHIFT },
  { '<', HID_KEY_COMMA,      HID_MOD_LSHIFT },
  { '>', HID_KEY_DOT,        HID_MOD_LSHIFT },
  { '?', HID_KEY_SLASH,      HID_MOD_LSHIFT },
};
/* 不需要 Shift 的符号 -> usage */
static const AsciiMap kPlain[] = {
  { ' ',  HID_KEY_SPACE,     0 },
  { '-',  HID_KEY_MINUS,     0 },
  { '=',  HID_KEY_EQUAL,     0 },
  { '[',  HID_KEY_LEFTBRACE, 0 },
  { ']',  HID_KEY_RIGHTBRACE,0 },
  { '\\', HID_KEY_BACKSLASH, 0 },
  { ';',  HID_KEY_SEMICOLON, 0 },
  { '\'', HID_KEY_APOSTROPHE,0 },
  { '`',  HID_KEY_GRAVE,     0 },
  { ',',  HID_KEY_COMMA,     0 },
  { '.',  HID_KEY_DOT,       0 },
  { '/',  HID_KEY_SLASH,     0 },
};

int hid_keymap_from_ascii(char ch, uint8_t* usage, uint8_t* mod) {
  if (!usage || !mod) return 0;
  *usage = HID_KEY_NONE;
  *mod = 0;

  /* 小写字母：usage 0x04..0x1D，无需修饰 */
  if (ch >= 'a' && ch <= 'z') { *usage = (uint8_t)(HID_KEY_A + (ch - 'a')); return 1; }
  /* 大写字母：同一个 usage，但**要按 Shift** —— 否则打出来是小写 */
  if (ch >= 'A' && ch <= 'Z') {
    *usage = (uint8_t)(HID_KEY_A + (ch - 'A'));
    *mod = HID_MOD_LSHIFT;
    return 1;
  }
  /* 数字行 */
  if (ch >= '1' && ch <= '9') { *usage = (uint8_t)(HID_KEY_1 + (ch - '1')); return 1; }
  if (ch == '0') { *usage = HID_KEY_0; return 1; }

  /* 控制字符与少数功能键 */
  switch (ch) {
    case '\n': case '\r': *usage = HID_KEY_ENTER; return 1;
    case '\t': *usage = HID_KEY_TAB; return 1;
    case '\b': *usage = HID_KEY_BACKSPACE; return 1;
    case 27:   *usage = HID_KEY_ESC; return 1;
    default: break;
  }

  /* 两张符号表：先查需要 Shift 的，再查不需要的 */
  for (size_t i = 0; i < sizeof(kShifted) / sizeof(kShifted[0]); ++i) {
    if (kShifted[i].ch == ch) { *usage = kShifted[i].usage; *mod = kShifted[i].mod; return 1; }
  }
  for (size_t i = 0; i < sizeof(kPlain) / sizeof(kPlain[0]); ++i) {
    if (kPlain[i].ch == ch) { *usage = kPlain[i].usage; return 1; }
  }
  return 0;   /* 不可映射：调用方应明确拒绝，而不是发一个 0 出去 */
}

int hid_keyboard_find(uint8_t* report, uint8_t usage) {
  if (!report || usage == HID_KEY_NONE) return -1;
  for (int i = 0; i < HID_KEYBOARD_MAX_KEYS; ++i) {
    if (report[OFF_KEYS + i] == usage) return i;
  }
  return -1;
}

int hid_keyboard_add(uint8_t* report, uint8_t usage) {
  if (!report || usage == HID_KEY_NONE) return -1;
  /* 已在报告里：视为成功（重复按下不该占两个槽，也不该报错） */
  if (hid_keyboard_find(report, usage) >= 0) return 0;
  for (int i = 0; i < HID_KEYBOARD_MAX_KEYS; ++i) {
    if (report[OFF_KEYS + i] == HID_KEY_NONE) { report[OFF_KEYS + i] = usage; return 0; }
  }
  return -1;   /* 六个槽全满：协议上限，明确拒绝 */
}

int hid_keyboard_remove(uint8_t* report, uint8_t usage) {
  if (!report || usage == HID_KEY_NONE) return 0;
  int idx = hid_keyboard_find(report, usage);
  if (idx < 0) return 0;
  report[OFF_KEYS + idx] = HID_KEY_NONE;
  return 1;
}

void hid_keyboard_clear(uint8_t* report) {
  if (report) memset(report, 0, HID_KEYBOARD_REPORT_LEN);
}

int hid_keyboard_is_idle(const uint8_t* report) {
  if (!report) return 1;
  for (int i = 0; i < HID_KEYBOARD_REPORT_LEN; ++i) if (report[i] != 0) return 0;
  return 1;
}

int hid_keyboard_apply(uint8_t* report, uint16_t keycode, uint8_t down) {
  if (!report) return -1;

  /* 编码约定（与 S3 的 hid_key(keycode, press) 一致）：
   *   低 8 位 = HID Usage ID，高 8 位 = 修饰位。
   * 这样 AI 只需要给一个数就能表达 "Ctrl+C" 这类组合。 */
  const uint8_t usage = (uint8_t)(keycode & 0xFF);
  const uint8_t mod   = (uint8_t)((keycode >> 8) & 0xFF);

  if (usage == HID_KEY_NONE) return -1;

  if (down) {
    report[OFF_MOD] = (uint8_t)(report[OFF_MOD] | mod);
    if (hid_keyboard_add(report, usage) != 0) {
      /* 无空槽：把修饰位也回退，避免"修饰键按下但没有任何键"的残留状态 */
      report[OFF_MOD] = (uint8_t)(report[OFF_MOD] & (uint8_t)~mod);
      return -2;
    }
    return 0;
  }

  /* 松开：**只清对应的那个槽位与修饰位**。
   * 清错槽位就是"松开 A 却把 B 卡住"这类现象的来源。 */
  hid_keyboard_remove(report, usage);
  report[OFF_MOD] = (uint8_t)(report[OFF_MOD] & (uint8_t)~mod);
  return 0;
}
