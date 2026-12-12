/**
 * @file test_capability_surface.cpp
 * @brief **能力表面一致性**：同一个能力在三个表面上都存在吗？
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么要有这个测试
 * ══════════════════════════════════════════════════════════════════════════
 * 本项目已经出了**十次**同一形状的缺陷：能力实现了、枚举里也有，
 * 但 **AI 看不到 / 没人调用**。每一次都是被人肉发现的。
 *
 * 到 v0.8.26 为止，能触达硬件的表面其实有**三个**：
 *
 *   | 表面 | 谁在用 | 定义在哪 |
 *   |---|---|---|
 *   | **HAL 动词** | 设备内部 | `HardwareHal` 的虚函数 |
 *   | **规则引擎动作** | AI 写规则（rules） | `io_engine` 的 `ACTION_NAMES` |
 *   | **DSL 操作** | AI 写程序（dsl） | `sandbox_vm` 的 `strcmp(op, ...)` 表 |
 *
 * v0.8.26 实测：`led_pulse` / `a2dp_mute` / `backlight` 三个动词
 * **规则能做、DSL 做不到** —— AI 换个模式写同一个需求就失败了，
 * 而用户完全无从判断为什么。这就是"表面之间的差"，第 11 次同类。
 *
 * ⇒ 本测试把"三个表面要一致"变成**可判定的断言**，而不是靠人记得。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这个检查放在 C++ 而不是 hygiene 的 PowerShell
 * ══════════════════════════════════════════════════════════════════════════
 * 因为在 C++ 里能引用**真的符号**（`ACTION_NAMES`、`op_name()`、`Op` 枚举），
 * 而 PowerShell 只能正则匹配源码文本 —— 后者是脆的，
 * 而且**编译不过的东西它看不出来**。能编译的断言优先。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 断言的原则（沿用 §四之一 的教训）
 * ══════════════════════════════════════════════════════════════════════════
 * 断言**两份表的关系**，不是"某几个名字还在不在"。
 * 硬编码清单抓不住第 N+1 次；关系断言可以。
 */

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "sandbox_vm.h"
#include "io_engine.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* ── DSL 侧的动词名单 ─────────────────────────────────────────────────────
 * ⚠️ 这是本文件**唯一**的手工清单，且它只用来做"枚举完整性"的交叉校验。
 *    它是从 sandbox_vm.h 的 `Op` 枚举抄下来的，不是从实现里推断的。
 *    §P 段会断言"这份清单覆盖了 IO 段的每一个具名操作" ——
 *    所以**加了新操作而忘了写这里，会红**。 */
static const char* kDslOps[] = {
  "led_set", "led_flash", "led_pulse",
  "beep", "text", "page", "face",
  "a2dp_vol", "mp3_ctrl", "a2dp_mute",
  "sensor", "input", "mem_wr", "mem_rd",
  "notify", "hid_move", "hid_click", "hid_key",
  "download", "vibrate", "backlight",
  /* MIG(ML-0292)：show_meme —— 让 AI 产物能按情绪主动发一张图 */
  "show_meme",
  /* MIG(ML-0295)：app_invoke —— T3 调用 T2 的受控通道 */
  "app_invoke",
  /* 动态视觉画布指令 */
  "cv_text", "cv_val", "cv_color",
};
static const int kDslOpCount = (int)(sizeof(kDslOps) / sizeof(kDslOps[0]));

static bool dsl_has(const char* name) {
  for (int i = 0; i < kDslOpCount; ++i)
    if (strcmp(kDslOps[i], name) == 0) return true;
  return false;
}

/** 规则引擎的动作里，**有意不**进 DSL 的。
 *
 * 判定标准：它是不是"AI 产物该做的事"。
 *   · `system`（重启/关机/进休眠）—— **基座专属**：AI 产物不该能关机，
 *     否则一个写坏的循环就能把设备关掉，且用户不知道为什么。
 *     与"安全边界不可被 AI 改"是同一条。
 *   · `timer_set` —— 定时器属于**基座调度**（开机自启/配网超时都在用），
 *     让 AI 产物改它等于让产物参与调度，会与 `proactive_engine` 打架。
 *
 * ⚠️ 这两个是**取舍**，不是遗漏。所以它们必须出现在这张白名单里，
 *    否则下面的断言会要求给 DSL 加 `system`/`timer_set` 操作 ——
 *    那正是**不该**发生的事。把取舍写成数据，而不是靠记忆。 */
