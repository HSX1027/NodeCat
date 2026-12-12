/**
 * @file expression_act.cpp
 * @brief 表情 -> 身体动作的映射表。为什么表里没有声音/强度见头文件。
 */
#include "expression_act.h"
#include <stddef.h>

/* ══════════════════════════════════════════════════════════════════════════
 * 这张表就是"这只宠物的身体语言"
 *
 * 每一行都要能回答"为什么是这个数"。因为可用的维度只剩
 * **震动时长**与**颜色**，所以每个情绪靠这两样区分：
 *
 *   happy  一次**轻快偏短**的抖动（90ms）+ 暖黄 —— 尾巴摇起来
 *   sad    一次**很短很轻**的颤（35ms）+ 冷蓝 —— 缩一下，不敢多动
 *   tired  比 sad 更短（25ms）+ 暗橙棕 —— 几乎没力气
 *   angry  一次**短而硬**的顶（110ms）+ 红 —— 顶一下，不是撒娇
 *   sleep  **不震不亮**（见头文件取舍 ①）
 *   idle   **不震不亮**（不表达就不该有身体动作）
 *
 * ⚠️ 这些**相对关系**是有意的，用例会把它们钉住：
 *    `angry` 比 `happy` 长（顶一下 vs 摇一下）、`tired` 比 `sad` 短（更没力气）、
 *    四个有表达的各自一个颜色。改数字可以，改坏相对关系应当红。
 *
 * ⚠️ 表按 `Face` 的**枚举值**索引，顺序必须与 `io_engine.cpp` 的
 *    `FACE_NAMES` 一致（happy/sad/tired/angry/sleep/idle）。 */
static constexpr expression_act_t kActs[] = {
  /* happy */ {  90, 0xFFB300u },   /* 暖黄 */
  /* sad   */ {  35, 0x3D5AFEu },   /* 冷蓝 */
  /* tired */ {  25, 0x8D6E63u },   /* 暗橙棕（比 sad 更"没精神"）*/
  /* angry */ { 110, 0xFF1744u },   /* 红 */
  /* sleep */ {   0, 0u },
  /* idle  */ {   0, 0u },
};

static const int kActCount = (int)(sizeof(kActs) / sizeof(kActs[0]));

/* 表长必须等于 `Face` 项数。
 * ⚠️ 这是本项目第二次给"按枚举定长的表"加这道核对 ——
 *    第一次是 `media_path.cpp` 的 `kDir[]`，漏一项让整个测试进程访问违例。 */
static_assert((int)Face::IDLE + 1 == (int)(sizeof(kActs) / sizeof(kActs[0])),
              "kActs[] 与 Face 枚举项数不一致：新增表情时必须同时补这一项");

/* 逐项核对顺序：长度对不代表顺序对，而顺序错了会"张冠李戴"
 * （`[angry]` 做出撒娇的动作），且**不会报任何错**。 */
static_assert((int)Face::HAPPY == 0, "kActs[0] 必须是 happy");
static_assert((int)Face::SAD   == 1, "kActs[1] 必须是 sad");
static_assert((int)Face::TIRED == 2, "kActs[2] 必须是 tired");
static_assert((int)Face::ANGRY == 3, "kActs[3] 必须是 angry");
static_assert((int)Face::SLEEP == 4, "kActs[4] 必须是 sleep");
static_assert((int)Face::IDLE  == 5, "kActs[5] 必须是 idle");

/* 手写的数字越界只在下发时暴露 ⇒ 用 static_assert 挪到编译期。 */
static_assert(kActs[0].vibrate_ms <= EXPRESSION_VIBRATE_MS_MAX, "happy 震动超上限");
static_assert(kActs[1].vibrate_ms <= EXPRESSION_VIBRATE_MS_MAX, "sad 震动超上限");
static_assert(kActs[2].vibrate_ms <= EXPRESSION_VIBRATE_MS_MAX, "tired 震动超上限");
static_assert(kActs[3].vibrate_ms <= EXPRESSION_VIBRATE_MS_MAX, "angry 震动超上限");

/* 静默的那两个必须是零 —— 编译期钉住，不靠人记得。 */
static_assert(kActs[4].vibrate_ms == 0 && kActs[4].led_rgb == 0, "sleep 必须不震不亮");
static_assert(kActs[5].vibrate_ms == 0 && kActs[5].led_rgb == 0, "idle 必须不震不亮");

expression_act_t expression_act_for(Face f) {
  const int i = (int)f;
  if (i < 0 || i >= kActCount) {
    /* 越界**不返回表里的东西**（那会读到别的表情的动作）。
     * 返回全 0 = "什么都不做"，是这里唯一安全的答案。 */
    expression_act_t none = { 0, 0u };
    return none;
  }
  return kActs[i];
}

int expression_act_is_silent(expression_act_t a) {
  return (a.vibrate_ms == 0 && a.led_rgb == 0) ? 1 : 0;
}

int expression_act_table_ok(void) {
  return (kActCount == (int)Face::IDLE + 1) ? 1 : 0;
}
