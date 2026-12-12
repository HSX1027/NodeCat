#ifndef HID_KEYMAP_H
#define HID_KEYMAP_H

/**
 * @file hid_keymap.h
 * @brief 字符/键码 → HID 键盘报告的**纯映射逻辑**（零硬件依赖，可宿主机测试）。
 *
 * 为什么单独拆出来：HID 键盘报告是一个 **6 字节"当前按下键位数组"**，
 * 而不是"按下/松开"事件。于是每个键码必须先查到它在数组里的位置：
 *   · 该键已在某个槽位 ⇒ 松开时必须把**那个槽位**清 0，不能清别处；
 *   · 该键不在数组里、而本次是按下 ⇒ 必须找**第一个空槽**放进去；
 *   · 6 个槽都满 ⇒ 只能明确拒绝（HID 协议没有第 7 个槽）。
 *
 * 这三条都是**纯数组逻辑**，却正是"键盘按下去没反应 / 松开后卡住某个键"
 * 这类现象的来源。拆成纯函数之后可以逐条断言；剩下需要真机的只有
 * `esp_hidd_dev_input_set` 那一次外设调用。
 *
 * ⚠️ 注意区分两类键：
 *   · **修饰键**（Ctrl/Shift/Alt/GUI）不进数组，而是**位标志**（bit0..bit7）；
 *   · **普通键**进 6 字节数组，存的是 **HID Usage ID**，不是 ASCII，也不是
 *     修过修饰位的值 —— 带修饰位的键码（如 LEFT_SHIFT|'a'）必须先拆开。
 */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** HID 键盘报告的字节数：[modifiers][reserved][key1..key6] */
#define HID_KEYBOARD_REPORT_LEN 8
/** 可同时按下的普通键上限（HID 协议固定 6 个槽）。 */
#define HID_KEYBOARD_MAX_KEYS 6

/* HID Usage ID（Keyboard/Keypad page 0x07）。常用的几个，够 AI 生成用了。 */
#define HID_KEY_NONE        0x00
/* HID Usage ID（Keyboard/Keypad page 0x07）。
 * 字母 A..Z 是连续的 0x04..0x1D —— 写全而不是只写端点，因为映射表层用到了
 * 中间那些值（写全了编译器就能替你发现漏定义）。 */
#define HID_KEY_A           0x04
#define HID_KEY_B           0x05
#define HID_KEY_C           0x06
#define HID_KEY_D           0x07
#define HID_KEY_E           0x08
#define HID_KEY_F           0x09
#define HID_KEY_G           0x0A
#define HID_KEY_H           0x0B
#define HID_KEY_I           0x0C
#define HID_KEY_J           0x0D
#define HID_KEY_K           0x0E
#define HID_KEY_L           0x0F
#define HID_KEY_M           0x10
#define HID_KEY_N           0x11
#define HID_KEY_O           0x12
#define HID_KEY_P           0x13
#define HID_KEY_Q           0x14
#define HID_KEY_R           0x15
#define HID_KEY_S           0x16
#define HID_KEY_T           0x17
#define HID_KEY_U           0x18
#define HID_KEY_V           0x19
#define HID_KEY_W           0x1A
#define HID_KEY_X           0x1B
#define HID_KEY_Y           0x1C
#define HID_KEY_Z           0x1D
#define HID_KEY_1           0x1E
#define HID_KEY_2           0x1F
#define HID_KEY_3           0x20
#define HID_KEY_4           0x21
#define HID_KEY_5           0x22
#define HID_KEY_6           0x23
#define HID_KEY_7           0x24
#define HID_KEY_8           0x25
#define HID_KEY_9           0x26
#define HID_KEY_0           0x27
#define HID_KEY_ENTER       0x28
#define HID_KEY_ESC         0x29
#define HID_KEY_BACKSPACE   0x2A
#define HID_KEY_TAB         0x2B
#define HID_KEY_SPACE       0x2C
#define HID_KEY_MINUS       0x2D
#define HID_KEY_EQUAL       0x2E
#define HID_KEY_LEFTBRACE   0x2F
#define HID_KEY_RIGHTBRACE  0x30
#define HID_KEY_BACKSLASH   0x31
#define HID_KEY_SEMICOLON   0x33
#define HID_KEY_APOSTROPHE  0x34
#define HID_KEY_GRAVE       0x35
#define HID_KEY_COMMA       0x36
#define HID_KEY_DOT         0x37
#define HID_KEY_SLASH       0x38
#define HID_KEY_CAPSLOCK    0x39
#define HID_KEY_RIGHT       0x4F
#define HID_KEY_LEFT        0x50
#define HID_KEY_DOWN        0x51
#define HID_KEY_UP          0x52

/* 修饰键位（报告第 0 字节） */
#define HID_MOD_LCTRL   0x01
#define HID_MOD_LSHIFT  0x02
#define HID_MOD_LALT    0x04
#define HID_MOD_LGUI    0x08
#define HID_MOD_RCTRL   0x10
#define HID_MOD_RSHIFT  0x20
#define HID_MOD_RALT    0x40
#define HID_MOD_RGUI    0x80

/**
 * 把 ASCII 字符映射到 (usage_id, modifier)。
 *
 * @param ch       ASCII 字符
 * @param usage    输出：HID Usage ID
 * @param mod      输出：需要的修饰位（大写字母 / 需要 Shift 的符号）
 * @return true = 可映射；false = 该字符无法用于键盘（例如控制字符）
 *
 * 为什么带修饰位：HID 的 usage ID 是**物理键位**（按哪个键），
 * 而不是"字符"。要打 'A' 必须发 (usage=0x04, mod=LSHIFT)。
 * 只发 usage 会打出小写 'a' —— 这是最常见的"能打字但大小写不对"来源。
 */
int hid_keymap_from_ascii(char ch, uint8_t* usage, uint8_t* mod);

/**
 * 在报告里定位某个普通键的槽位。
 * @return 0..5 = 槽位下标；-1 = 该键当前不在报告中
 */
int hid_keyboard_find(uint8_t* report, uint8_t usage);

/**
 * 把一个普通键放进报告。
 * @return 0 = 成功；-1 = 六个槽全满（HID 协议上限，只能拒绝）
 */
int hid_keyboard_add(uint8_t* report, uint8_t usage);

/** 从一个普通键的报告里移除（清 0）。@return true = 原本在报告里 */
int hid_keyboard_remove(uint8_t* report, uint8_t usage);

/** 清空报告（全 0 = 所有键松开）。 */
void hid_keyboard_clear(uint8_t* report);

/** 判断报告是否"什么都没按"（全 0）。空闲判定用于决定是否补发空报告。 */
int hid_keyboard_is_idle(const uint8_t* report);

/**
 * 高层的"按下 / 松开"一步操作。
 *
 * @param report  8 字节报告（就地修改）
 * @param keycode 调用方给的键码。**低 8 位是 usage，高 8 位的低 8 位是修饰位**
 *                （与 `hid_key(keycode, press)` 里 S3 传来的编码保持一致）
 * @param down    1 = 按下，0 = 松开
 * @return 0 = 已更新；-1 = usage 非法（0x00）；-2 = 无空槽（仅按下时可能）
 */
int hid_keyboard_apply(uint8_t* report, uint16_t keycode, uint8_t down);

#ifdef __cplusplus
}
#endif

#endif /* HID_KEYMAP_H */
