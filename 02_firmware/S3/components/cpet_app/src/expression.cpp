/**
 * @file expression.cpp
 * @brief 情绪与表情的分工。规格与理由见头文件。
 */
#include "expression.h"
#include <string.h>
#include "meme_library.h"

/* ══════════════════════════════════════════════════════════════════════════
 * 情绪 → 指示灯颜色
 * ══════════════════════════════════════════════════════════════════════════
 * 选色的两条约束（都不是审美问题，是**可用性**问题）：
 *
 *   1. **不许有两个情绪同色。** 灯是这块设备上唯一表达情绪的通道
 *      （屏幕只出表情包），同色就等于"这两种情绪用户分不出来"。
 *      T83 会逐个比对。
 *
 *   2. **不许是 0x000000 或 0xFFFFFF。** 前者与"灯没亮"无法区分，
 *      后者在全亮时刺眼且会把外壳照白 —— 睡前看很糟。
 *
 * 取值思路：暖色=正向、冷色=负向、低亮度=低能量。
 *   开心  暖黄   高亮
 *   难过  蓝     中亮
 *   疲惫  暗紫   中低（"撑不住"的颜色，比难过更闷）
 *   生气  红     高亮
 *   睡觉  近黑蓝 极低（几乎不发光，避免影响入睡）
 *   闲置  青绿   中亮（"活着但没事"）
 */
static const uint32_t kLedRgb[] = {
  0xFFC24A,   /* 0 happy  暖黄 */
  0x3A6FD8,   /* 1 sad    蓝   */
  0x8A5CD0,   /* 2 tired  暗紫 */
  0xFF3B30,   /* 3 angry  红   */
  0x1B2440,   /* 4 sleep  近黑蓝（极低亮度） */
  0x2FC28D,   /* 5 idle   青绿 */
};
static const int kLedCount = (int)(sizeof(kLedRgb) / sizeof(kLedRgb[0]));

/* ══════════════════════════════════════════════════════════════════════════
 * 情绪 → 表情包的情绪桶
 * ══════════════════════════════════════════════════════════════════════════
 * `Face` 是**屏幕时代**的 6 种脸；`meme_mood_t` 是**表情包**的 8 种情绪。
 * 两者不是一一对应，这里做的是"这个脸去哪个桶里找图"。
 *
 * 注意 `sleep` 与 `tired` **都落到 TIRED 桶**：这是**故意**的 ——
 * 表情包里没有单独的"睡着"桶，而"困到闭眼"和"累到不行"在画面上
 * 本来就该混用。反过来，绝不为了"一一对应"去改表情库的桶
 * （那会让已有素材失去归属）。
 */
static const int kMoodOfFace[] = {
  MEME_MOOD_EXCITED,    /* 0 happy */
  MEME_MOOD_GLOOMY,     /* 1 sad   */
  MEME_MOOD_TIRED,      /* 2 tired */
  MEME_MOOD_IRRITATED,  /* 3 angry */
  MEME_MOOD_TIRED,      /* 4 sleep */
  MEME_MOOD_CALM,       /* 5 idle  */
};
static const int kMoodOfFaceCount =
    (int)(sizeof(kMoodOfFace) / sizeof(kMoodOfFace[0]));

uint32_t expression_led_rgb(uint8_t face) {
  if (face >= kLedCount) return 0;      /* 越界：0 = 不改灯 */
  return kLedRgb[face];
}

int expression_mood_of(uint8_t face) {
  if (face >= kMoodOfFaceCount) return -1;   /* 越界：没有表情包可找 */
  return kMoodOfFace[face];
}

uint16_t expression_style_tags(uint8_t style) {
  switch ((expression_style_t)style) {
    case EXPR_STYLE_AUTO:  return 0;                                  /* 不限 */
    case EXPR_STYLE_CUTE:  return MEME_TAG_CUTE;                      /* 可爱 */
    case EXPR_STYLE_FUNNY: return MEME_TAG_FUNNY;                     /* 搞笑 */
    /* "抽象/猎奇"在表情库的词汇里就是**调侃 + 搞笑**的组合。
     * 用一个 tag 表达不了，所以是位或 —— 但仍然是**一个**维度，
     * 不是新增一套风格枚举（新增会让提示词和素材都要跟着改）。 */
    case EXPR_STYLE_WEIRD: return MEME_TAG_TEASE | MEME_TAG_FUNNY;
    default:               return 0;                                  /* 不认识 = 不限 */
  }
}

const char* expression_style_name(uint8_t style) {
  switch ((expression_style_t)style) {
    case EXPR_STYLE_AUTO:  return "auto";
    case EXPR_STYLE_CUTE:  return "cute";
    case EXPR_STYLE_FUNNY: return "funny";
    case EXPR_STYLE_WEIRD: return "weird";
    default:               return "auto";
  }
}

int expression_selfcheck(void) {
  /* ① 每个情绪都有灯色，且**两两不同**、都不是"全灭/全白" */
  for (int i = 0; i < kLedCount; ++i) {
    if (kLedRgb[i] == 0 || kLedRgb[i] == 0xFFFFFFu) return 0;
    for (int j = i + 1; j < kLedCount; ++j) {
      if (kLedRgb[i] == kLedRgb[j]) return 0;
    }
  }
  /* ② 每个情绪都能落到一个**合法**的表情桶 */
  for (int i = 0; i < kMoodOfFaceCount; ++i) {
    if (kMoodOfFace[i] < 0 || kMoodOfFace[i] >= MEME_MOOD__COUNT) return 0;
  }
  /* ③ 风格 tag 必须是**真实存在**的位，且**不含热梗**（要下载、会过时）
   *
   * ⚠️ 合法位的上界取自枚举**最后一个**位（`MEME_TAG_SELF` = 1<<11），
   *    不是"当前用到的几个"。我第一版随手写了 `MEME_TAG_TREND` 附近当上界，
   *    于是 bit10/bit11（REPLY/SELF）会被误判成"越界" —— 而那两位是合法的，
   *    只是本模块暂时不用。下面按枚举上界算，加新 tag 时自动跟着变。 */
  const uint16_t kAllTagBits = (uint16_t)((MEME_TAG_SELF << 1) - 1);
  for (int s = 0; s < EXPR_STYLE__COUNT; ++s) {
    const uint16_t t = expression_style_tags((uint8_t)s);
    if (t & MEME_TAG_TREND) return 0;
    if ((t & (uint16_t)~kAllTagBits) != 0) return 0;
  }
  return 1;
}
