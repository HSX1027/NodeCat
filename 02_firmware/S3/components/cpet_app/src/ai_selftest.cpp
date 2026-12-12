/**
 * @file ai_selftest.cpp
 * @brief AI 自编程链路自检（纯逻辑实现）。
 */
#include "ai_selftest.h"
#include <string.h>
#include <stdio.h>

const char* ai_selftest_status_name(ai_selftest_status_t s) {
  switch (s) {
    case AI_SELFTEST_PASS: return "PASS";
    case AI_SELFTEST_FAIL: return "FAIL";
    case AI_SELFTEST_SKIP: return "SKIP";
    default:               return "?";
  }
}

static ai_selftest_case_t* add_case(ai_selftest_report_t* r, const char* name) {
  if (r->count >= AI_SELFTEST_MAX_CASES) return nullptr;
  ai_selftest_case_t* c = &r->cases[r->count++];
  memset(c, 0, sizeof(*c));
  snprintf(c->name, sizeof(c->name), "%s", name ? name : "?");
  return c;
}

static void finish(ai_selftest_report_t* r, ai_selftest_case_t* c,
                   ai_selftest_status_t st, const char* detail) {
  if (!c) return;
  c->status = st;
  if (detail) {
    /* ⚠️ 截断**如实反映**（与本项目 `proactive_mailbox` / `dl_request` 同一条约定）。
     *
     * `snprintf` 返回的是**本该写入的长度**，据此能判断是否真的截断了 ——
     * 而原来的写法直接丢弃返回值，于是过长的原因被**静默砍掉尾部**。
     * 对自检来说这尤其糟：detail 装的是"为什么失败"，
     * 而被砍掉的尾部往往正是**真正的原因**（编译器错误码常在末尾）。 */
    const int need = snprintf(c->detail, sizeof(c->detail), "%s", detail);
    if (need >= (int)sizeof(c->detail)) {
      /* 留出省略号的 4 字节（" ..."），并保证结尾 0。 */
      const size_t keep = sizeof(c->detail) - 4u;
      c->detail[keep]     = ' ';
      c->detail[keep + 1] = '.';
      c->detail[keep + 2] = '.';
      c->detail[keep + 3] = '\0';
    } else {
      c->detail[sizeof(c->detail) - 1] = '\0';   /* 显式收尾：不依赖 snprintf 一定写 0 */
    }
  }
  if (st == AI_SELFTEST_PASS)       ++r->passed;
  else if (st == AI_SELFTEST_FAIL)  ++r->failed;
  else                              ++r->skipped;
}

/**
 * 把"编译器给的错误原因"拼成一条可读的 detail。
 *
 * 🔴 为什么需要它，而不是就地 `snprintf(d, sizeof(d), "编译失败: %s", err)`：
 *    那是**真实的缓冲区溢出隐患**，而且正是 `-Wformat-truncation` 报出来的地方 ——
 *    `err[96]` 最坏 95 字节，加前缀 15 字节 = 110 字节，
 *    而 `detail[80]` 只装得下 66 字节 ⇒ **静默截断**，砍掉的正是错误详情的尾部。
 *
 * 做法：先拼进一个**足够大**的局部缓冲（按两端上限算死），
 * 再由 `finish()` 负责按 `detail` 的实际容量处理（截断则加省略号）。
 * ⚠️ 缓冲尺寸用宏算出来而不是写死数字，免得改了一头忘了另一头。
 */
static void fail_compile(ai_selftest_report_t* r, ai_selftest_case_t* c, const char* err) {
  char msg[AI_SELFTEST_COMPILE_MSG_MAX];
  snprintf(msg, sizeof(msg), "编译失败: %s", err ? err : "(无原因)");
  finish(r, c, AI_SELFTEST_FAIL, msg);
}

/* ── 已知的程序与期望值 ────────────────────────────────────────────────────
 * 用**常量** 2 + 3 = 5，而不是 0 或某个"顺手也对"的值：
 * 结果若被写成 0（例如寄存器没初始化、输出没取出），断言必须能看出来。 */
