/**
 * @file test_capability_manifest.cpp
 * @brief 能力清单（T55）：清单是**被测试的镜像**，不是另一份真理。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 这一套要钉住的三件事
 * ══════════════════════════════════════════════════════════════════════════
 * ① **镜像一致**：`cap_actions()` / `cap_triggers()` 必须与
 *    `IoRuleEngine` **真的枚举**出来的名字逐名一致（多一个少一个都红）。
 *    这一条让"清单"不会随着引擎变化而静默失准 ——
 *    也正是它让本清单可以被称为"镜像"而不是"重复定义"。
 *
 * ② **完备性**：每一个对 AI 开放的规则动作，都必须在 `SYSTEM_RULE`
 *    提示词里出现。**这是本轮真正补上的那条** ——
 *    在此之前，"规则模式提示词漏了一个动作"没有任何东西会发现：
 *    `test_build_payload.cpp` 只对 **DSL 段**（0x50~OP_IO_LAST）做了这件事，
 *    规则模式的**动作白名单**（`led_set/.../hid_move`）**从来没被核过**。
 *
 * ③ **安全边界**：`system` 与 `timer_set` **不得**出现在提示词里。
 *    它们对 AI 不开放（不该能关机、不该参与基座调度），
 *    而规则引擎**会接受**它们 ⇒ 若提示词里写了，模型就会照写，
 *    AI 产物就真的能关机。这条取舍此前只存在于测试的注释里。
 *
 * ⚠️ 第 ③ 条有个**已知局限**，如实写在下面那条断言旁边：
 *    `strstr` 是**子串**匹配，而 `timer_set` 的**触发类型**里有一个叫
 *    `timer` —— 它是合法的、必须出现在提示词里。
 *    子串匹配不会把 `timer` 误判成 `timer_set`（短的不是长的超串），
 *    所以这里恰好安全；但**反过来不成立**：若将来加一个名字是
 *    另一个的前缀的动作，这条断言就会误报。
 *    所以断言里同时钉住"确实有这两个词"这一事实来源。
 */
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "capability_manifest.h"
#include "io_engine.h"
#include "ai_prompts.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

using namespace ai_prompts;