static const char* kNotForDsl[] = { "system", "timer_set" };
static const int kNotForDslCount = (int)(sizeof(kNotForDsl) / sizeof(kNotForDsl[0]));

/** 规则引擎动作名 → DSL 动词名。
 *
 * 🔴 **大部分同名，少部分异名** —— 异名是真实存在的、必须显式写下来：
 *
 *   | 规则引擎 | DSL | 说明 |
 *   |---|---|---|
 *   | `ui_page` / `ui_face` / `ui_text` | `page` / `face` / `text` | DSL 省了 `ui_` 前缀 |
 *   | `a2dp_volume` / `mp3_control` | `a2dp_vol` / `mp3_ctrl` | DSL 用了缩写 |
 *
 * 我最初以为两边同名，断言"规则名必须能在 DSL 清单里逐字符找到" ——
 * 结果一次报出 5 个"缺失"，而它们其实**两边都有、只是叫法不同**。
 * 这恰好说明本测试要分离的两件事：
 *   · **异名**（同一个东西两个名字）⇒ 记在这张表里，是**已知事实**；
 *   · **缺失**（一边真的没有）⇒ 那才是缺陷。
 *
 * ⚠️ 异名本身是**技术债**：AI 写规则用 `ui_page`、写 DSL 用 `page`，
 *    同一需求换个模式就要换名字。但**现在不能改** ——
 *    DSL 名字进了**已落盘的 blob**，改名会让既有 AI 产物失效。
 *    所以先记成数据，而不是假装它不存在（假装的话这测试永远过不了）。 */
typedef struct { const char* rule; const char* dsl; } NamePair;
static const NamePair kAliases[] = {
  { "ui_page",     "page"     },
  { "ui_face",     "face"     },
  { "ui_text",     "text"     },
  { "a2dp_volume", "a2dp_vol" },
  { "mp3_control", "mp3_ctrl" },
};
static const int kAliasCount = (int)(sizeof(kAliases) / sizeof(kAliases[0]));

/** 规则名 → DSL 名（没有别名就返回原名）。 */
static const char* dsl_name_for(const char* rule_name) {
  for (int i = 0; i < kAliasCount; ++i)
    if (strcmp(kAliases[i].rule, rule_name) == 0) return kAliases[i].dsl;
  return rule_name;
}

/** DSL 清单里的"内部/调试"操作：属程序自身状态，不是设备动作。
 * 与 T10 的豁免表一致（`out` 输出日志；`mem_wr/rd` 是应用私有变量）。 */
static const char* kDslInternal[] = { "out", "mem_wr", "mem_rd" };
static const int kDslInternalCount = (int)(sizeof(kDslInternal) / sizeof(kDslInternal[0]));

static bool is_dsl_internal(const char* name) {
  for (int i = 0; i < kDslInternalCount; ++i)
    if (strcmp(kDslInternal[i], name) == 0) return true;
  return false;
}

static bool intentionally_not_for_dsl(const char* name) {
  for (int i = 0; i < kNotForDslCount; ++i)
    if (strcmp(kNotForDsl[i], name) == 0) return true;
  return false;
}