static const char* kGoodArith =
  "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"__selftest_add\",\"code\":["
  "{\"op\":\"loadc\",\"n\":2},{\"op\":\"loadc\",\"n\":3},{\"op\":\"add\"},{\"op\":\"out\"}]}";

/* 走**控制流 + 私有变量**的一段：证明编译器的跳转偏移/变量槽真的可用，
 * 而不只是"顺序算术能跑"。循环 3 次自加 ⇒ 期望 3。
 *
 * ⚠️ 字段名必须与 `sandbox_vm.cpp` 的编译器一致，这是我**写错过的**地方：
 *   · 标签定义用 `"id"`（不是 `"n"`）—— 见 sandbox_vm.cpp 的 `label` 分支
 *   · 跳转目标用 `"target"`（不是 `"n"`）—— 见 `emit_jump(OP_JMP, o["target"]…)`
 *   · `load`/`store` 的键 `"k"` 是**字符串变量名**，不是槽位号
 *   写错时编译能过（未知标签返回 -1 被当成"没有标签"），
 *   到**运行期**才 fault —— 那正是自检要覆盖的形状，但也说明
 *   "自检程序本身写错"与"产品坏了"在结果上长得很像。 */
/* MIG(ML-0287)：`vibrate` 动词必须**真的能编译**。
 *
 * 为什么值得进自检：这个动词的硬件路径（`power_vibrate`）早就存在，
 * 但沙盒里**没有动词** —— 属于"能力在、AI 不知道"（本项目第 10 次）。
 * 自检里放一条，可以保证**以后谁再动 opcode 表**时，
 * "AI 能表达震动"这件事不会悄悄失效。
 *
 * 断言的是"编译通过"而不是"马达真的震了"：自检**不得有副作用**
 * （用户可能随时跑 `SELFTEST`），所以只验证到编译这一层。 */
static const char* kGoodVibrate =
  "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"__selftest_vib\",\"code\":["
  "{\"op\":\"vibrate\",\"ms\":120},{\"op\":\"loadc\",\"n\":1},{\"op\":\"out\"}]}";

static const char* kGoodLoop =  "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"__selftest_loop\",\"code\":["
  "{\"op\":\"loadc\",\"n\":0},{\"op\":\"store\",\"k\":\"sum\"},"
  "{\"op\":\"loadc\",\"n\":3},{\"op\":\"store\",\"k\":\"i\"},"
  "{\"op\":\"label\",\"id\":\"L\"},"
  "{\"op\":\"load\",\"k\":\"i\"},{\"op\":\"jz\",\"target\":\"E\"},"
  "{\"op\":\"load\",\"k\":\"sum\"},{\"op\":\"loadc\",\"n\":1},{\"op\":\"add\"},"
  "{\"op\":\"store\",\"k\":\"sum\"},"
  "{\"op\":\"load\",\"k\":\"i\"},{\"op\":\"loadc\",\"n\":1},{\"op\":\"sub\"},"
  "{\"op\":\"store\",\"k\":\"i\"},"
  "{\"op\":\"jmp\",\"target\":\"L\"},"
  "{\"op\":\"label\",\"id\":\"E\"},"
  "{\"op\":\"load\",\"k\":\"sum\"},{\"op\":\"out\"}]}";

/* 坏输入：未知 opcode。必须被编译器**拒绝** —— 否则沙盒就形同虚设。 */
static const char* kBadOpcode =
  "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"__bad\",\"code\":[{\"op\":\"format_c_drive\"}]}";

/* 坏输入：跳转到不存在的标签。必须被拒绝（否则运行期才会 fault）。 */
static const char* kBadLabel =
  "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"__bad\",\"code\":[{\"op\":\"jmp\",\"target\":\"nope\"}]}";