int main() {
  printf("=== 能力清单（T55）===\n\n");

  const cap_group_t* acts = cap_actions();
  const cap_group_t* trigs = cap_triggers();
  const cap_group_t* ops  = cap_dsl_ops();

  /* ---- 1. 镜像一致：清单 vs 引擎真实枚举 ---- */
  printf("[1] 镜像一致性（承重）\n");
  {
    const char* const* real = IoRuleEngine::action_names_all();
    const int real_n = IoRuleEngine::action_names_count();
    printf("       [info] 引擎动作 %d 个；清单动作 %d 个（其中对 AI 开放 %d 个）\n",
           real_n, acts->count,
           [&]{ int n = 0; for (int i = 0; i < acts->count; ++i) if (acts->items[i].for_ai) ++n; return n; }());

    /* ①a 清单里每一个名字都必须是引擎认识的动作 */
    int bogus = 0;
    for (int i = 0; i < acts->count; ++i) {
      if (cap_find(acts, acts->items[i].name) == nullptr) { ++bogus; continue; }
      bool found = false;
      for (int k = 0; k < real_n; ++k) {
        if (strcmp(real[k], acts->items[i].name) == 0) { found = true; break; }
      }
      if (!found) {
        ++bogus;
        printf("       [diag] 清单里有而引擎没有: %s\n", acts->items[i].name);
      }
    }
    check(bogus == 0, "**清单里没有引擎不认识的动作**（没有写错名字）");

    /* ①b 引擎里每一个动作都必须在清单里 —— 这是"加了动作忘了登记"的守门人 */
    std::vector<std::string> unregistered;
    for (int k = 0; k < real_n; ++k) {
      if (cap_find(acts, real[k]) == nullptr) unregistered.push_back(real[k]);
    }
    for (size_t i = 0; i < unregistered.size() && i < 8; ++i)
      printf("       [diag] 引擎有而清单没有: %s\n", unregistered[i].c_str());
    check(unregistered.empty(),
          "**引擎每个动作都在清单里**（新加动作忘了登记就红）");
    check(acts->count == real_n,
          "**清单规模 == 引擎规模**（两边一一对应，不是子集）");
  }

  /* ---- 2. 🔴 完备性：规则动作必须都写进 SYSTEM_RULE ---- */
  printf("\n[2] 🔴 规则模式提示词的完备性（本轮补上的那条）\n");
  {
    const char* miss = nullptr;
    const int n = cap_check_documented(acts, SYSTEM_RULE, &miss);
    if (n) printf("       [diag] SYSTEM_RULE 未提到 %d 个动作，第一个是: %s\n", n, miss ? miss : "?");
    check(n == 0,
          "**每个对 AI 开放的规则动作都出现在 SYSTEM_RULE 里**");
    /* 反向自检：把提示词换成一段空的，这条必须红 —— 否则它没有区分度。 */
    {
      const char* m2 = nullptr;
      const int n2 = cap_check_documented(acts, "", &m2);
      printf("       [info] 反向自检：空提示词下有 %d 个缺失（应当 > 0）\n", n2);
      check(n2 > 0, "**判据本身有区分度**（空提示词必然全缺）");
    }
  }

  /* ---- 3. 🔴 安全边界：基座专属不得出现在提示词里 ---- */
  printf("\n[3] 🔴 基座专属的能力不得泄漏进提示词\n");
  {
    const char* off = nullptr;
    const int n = cap_check_not_leaked(acts, SYSTEM_RULE, &off);
    if (n) printf("       [diag] SYSTEM_RULE 里出现了不该有的: %s\n", off ? off : "?");
    check(n == 0, "**SYSTEM_RULE 不含 system / timer_set**");
    {
      const char* o2 = nullptr;
      const int n2 = cap_check_not_leaked(acts, SYSTEM_DSL, &o2);
      if (n2) printf("       [diag] SYSTEM_DSL 里出现了不该有的: %s\n", o2 ? o2 : "?");
      check(n2 == 0, "**SYSTEM_DSL 不含 system / timer_set**");
    }
    /* 判据自检：把 `system` 混进文本，必须被认出来 */
    {
      const char* o3 = nullptr;
      const int n3 = cap_check_not_leaked(acts, "then do system now", &o3);
      check(n3 == 1 && o3 && strcmp(o3, "system") == 0,
            "**判据能认出泄漏的 `system`**（否则上面两条是恒真）");
    }
    /* ⚠️ 已知局限：子串匹配。`timer` 是合法触发类型且必须出现，
     *    而它**不是** `timer_set` 的子串关系（短的不会被误判）。
     *    这里把这条事实钉住，免得将来有人以为它覆盖了更一般的情况。 */
    check(strstr(SYSTEM_RULE, "timer") != nullptr,
          "提示词里有合法的 ```timer``` 触发类型（它不被误判成 timer_set）");
    printf("       [info] 局限：子串匹配。若将来出现'一个是另一个前缀'的动作名，这两条会误报。\n");
  }

  /* ---- 4. 触发类型也必须写进提示词 ---- */
  /* ---- 4. 🔴 触发类型：**逐名镜像**（v0.8.82 起可以了） ---- */
  printf("\n[4] 触发类型（逐名镜像 + 完备性）\n");
  {
    /* ⚠️ 上一轮这里只能"间接"守（提示词里必须出现 + 条数 == 5），
     *    因为 `TRIGGER_NAMES` **没有枚举接口** —— 而"提示词漏了某种触发"
     *    这个问题的形状正是**枚举**。v0.8.82 补上了 `trigger_names_all()`，
     *    于是这里升级成与动作表同样的**逐名镜像**。 */
    const char* const* real = IoRuleEngine::trigger_names_all();
    const int real_n = IoRuleEngine::trigger_names_count();
    printf("       [info] 引擎触发类型 %d 种；清单 %d 种\n", real_n, trigs->count);

    int bogus = 0;
    for (int i = 0; i < trigs->count; ++i) {
      if (cap_find(trigs, trigs->items[i].name) == nullptr) { ++bogus; continue; }
      bool found = false;
      for (int k = 0; k < real_n; ++k) {
        if (strcmp(real[k], trigs->items[i].name) == 0) { found = true; break; }
      }
      if (!found) { ++bogus; printf("       [diag] 清单有而引擎没有: %s\n", trigs->items[i].name); }
    }
    check(bogus == 0, "**清单里没有引擎不认识的触发类型**");

    std::vector<std::string> unregistered;
    for (int k = 0; k < real_n; ++k) {
      if (cap_find(trigs, real[k]) == nullptr) unregistered.push_back(real[k]);
    }
    for (size_t i = 0; i < unregistered.size() && i < 8; ++i)
      printf("       [diag] 引擎有而清单没有: %s\n", unregistered[i].c_str());
    check(unregistered.empty(),
          "**引擎每种触发类型都在清单里**（新增一种就红）");
    check(trigs->count == real_n, "**清单规模 == 引擎规模**");

    /* 🔴 顺序也必须一致：`TRIGGER_NAMES` 的**下标即 `TriggerType`**，
     *    而规则注册时用 `find_str` 找到下标再当枚举用（`io_engine.cpp:347`）。
     *    顺序错了 ⇒ 规则注册到**错误的触发类型**上，而**不会报错**。
     *    所以这里逐位比对，不是"集合相同"就够。 */
    {
      int order_bad = 0;
      for (int i = 0; i < trigs->count && i < real_n; ++i) {
        if (strcmp(trigs->items[i].name, real[i]) != 0) {
          ++order_bad;
          printf("       [diag] 顺序不一致 @%d: 清单 %s vs 引擎 %s\n",
                 i, trigs->items[i].name, real[i]);
        }
      }
      check(order_bad == 0,
            "**清单与引擎逐位同序**（下标即 TriggerType，错位不报错）");
    }

    /* 完备性：每一种触发都必须写进提示词（否则 AI 不知道能这么写） */
    const char* miss = nullptr;
    const int n = cap_check_documented(trigs, SYSTEM_RULE, &miss);
    if (n) printf("       [diag] SYSTEM_RULE 未提到 %d 种触发，第一个: %s\n", n, miss ? miss : "?");
    check(n == 0, "**每种触发类型都出现在 SYSTEM_RULE 里**");
  }

  /* ---- 5. DSL 动词的完备性（与 T10 的 0x50 段断言互补） ---- */
  printf("\n[5] DSL 动词的完备性\n");
  {
    const char* miss = nullptr;
    const int n = cap_check_documented(ops, SYSTEM_DSL, &miss);
    if (n) printf("       [diag] SYSTEM_DSL 未提到 %d 个 DSL 动词，第一个: %s\n", n, miss ? miss : "?");
    /* ⚠️ `out` / `mem_wr` / `mem_rd` 是**程序自身状态**，不是设备动作。
     *    它们在 DSL 提示词里以"应用私有变量"一段出现，所以 `mem_wr/rd`
     *    会被 `strstr` 找到；而 `out` 可能不在清单里（本清单没收 `out`，
     *    因为它是 VM 内部指令，不是"能力"）。 */
    check(n == 0, "**每个 DSL 动词都出现在 SYSTEM_DSL 里**");
    check(ops->count >= 23, "DSL 动词 >= 23 个（与 T10 的 24 个 IO 段相差 out）");
    printf("       [info] 清单 DSL 动词 %d 个\n", ops->count);
  }

  /* ---- 6. 渲染（供 REPL: CAPS 与将来的工具描述用） ---- */
  printf("\n[6] 渲染\n");
  {
    const size_t need = cap_render(nullptr, 0);
    printf("       [info] 清单渲染需要 %u 字节\n", (unsigned)need);
    check(need > 0, "**cap=0 时返回所需字节数**（调用方据此一次分配够）");

    std::vector<char> buf(need + 1, 0);
    const size_t wrote = cap_render(buf.data(), buf.size());
    check(wrote == need, "**写入长度 == 所需长度**（没有截断）");
    const std::string s(buf.data());
    printf("       [info] %s", s.c_str());
    check(s.find("CAN: ") == 0, "以 CAN: 开头");
    check(s.find("| WHEN: ") != std::string::npos, "含 WHEN: 段");
    check(s.find("| DSL: ") != std::string::npos, "含 DSL: 段");
    check(s.find("NOT: ") != std::string::npos, "含 NOT: 段");
    /* NOT 段**只**含基座专属的两个 —— 早期版本会把整张表再列一遍 */
    {
      const size_t p = s.find("NOT: ");
      const std::string notpart = s.substr(p);
      check(notpart.find("system") != std::string::npos &&
            notpart.find("timer_set") != std::string::npos,
            "**NOT 段列出 system 与 timer_set**");
      check(notpart.find("led_set") == std::string::npos,
            "**NOT 段不含对 AI 开放的项**（早期版本把整表重列了一遍）");
    }
    /* 截断：缓冲不够时返回**所需**长度，而不是"写了一半" */
    {
      char small[16];
      const size_t need2 = cap_render(small, sizeof(small));
      check(need2 == need, "**缓冲不够时仍返回所需长度**（不谎报写完）");
      check(strlen(small) < sizeof(small), "小缓冲仍以 0 结尾（不越界）");
    }
  }

  /* ---- 7. 查询接口 ---- */
  printf("\n[7] 查询\n");
  {
    check(cap_is_for_ai(acts, "led_set") == 1, "led_set 对 AI 开放");
    check(cap_is_for_ai(acts, "system") == 0, "**system 不对 AI 开放**");
    check(cap_is_for_ai(acts, "timer_set") == 0, "**timer_set 不对 AI 开放**");
    check(cap_is_for_ai(acts, "no_such_action") == 0,
          "**未知名字 = 不开放**（默认放行会让'忘了登记'变成'自动开放'）");
    check(cap_find(acts, "system") != nullptr &&
          cap_find(acts, "system")->reason != nullptr,
          "**每个基座专属项都有理由**（理由缺失等于没记取舍）");
    /* 每一个 for_ai == 0 的项都必须有 reason */
    int no_reason = 0;
    const cap_group_t* gs[3] = { acts, trigs, ops };
    for (int gi = 0; gi < 3; ++gi) {
      for (int i = 0; i < gs[gi]->count; ++i) {
        if (!gs[gi]->items[i].for_ai && gs[gi]->items[i].reason == nullptr) {
          ++no_reason;
          printf("       [diag] %s 没有理由\n", gs[gi]->items[i].name);
        }
      }
    }
    check(no_reason == 0, "**所有基座专属项都写明了理由**");
    check(cap_total_items() > 0 && cap_total_for_ai() > 0 &&
          cap_total_for_ai() <= cap_total_items(),
          "规模自洽（0 < 开放数 <= 总数）");
    printf("       [info] 清单共 %d 项，其中对 AI 开放 %d 项\n",
           cap_total_items(), cap_total_for_ai());
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
