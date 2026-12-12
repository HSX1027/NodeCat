/**
 * @file capability_manifest.cpp
 * @brief 能力清单的实现。理由见头文件。
 */
#include "capability_manifest.h"
#include <string.h>
#include <stdio.h>

/* ══════════════════════════════════════════════════════════════════════════
 * ① 规则引擎动作（镜像 `io_engine.cpp` 的 `ACTION_NAMES`）
 *
 * ⚠️ 这张表是**被测试的镜像**，不是"另一份真理"：
 *    `test_capability_manifest.cpp` 会把 `IoRuleEngine::action_names_all()`
 *    的**真实枚举**拿来做逐名比对，多一个少一个都会红。
 * ══════════════════════════════════════════════════════════════════════════ */
static const cap_item_t kActions[] = {
  { "led_set",   1, nullptr },
  { "led_flash", 1, nullptr },
  { "led_pulse", 1, nullptr },
  { "beep",      1, nullptr },
  { "ui_page",   1, nullptr },
  { "ui_face",   1, nullptr },
  { "ui_text",   1, nullptr },
  { "a2dp_mute", 1, nullptr },
  { "a2dp_volume", 1, nullptr },
  { "mp3_control", 1, nullptr },
  { "backlight", 1, nullptr },
  /* 🔴 两个**基座专属**：AI 产物不该能关机、也不该参与基座调度。
   *    `reason` 必须写实 —— 它是"为什么不对 AI 开放"的唯一记录。 */
  { "timer_set", 0, "base scheduling: AI artifacts editing timers would fight proactive_engine" },
  { "system",    0, "base only: an AI artifact must not power off or reboot the device" },
  { "hid_click", 1, nullptr },
  { "hid_move",  1, nullptr },
};

/* ══════════════════════════════════════════════════════════════════════════
 * ② 规则引擎触发类型（镜像 `TRIGGER_NAMES`）
 *
 * ⚠️ `combo` **不是**触发类型，它是 `key_press` 的一个 mode，
 *    而且**不支持**（见 ai_prompts.h 里 ML-0275 的说明）。
 *    所以它不出现在这张表里 —— 表里只有"真的能当 when.type 用"的值。
 * ══════════════════════════════════════════════════════════════════════════ */
static const cap_item_t kTriggers[] = {
  { "key_press",        1, nullptr },
  { "touch_gesture",    1, nullptr },
  { "sensor_threshold", 1, nullptr },
  { "timer",            1, nullptr },
  { "system_event",     1, nullptr },
};

/* ══════════════════════════════════════════════════════════════════════════
 * ③ DSL 动词（镜像 `test_capability_surface.cpp` 的 `kDslOps`，
 *    而那一份又逐名对着 `SandboxVM` 的 opcode 段核过）
 * ══════════════════════════════════════════════════════════════════════════ */
static const cap_item_t kDslOps[] = {
  { "led_set",   1, nullptr },
  { "led_flash", 1, nullptr },
  { "led_pulse", 1, nullptr },
  { "beep",      1, nullptr },
  { "text",      1, nullptr },
  { "page",      1, nullptr },
  { "face",      1, nullptr },
  { "a2dp_vol",  1, nullptr },
  { "mp3_ctrl",  1, nullptr },
  { "a2dp_mute", 1, nullptr },
  { "sensor",    1, nullptr },
  { "input",     1, nullptr },
  { "mem_wr",    1, nullptr },
  { "mem_rd",    1, nullptr },
  { "notify",    1, nullptr },
  { "hid_move",  1, nullptr },
  { "hid_click", 1, nullptr },
  { "hid_key",   1, nullptr },
  { "download",  1, nullptr },
  { "vibrate",   1, nullptr },
  { "backlight", 1, nullptr },
  { "show_meme", 1, nullptr },
  { "app_invoke", 1, nullptr },
  { "cv_text",   1, nullptr },
  { "cv_val",    1, nullptr },
  { "cv_color",  1, nullptr },
};

static const cap_group_t kGroupActions  = { "actions",  kActions,  (int)(sizeof(kActions)  / sizeof(kActions[0]))  };
static const cap_group_t kGroupTriggers = { "triggers", kTriggers, (int)(sizeof(kTriggers) / sizeof(kTriggers[0])) };
static const cap_group_t kGroupDslOps   = { "dsl_ops",  kDslOps,   (int)(sizeof(kDslOps)   / sizeof(kDslOps[0]))   };

const cap_group_t* cap_actions(void)  { return &kGroupActions; }
const cap_group_t* cap_triggers(void) { return &kGroupTriggers; }
const cap_group_t* cap_dsl_ops(void)  { return &kGroupDslOps; }

const cap_item_t* cap_find(const cap_group_t* g, const char* name) {
  if (!g || !name) return nullptr;
  for (int i = 0; i < g->count; ++i) {
    if (strcmp(g->items[i].name, name) == 0) return &g->items[i];
  }
  return nullptr;
}