/* 坏输入：`format` 不是 cpet-dsl。
 *
 * ⚠️ 实测发现：**`sandbox_vm.compile()` 根本不看 `format` 字段**（它只取
 *    `doc["code"]`）。所以这一条**不能**用来断言编译器"能挡" ——
 *    第一版我把它放进"编译器必须拒绝"那组，结果自检报了假失败。
 *
 *    真正检查 `format` 的是入口校验 `build_payload::validate()`。
 *    这本身是**分层合理**的（编译器管语法，入口管"这是不是我要的东西"），
 *    但值得写下来：**只调用编译器就绕过了 format 检查**。
 *    所以这条用例改到"入口校验"那组去断言。 */
static const char* kBadFormat =
  "{\"format\":\"not-cpet-dsl\",\"version\":2,\"name\":\"__bad\",\"code\":[{\"op\":\"halt\"}]}";

int ai_selftest_run(const ai_selftest_deps_t* deps, ai_selftest_report_t* out) {
  if (!out) return 0;
  memset(out, 0, sizeof(*out));
  if (!deps) {
    ai_selftest_case_t* c = add_case(out, "deps");
    finish(out, c, AI_SELFTEST_FAIL, "deps == nullptr");
    return 0;
  }

  char err[AI_SELFTEST_ERR_MAX];
  ai_selftest_case_t* c;

  /* ── ① 沙箱：已知算术程序必须编译并跑出**预期结果** ────────────────── */
  if (!deps->compile || !deps->run || !deps->prog_buf) {
    c = add_case(out, "sandbox: arithmetic (2+3)");
    finish(out, c, AI_SELFTEST_SKIP, "compile/run 钩子未注入");
  } else {
    c = add_case(out, "sandbox: arithmetic (2+3)");
    err[0] = 0;
    if (!deps->compile(kGoodArith, deps->prog_buf, err, sizeof(err))) {
      fail_compile(out, c, err);
    } else {
      int32_t got = INT32_MIN;
      if (!deps->run(deps->prog_buf, &got)) {
        finish(out, c, AI_SELFTEST_FAIL, "运行报 fault");
      } else if (got != 5) {
        /* 期望 5 而不是"非零"：结果取错（例如没取到 out）会得到 0 或 3，
         * 只断言"非零"会漏掉。 */
        char d[80]; snprintf(d, sizeof(d), "结果 %d，期望 5", (int)got);
        finish(out, c, AI_SELFTEST_FAIL, d);
      } else {
        finish(out, c, AI_SELFTEST_PASS, "2+3=5");
      }
    }
  }

  /* ── ② 沙箱：控制流 + 私有变量（循环 3 次）────────────────────────── */
  if (!deps->compile || !deps->run || !deps->prog_buf) {    c = add_case(out, "sandbox: loop + mem (3)");
    finish(out, c, AI_SELFTEST_SKIP, "compile/run 钩子未注入");
  } else {
    c = add_case(out, "sandbox: loop + mem (3)");
    err[0] = 0;
    if (!deps->compile(kGoodLoop, deps->prog_buf, err, sizeof(err))) {
      fail_compile(out, c, err);
    } else {
      int32_t got = INT32_MIN;
      if (!deps->run(deps->prog_buf, &got)) {
        finish(out, c, AI_SELFTEST_FAIL, "运行报 fault");
      } else if (got != 3) {
        char d[80]; snprintf(d, sizeof(d), "结果 %d，期望 3", (int)got);
        finish(out, c, AI_SELFTEST_FAIL, d);
      } else {
        finish(out, c, AI_SELFTEST_PASS, "循环 3 次=3");
      }
    }
  }

  /* ── ②b MIG(ML-0287)：`vibrate` 必须能编译（**无副作用**）───────────
   * 只验证编译这一层，不真的跑：自检**不得有副作用**，
   * 否则用户在半夜跑一次 SELFTEST 会让马达突然震一下。 */
  if (!deps->compile || !deps->prog_buf) {
    c = add_case(out, "sandbox: vibrate verb compiles");
    finish(out, c, AI_SELFTEST_SKIP, "compile 钩子未注入");
  } else {
    c = add_case(out, "sandbox: vibrate verb compiles");
    err[0] = 0;
    if (deps->compile(kGoodVibrate, deps->prog_buf, err, sizeof(err))) {
      finish(out, c, AI_SELFTEST_PASS, "vibrate 动词可用");
    } else {
      fail_compile(out, c, err);
    }
  }

  /* ── ③④⑤ 反向：坏输入必须被**拒绝** ────────────────────────────────
   * 这几条比 ①② 更重要：①② 只证明"能跑"，③④⑤ 才证明"能挡"。
   * 一个失效的校验器会让整套测试静默通过 —— 那正是最危险的形态。 */
  {
    struct NegCase { const char* name; const char* json; };
    const NegCase negs[] = {
      { "reject: bad opcode",  kBadOpcode },
      { "reject: bad label",   kBadLabel  },
    };
    for (size_t i = 0; i < sizeof(negs) / sizeof(negs[0]); ++i) {
      c = add_case(out, negs[i].name);
      if (!deps->compile || !deps->prog_buf) {
        finish(out, c, AI_SELFTEST_SKIP, "compile 钩子未注入");
        continue;
      }
      err[0] = 0;
      if (deps->compile(negs[i].json, deps->prog_buf, err, sizeof(err))) {
        /* 🔴 编译器**接受了**非法程序 —— 这是最严重的自检失败。 */
        finish(out, c, AI_SELFTEST_FAIL, "**错误地被接受**（校验器失效）");
      } else {
        finish(out, c, AI_SELFTEST_PASS, err[0] ? err : "已拒绝");
      }
    }
  }

  /* ── ⑥ 入口校验：坏 payload 必须被拒，好 payload 必须被接受 ──────────
   * 这一组是"AI 产物必被校验"的底线。`format` 的检查就在这一层
   * （编译器不看它 —— 见 kBadFormat 的说明）。 */
  {
    struct EntryCase { const char* name; const char* payload; int must_accept; };
    const EntryCase ents[] = {
      { "entry: accepts valid DSL", kGoodArith,   1 },
      /* MIG(ML-0287)：`vibrate` 也必须**过得了入口校验** ——
       * 编译器认它不代表入口也认（入口才是 AI 产物的第一道门）。 */
      { "entry: accepts vibrate verb", kGoodVibrate, 1 },
      { "entry: rejects junk",      "not json at all", 0 },
      { "entry: rejects bad format", kBadFormat,  0 },
    };
    for (size_t i = 0; i < sizeof(ents) / sizeof(ents[0]); ++i) {
      c = add_case(out, ents[i].name);
      if (!deps->validate) {
        finish(out, c, AI_SELFTEST_SKIP, "validate 钩子未注入");
        continue;
      }
      const int got = deps->validate(ents[i].payload) ? 1 : 0;
      if (got == ents[i].must_accept) {
        finish(out, c, AI_SELFTEST_PASS, ents[i].must_accept ? "已接受" : "已拒绝");
      } else if (ents[i].must_accept) {
        finish(out, c, AI_SELFTEST_FAIL, "**合法 DSL 被拒**");
      } else {
        /* 🔴 最严重的一种：不该接受的被接受了 —— 入口校验失效。 */
        finish(out, c, AI_SELFTEST_FAIL, "**错误地被接受**（入口校验失效）");
      }
    }
  }

  return (out->failed == 0) ? 1 : 0;
}

int ai_selftest_render(const ai_selftest_report_t* rep, char* buf, size_t cap) {
  if (!rep || !buf || cap == 0) return 0;
  int n = 0;
  for (int i = 0; i < rep->count; ++i) {
    const ai_selftest_case_t* c = &rep->cases[i];
    const int w = snprintf(buf + n, cap - (size_t)n, "%s %-30s %s\n",
                           ai_selftest_status_name(c->status), c->name,
                           c->detail[0] ? c->detail : "");
    if (w < 0 || (size_t)w >= cap - (size_t)n) break;   /* 截断即停，不越界 */
    n += w;
  }
  if ((size_t)n < cap) {
    n += snprintf(buf + n, cap - (size_t)n, "-- %d 项：%d 通过 / %d 失败 / %d 跳过\n",
                  rep->count, rep->passed, rep->failed, rep->skipped);
  }
  return n;
}