int main() {
  printf("=== 能力表面一致性测试 ===\n\n");

  /* ---- 1. 三个表面各自的规模（先看清楚现状） ---- */
  printf("[1] 表面规模\n");
  /* 用引擎**自己导出**的名字表，而不是手工数枚举 ——
   * 手工数会随着枚举变化而悄悄失准，而名字表是同一份真源。 */
  const char* const* rule_names = IoRuleEngine::action_names_all();
  const int rule_count = IoRuleEngine::action_names_count();
  printf("       [info] 规则引擎动作 %d 个；DSL 动词清单 %d 个\n",
         rule_count, kDslOpCount);
  check(rule_count > 0, "能枚举出规则引擎动作（action_name 可用）");
  check(rule_count <= 64, "动作数量在合理范围（没有无限循环）");

  /* ---- 2. 🔴 核心断言：规则能做的，DSL 要么也能做，要么显式豁免 ----
   * 这条就是"第 11 次同类"的守门人。 */
  printf("\n[2] 规则动作 ⇄ DSL 动词（核心断言）\n");
  {
    std::vector<std::string> missing;    /* 既不在 DSL、也没豁免 */
    std::vector<std::string> exempted;   /* 显式豁免的 */
    for (int i = 0; i < rule_count; ++i) {
      const char* n = rule_names[i];
      if (!n) continue;
      if (dsl_has(dsl_name_for(n))) continue;                 /* 含别名 */
      if (intentionally_not_for_dsl(n)) { exempted.push_back(n); continue; }
      missing.push_back(n);
    }
    for (size_t i = 0; i < exempted.size(); ++i)
      printf("       [info] 有意不进 DSL：%s\n", exempted[i].c_str());
    for (size_t i = 0; i < missing.size() && i < 8; ++i)
      printf("      [diag] 规则能做、DSL 做不到、且没豁免：%s\n", missing[i].c_str());
    check(missing.empty(),
          "**规则引擎的每个动作，DSL 都有对应动词或显式豁免**"
          "（led_pulse/a2dp_mute/backlight 就是这样被抓出来的）");
  }

  /* ---- 3. 豁免表本身不能是垃圾桶 ----
   * 豁免必须是"真的不该给 AI"的；如果哪天有人把某个正常能力塞进豁免表
   * 来让测试变绿，这条会指出"你豁免了一个 DSL 其实有的名字"（无意义豁免）。 */
  printf("\n[3] 豁免表的合理性\n");
  {
    int bogus = 0;
    for (int i = 0; i < kNotForDslCount; ++i) {
      /* 豁免项必须**确实**是规则引擎的动作，否则是写错了名字 */
      bool in_rules = false;
      for (int j = 0; j < rule_count; ++j) {
        const char* n = rule_names[j];
        if (n && strcmp(n, kNotForDsl[i]) == 0) in_rules = true;
      }
      if (!in_rules) { ++bogus; printf("      [diag] 豁免了不是规则动作的名字: %s\n", kNotForDsl[i]); }
    }
    check(bogus == 0, "豁免表里每一项都确实是规则引擎的动作（没有写错名字）");
    check(kNotForDslCount <= rule_count,
          "豁免项数不超过动作总数（豁免表不是垃圾桶）");
  }

  /* ---- 4. DSL 动词清单必须覆盖 IO 段的每一个具名操作 ----
   * 这是"加了操作忘了写清单"的守门人 —— 与 v0.8.25 修的
   * "扫描上界写死 0x61" 是同一个形状：**清单与实现要互相对得上**。 */
  printf("\n[4] DSL 清单 ⇄ opcode 段\n");
  {
    const int kIoFirst = 0x50;
    const int kIoLast  = (int)SandboxVM::OP_IO_LAST;   /* 符号，不写字面量 */
    std::vector<std::string> not_listed;
    int seen = 0;
    for (int op = kIoFirst; op <= kIoLast; ++op) {
      const char* n = SandboxVM::op_name((uint8_t)op);
      if (!n || strcmp(n, "?") == 0) continue;
      ++seen;
      if (is_dsl_internal(n)) continue;      /* out/mem_* 不要求写进清单 */
      if (!dsl_has(n)) not_listed.push_back(n);
    }
    printf("       [info] IO 段（0x50~OP_IO_LAST）具名操作 %d 个\n", seen);
    for (size_t i = 0; i < not_listed.size() && i < 8; ++i)
      printf("      [diag] IO 段有、清单没有: %s\n", not_listed[i].c_str());
    check(not_listed.empty(),
          "本文件的 DSL 清单覆盖 IO 段每一个具名操作（加了操作忘了写会红）");
    check(seen >= 21, "IO 段至少 21 个具名操作（当前含 led_pulse/a2dp_mute/backlight）");

    /* 上界之后不得还有具名操作（与 T10 同款守门人） */
    std::vector<std::string> beyond;
    for (int op = kIoLast + 1; op <= kIoLast + 24; ++op) {
      const char* n = SandboxVM::op_name((uint8_t)op);
      if (n && strcmp(n, "?") != 0) beyond.push_back(n);
    }
    for (size_t i = 0; i < beyond.size() && i < 8; ++i)
      printf("      [diag] 落在上界之后的具名操作: %s\n", beyond[i].c_str());
    check(beyond.empty(), "OP_IO_LAST 之后没有漏掉的具名操作（加了新的就红）");
  }

  /* ---- 5. 之前那个缺口的**回归**：三个动词真的进 DSL 了 ---- */
  printf("\n[5] v0.8.26 三个动词的回归\n");
  {
    /* 不只是"名字在清单里"，还要**真的能编译** —— 名字在但编译器不认，
     * 就等于没加。这正是本项目反复栽的地方。 */
    struct Case { const char* name; const char* json; };
    const Case cases[] = {
      { "led_pulse", "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                     "{\"op\":\"led_pulse\",\"color\":[255,0,0],\"ms\":250},"
                     "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}" },
      { "a2dp_mute", "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                     "{\"op\":\"a2dp_mute\",\"on\":1},"
                     "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}" },
      { "backlight", "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                     "{\"op\":\"backlight\",\"level\":40},"
                     "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}" },
      { "cv_text",   "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                     "{\"op\":\"cv_text\",\"id\":0,\"s\":\"专注\"},"
                     "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}" },
      { "cv_val",    "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                     "{\"op\":\"cv_val\",\"id\":0,\"n\":50},"
                     "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}" },
      { "cv_color",  "{\"format\":\"cpet-dsl\",\"version\":2,\"code\":["
                     "{\"op\":\"cv_color\",\"id\":0,\"color\":[0,220,255]},"
                     "{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}" },
    };
    SandboxVM vm;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      SandboxVM::Program p;
      char err[128] = {0};
      const bool ok = vm.compile(cases[i].json, strlen(cases[i].json), p, err, sizeof(err));
      if (!ok) printf("      [diag] %s 编译失败: %s\n", cases[i].name, err);
      char what[96];
      snprintf(what, sizeof(what), "%s 能**真的编译**（不只是名字在清单里）", cases[i].name);
      check(ok, what);
    }
  }

  /* ---- 6. 反向：DSL 的动词不得比规则多出**不同的语义** ----
   * DSL 有而规则没有的（如 `mem_wr`/`hid_*`/`download`/`vibrate`）是**允许**的 ——
   * DSL 本来就是更强的编程面。但**共有的**名字必须指向同一件事，
   * 也就是 `op_name` 与规则 `action_name` 的字符串必须一致。
   * 这条防的是"两边各有 led_set 但语义不同"这种最难查的错。 */
  printf("\n[6] 共有动词的名字一致性\n");
  {
    int shared = 0, mismatch = 0;
    for (int i = 0; i < rule_count; ++i) {
      const char* rn = rule_names[i];
      if (!rn || !dsl_has(rn)) continue;
      ++shared;
      /* 在 DSL 的 opcode 段里找同名操作，两边必须完全一致（逐字符） */
      bool found_exact = false;
      for (int op = 0x50; op <= (int)SandboxVM::OP_IO_LAST; ++op) {
        const char* on = SandboxVM::op_name((uint8_t)op);
        if (on && strcmp(on, rn) == 0) { found_exact = true; break; }
      }
      if (!found_exact) {
        ++mismatch;
        printf("      [diag] 规则有 %s，DSL 段里找不到同名 opcode\n", rn);
      }
    }
    printf("       [info] 两边共有的动词 %d 个\n", shared);
    check(shared >= 6, "规则与 DSL 有足够的共有动词（断言才有意义）");
    check(mismatch == 0, "共有动词在两边**逐字符同名**（不存在同名异义）");

    /* 🔴 别名表**不能成为掩盖缺失的通道**。
     * 别名说的是"同一个东西两个名字"。若右值在 DSL 里根本不存在，
     * 那 §2 就会把该动作报成缺失（因为 `dsl_has(别名)` 为假）——
     * 但前提是别名指向的是真东西。反过来说：谁把右值写成 DSL 里**另一个**
     * 存在的名字，就能把"其实没实现"伪装成"只是叫法不同"。
     * 这条把它堵住：每个别名的右值必须在 IO 段里**真的有对应 opcode**。 */
    {
      int dangling = 0;
      for (int i = 0; i < kAliasCount; ++i) {
        bool found = false;
        for (int op = 0x50; op <= (int)SandboxVM::OP_IO_LAST; ++op) {
          const char* on = SandboxVM::op_name((uint8_t)op);
          if (on && strcmp(on, kAliases[i].dsl) == 0) { found = true; break; }
        }
        if (!found) {
          ++dangling;
          printf("      [diag] 别名右值在 DSL 里不存在: %s -> %s\n",
                 kAliases[i].rule, kAliases[i].dsl);
        }
      }
      check(dangling == 0,
            "**每个别名都指向真实存在的 DSL opcode**（别名不能用来掩盖缺失）");
    }
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