int cap_is_for_ai(const cap_group_t* g, const char* name) {
  const cap_item_t* it = cap_find(g, name);
  /* ⚠️ **不在清单里 = 不开放**。默认放行会让"新加的动作忘了登记"
   *    变成"自动对 AI 开放"，那是**方向错误**的默认值。 */
  return (it && it->for_ai) ? 1 : 0;
}

int cap_check_documented(const cap_group_t* g, const char* text, const char** missing) {
  if (missing) *missing = nullptr;
  if (!g || !text) return 0;
  int bad = 0;
  for (int i = 0; i < g->count; ++i) {
    if (!g->items[i].for_ai) continue;                 /* 基座专属的不该出现 */
    if (strstr(text, g->items[i].name) == nullptr) {
      if (bad == 0 && missing) *missing = g->items[i].name;
      ++bad;
    }
  }
  return bad;
}

/** 该字节算不算"标识符字符"（ASCII 字母/数字/下划线）。
 *
 * ⚠️ 非 ASCII（UTF-8 的多字节字符）**一律算边界** —— 中文标点紧跟在
 *    名字后面是常态（"…(level)。"），若把它当成标识符字符，
 *    每一次出现在句末的能力名都会被判成"没有边界"。
 */
static int is_ident_byte(unsigned char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || c == '_';
}

/**
 * @brief `text` 里有没有 `name` 的**独立出现**（两侧不是标识符字符）。
 *
 * 🔴 为什么这里必须按边界匹配，而"完备性"那条可以用纯子串：
 *
 *    `system` 是**基座专属**动作，而提示词里有一个**合法**的触发类型
 *    `system_event`。纯子串查找会把 `system_event` 里的 `system` 命中，
 *    于是"泄漏检查"对每一个正确的提示词都报红。
 *
 *    实测就是这样：删掉真正的 `timer_set` 之后，这条断言转而报 `system`，
 *    而 `SYSTEM_RULE` 里根本没有 `system` 这个动作 ——
 *    它只有 `system_event(boot/sleep/…)`。
 *
 *    ⇒ **判据必须比它要判定的事实更精确。** 子串查找对
 *      "完备性"是够的（宁可放过，不可误报缺失），
 *      对"泄漏检查"则不够（那里的误报会让人去删合法的东西）。
 */
static int appears_standalone(const char* text, const char* name) {
  if (!text || !name || !*name) return 0;
  const size_t n = strlen(name);
  const char* p = text;
  while ((p = strstr(p, name)) != nullptr) {
    const unsigned char before = (p == text) ? 0u : (unsigned char)p[-1];
    const unsigned char after  = (unsigned char)p[n];
    /* 前面：行首，或不是标识符字符 */
    const int ok_before = (p == text) || !is_ident_byte(before);
    /* 后面：串尾，或不是标识符字符 */
    const int ok_after = (after == 0) || !is_ident_byte(after);
    if (ok_before && ok_after) return 1;
    p += n;
  }
  return 0;
}

int cap_check_not_leaked(const cap_group_t* g, const char* text, const char** offender) {
  if (offender) *offender = nullptr;
  if (!g || !text) return 0;
  int bad = 0;
  for (int i = 0; i < g->count; ++i) {
    if (g->items[i].for_ai) continue;
    if (appears_standalone(text, g->items[i].name)) {
      if (bad == 0 && offender) *offender = g->items[i].name;
      ++bad;
    }
  }
  return bad;
}

/* ── 文本渲染 ─────────────────────────────────────────────────────────── */

/** 追加。返回"若缓冲无限大会写入的字节数"（与 snprintf 的语义一致），
 *  这样调用方可以用一次 `cap == 0` 的调用来问需要多大。 */
static size_t app(char* buf, size_t cap, size_t used, const char* s) {
  const size_t n = strlen(s);
  if (buf && used + 1 < cap) {
    const size_t room = cap - used - 1;
    const size_t cpy = (n < room) ? n : room;
    memcpy(buf + used, s, cpy);
  }
  return used + n;
}

/** 渲染一组名字。
 *
 * @param want  1 = 只要**对 AI 开放**的；0 = 只要**基座专属**的。
 *
 * ⚠️ 早期版本把参数写成 `only_for_ai` 并用 `if (only_for_ai && !for_ai) continue;`
 *    过滤 —— 传 0 时**什么都不过滤**，于是 "NOT:" 那一行会把整个动作表
 *    再列一遍，读起来像"这些全都不能给 AI 用"。删掉这个参数、
 *    改成显式的 `want` 比较，才让两种意图都写在代码里。 */
static size_t app_group(char* buf, size_t cap, size_t used,
                        const cap_group_t* g, int want, int* first) {
  for (int i = 0; i < g->count; ++i) {
    if (g->items[i].for_ai != want) continue;
    used = app(buf, cap, used, *first ? "" : " ");
    *first = 0;
    used = app(buf, cap, used, g->items[i].name);
  }
  return used;
}

