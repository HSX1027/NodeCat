#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef int gpio_num_t;
/* ── GPIO_NUM_n 枚举（v0.10.29 补）─────────────────────────────────────────
 *
 * 🔴 为什么此前没有、现在必须有：`cpet_pins.h` 里的引脚宏写作
 *    `GPIO_NUM_1` / `GPIO_NUM_47` 这种形式，而本 stub 原来只给了
 *    `typedef int gpio_num_t;` —— 于是**任何**直接包含 `cpet_pins.h` 的宿主 TU
 *    都编不过（v0.10.29 实测 64 个 error）。
 *
 * ⚠️ 别的套件没撞上这个，只是因为它们**不直接**包含 `cpet_pins.h`。
 *    ⇒ 这是"某一侧没人试过"的典型：stub 覆盖到哪，取决于有没有人走到那里。
 *
 * ⚠️ 取值必须与真实 IDF 相同（ESP32-S3 是 GPIO0..GPIO48），否则 pin_map 的
 *    static_assert 会拿一个**假的一致**去通过 —— 那比编不过更糟。
 *    `GPIO_NUM_NC = -1` 也是 IDF 的定义。 */
typedef enum {
  GPIO_NUM_NC = -1,
  GPIO_NUM_0 = 0,  GPIO_NUM_1,  GPIO_NUM_2,  GPIO_NUM_3,  GPIO_NUM_4,
  GPIO_NUM_5,  GPIO_NUM_6,  GPIO_NUM_7,  GPIO_NUM_8,  GPIO_NUM_9,
  GPIO_NUM_10, GPIO_NUM_11, GPIO_NUM_12, GPIO_NUM_13, GPIO_NUM_14,
  GPIO_NUM_15, GPIO_NUM_16, GPIO_NUM_17, GPIO_NUM_18, GPIO_NUM_19,
  GPIO_NUM_20, GPIO_NUM_21, GPIO_NUM_22, GPIO_NUM_23, GPIO_NUM_24,
  GPIO_NUM_25, GPIO_NUM_26, GPIO_NUM_27, GPIO_NUM_28, GPIO_NUM_29,
  GPIO_NUM_30, GPIO_NUM_31, GPIO_NUM_32, GPIO_NUM_33, GPIO_NUM_34,
  GPIO_NUM_35, GPIO_NUM_36, GPIO_NUM_37, GPIO_NUM_38, GPIO_NUM_39,
  GPIO_NUM_40, GPIO_NUM_41, GPIO_NUM_42, GPIO_NUM_43, GPIO_NUM_44,
  GPIO_NUM_45, GPIO_NUM_46, GPIO_NUM_47, GPIO_NUM_48,
} gpio_num_enum_t;
typedef enum { GPIO_MODE_DISABLE=0, GPIO_MODE_INPUT, GPIO_MODE_OUTPUT, GPIO_MODE_INPUT_OUTPUT } gpio_mode_t;
typedef enum { GPIO_PULLUP_DISABLE=0, GPIO_PULLUP_ENABLE } gpio_pullup_t;
typedef enum { GPIO_PULLDOWN_DISABLE=0, GPIO_PULLDOWN_ENABLE } gpio_pulldown_t;
typedef enum { GPIO_INTR_DISABLE=0, GPIO_INTR_POSEDGE, GPIO_INTR_NEGEDGE, GPIO_INTR_ANYEDGE } gpio_int_type_t;
typedef struct {
  uint64_t pin_bit_mask; gpio_mode_t mode;
  gpio_pullup_t pull_up_en; gpio_pulldown_t pull_down_en;
  gpio_int_type_t intr_type;
} gpio_config_t;
void gpio_set_level(gpio_num_t pin, uint32_t level);
int  gpio_get_level(gpio_num_t pin);
void gpio_set_direction(gpio_num_t pin, gpio_mode_t mode);
int  gpio_config(const gpio_config_t* cfg);
#ifdef __cplusplus
}
#endif