size_t cap_render(char* buf, size_t cap) {
  size_t used = 0;
  int first = 1;

  used = app(buf, cap, used, "CAN: ");
  used = app_group(buf, cap, used, &kGroupActions, 1, &first);
  used = app(buf, cap, used, " | WHEN: ");
  first = 1;
  used = app_group(buf, cap, used, &kGroupTriggers, 1, &first);
  used = app(buf, cap, used, " | DSL: ");
  first = 1;
  used = app_group(buf, cap, used, &kGroupDslOps, 1, &first);
  used = app(buf, cap, used, "\nNOT: ");
  first = 1;
  used = app_group(buf, cap, used, &kGroupActions, 0, &first);   /* want=0 => 基座专属 */
  used = app(buf, cap, used, "\n");

  /* ⚠️ 只有**真的写进去了**才补结尾 0；否则会在缓冲外写一个字节。 */
  if (buf && cap > 0) {
    if (used < cap) buf[used] = 0;
    else buf[cap - 1] = 0;
  }
  return used;
}

int cap_total_items(void) {
  return kGroupActions.count + kGroupTriggers.count + kGroupDslOps.count;
}

int cap_total_for_ai(void) {
  int n = 0;
  for (int i = 0; i < kGroupActions.count;  ++i) if (kActions[i].for_ai)  ++n;
  for (int i = 0; i < kGroupTriggers.count; ++i) if (kTriggers[i].for_ai) ++n;
  for (int i = 0; i < kGroupDslOps.count;   ++i) if (kDslOps[i].for_ai)   ++n;
  return n;
}

cap_perm_level_t cap_get_perm_level(const char* name) {
  if (!name || !*name) return CAP_PERM_P0_COMPUTE;
  if (strcmp(name, "system") == 0 || strcmp(name, "timer_set") == 0) {
    return CAP_PERM_P6_SYSTEM;
  }
  if (strcmp(name, "hid_move") == 0 || strcmp(name, "hid_click") == 0 ||
      strcmp(name, "hid_key") == 0 || strcmp(name, "a2dp_vol") == 0 ||
      strcmp(name, "a2dp_volume") == 0 || strcmp(name, "mp3_ctrl") == 0 ||
      strcmp(name, "mp3_control") == 0 || strcmp(name, "a2dp_mute") == 0 ||
      strcmp(name, "app_invoke") == 0) {
    return CAP_PERM_P5_HID_AUDIO;
  }
  if (strcmp(name, "download") == 0) {
    return CAP_PERM_P4_NETWORK;
  }
  if (strcmp(name, "led_set") == 0 || strcmp(name, "led_flash") == 0 ||
      strcmp(name, "led_pulse") == 0 || strcmp(name, "vibrate") == 0 ||
      strcmp(name, "beep") == 0) {
    return CAP_PERM_P3_ACTUATOR;
  }
  if (strcmp(name, "text") == 0 || strcmp(name, "ui_text") == 0 ||
      strcmp(name, "page") == 0 || strcmp(name, "ui_page") == 0 ||
      strcmp(name, "face") == 0 || strcmp(name, "ui_face") == 0 ||
      strcmp(name, "show_meme") == 0 || strcmp(name, "backlight") == 0 ||
      strcmp(name, "notify") == 0 || strcmp(name, "cv_text") == 0 ||
      strcmp(name, "cv_val") == 0 || strcmp(name, "cv_color") == 0) {
    return CAP_PERM_P2_UI;
  }
  if (strcmp(name, "sensor") == 0 || strcmp(name, "input") == 0 ||
      strcmp(name, "key_press") == 0 || strcmp(name, "touch_gesture") == 0 ||
      strcmp(name, "sensor_threshold") == 0) {
    return CAP_PERM_P1_SENSOR;
  }
  return CAP_PERM_P0_COMPUTE;
}

int cap_perm_requires_user_confirm(cap_perm_level_t perm) {
  return (perm == CAP_PERM_P4_NETWORK || perm == CAP_PERM_P5_HID_AUDIO) ? 1 : 0;
}

cap_perm_level_t cap_scan_json_perm(const char* json_text, int* out_need_confirm) {
  if (out_need_confirm) *out_need_confirm = 0;
  if (!json_text || !*json_text) return CAP_PERM_P0_COMPUTE;

  cap_perm_level_t max_perm = CAP_PERM_P0_COMPUTE;
  const cap_group_t* groups[2] = { &kGroupActions, &kGroupDslOps };
  for (int g = 0; g < 2; ++g) {
    for (int i = 0; i < groups[g]->count; ++i) {
      const char* item_name = groups[g]->items[i].name;
      if (appears_standalone(json_text, item_name)) {
        cap_perm_level_t p = cap_get_perm_level(item_name);
        if ((int)p > (int)max_perm) max_perm = p;
      }
    }
  }
  if (out_need_confirm) {
    *out_need_confirm = cap_perm_requires_user_confirm(max_perm);
  }
  return max_perm;
}
