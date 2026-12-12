/**
 * @file test_trend_hint.cpp
 * @brief `trend:<情绪>[:<标签>]` 选择器解析（T76）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这一套存在
 * ══════════════════════════════════════════════════════════════════════════
 * 这段原本是 `hal_bridge.cpp` 里 `resolve_trend_hint()` 的前半段（main 侧 ⇒ 零断言），
 * 而它把**三种完全不同的失败**混成同一个 `false`：
 *
 * | 实际原因 | 该改什么 |
 * |---|---|
 * | 语法不对 | 改**选择器写法** |
 * | 名字不认识 | 改**名字拼写** |
 * | 情绪认识、但索引里没条目 | 改**素材索引**（不是选择器！）|
 *
 * ⇒ **报错指错方向**。本套件钉住前两种必须**分开**，
 *    第三种（索引没有）由 `meme_fetch_resolve` 报，不在这里。
 *
 * 🔴 另有一条**静默改义**的截断：标签超长时原实现用 `snprintf` 悄悄截断，
 *    而截断后的串**可能恰好是另一个合法标签名** ⇒
 *    **选择器会静默地下到另一类图上**。本套件专门钉这一条。
 */
#include <cstdio>
#include <cstring>
#include <string>

#include "trend_hint.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

int main() {
  printf("========================================\n");
  printf("  T76 trend 选择器解析\n");
  printf("========================================\n");

  trend_hint_t h;

  /* ---- 1. 正常形态 ---- */
  printf("\n[1] 正常解析\n");
  {
    check(trend_hint_parse("trend:excited", &h) == TREND_HINT_OK, "trend:excited 成功");
    check(strcmp(h.mood, "excited") == 0, "情绪 = excited");
    check(h.has_tag == 0, "**没有标签**");
    check(h.tag[0] == '\0', "标签为空串");
    check(h.tag_truncated == 0, "未截断");

    check(trend_hint_parse("trend:excited:funny", &h) == TREND_HINT_OK, "带标签成功");
    check(strcmp(h.mood, "excited") == 0, "情绪 = excited");
    check(h.has_tag == 1, "**有标签**");
    check(strcmp(h.tag, "funny") == 0, "标签 = funny");
    check(h.tag_truncated == 0, "未截断");
  }

  /* ---- 2. 不是选择器（正常用法，不是错误）---- */
  printf("\n[2] 不是选择器\n");
  {
    check(trend_hint_parse("plain.jpg", &h) == TREND_HINT_NO_PREFIX, "普通文件名 -> NO_PREFIX");
    check(trend_hint_parse("", &h) == TREND_HINT_NO_PREFIX, "空串 -> NO_PREFIX");
    check(trend_hint_parse(nullptr, &h) == TREND_HINT_NO_PREFIX, "**NULL -> NO_PREFIX（不崩）**");
    /* ⚠️ 必须是**前缀**比较，不是"包含" */
    check(trend_hint_parse("xtrend:a", &h) == TREND_HINT_NO_PREFIX,
          "**xtrend:a -> NO_PREFIX**（前缀比较，不是子串搜索）");
    check(trend_hint_parse(" trend:a", &h) == TREND_HINT_NO_PREFIX,
          "**前导空格 -> NO_PREFIX**（不做 trim，如实）");
    check(trend_hint_parse("TREND:a", &h) == TREND_HINT_NO_PREFIX,
          "**大写 -> NO_PREFIX**（大小写敏感，如实）");
  }

  /* ---- 3. 🔴 承重：语法错与名字错**必须分开** ---- */
  printf("\n[3] 语法错 vs 名字错（承重）\n");
  {
    check(trend_hint_parse("trend:", &h) == TREND_HINT_EMPTY_MOOD,
          "**trend: -> EMPTY_MOOD**（不是笼统的失败）");
    check(trend_hint_parse("trend::funny", &h) == TREND_HINT_EMPTY_MOOD,
          "**trend::funny -> EMPTY_MOOD**（情绪为空，标签不救它）");

    /* 三种状态码**互不相等** —— 这是"分开"的可断言形式 */
    const trend_hint_status_t a = trend_hint_parse("plain", &h);
    const trend_hint_status_t b = trend_hint_parse("trend:", &h);
    const trend_hint_status_t c = trend_hint_parse("trend:waytoolongmoodnameherexxxxxxxxxx", &h);
    check(a != b && b != c && a != c,
          "**三个失败码两两不同** ⇒ 调用方能分别给出不同的修改建议");
    printf("       [info] %s / %s / %s\n",
           trend_hint_status_name(a), trend_hint_status_name(b), trend_hint_status_name(c));
  }

  /* ---- 4. 🔴 承重：情绪名过长**拒绝**，不截断 ---- */
  printf("\n[4] 情绪名过长（承重）\n");
  {
    /* 恰好放得下：TREND_HINT_MOOD_CAP-1 个字符 */
    std::string fits(TREND_HINT_MOOD_CAP - 1, 'm');
    std::string sel = "trend:" + fits;
    check(trend_hint_parse(sel.c_str(), &h) == TREND_HINT_OK,
          "**恰好放得下的情绪名 -> OK**（边界不是差一）");
    check(strlen(h.mood) == TREND_HINT_MOOD_CAP - 1, "完整保留");

    std::string too(TREND_HINT_MOOD_CAP, 'm');
    std::string sel2 = "trend:" + too;
    check(trend_hint_parse(sel2.c_str(), &h) == TREND_HINT_MOOD_TOO_LONG,
          "**超一个字符 -> MOOD_TOO_LONG**（拒绝，不截断）");
    check(h.mood[0] == '\0',
          "**拒绝时不留半截情绪名**（否则会被当成一个'不认识的名字'报出去）");
  }

  /* ---- 5. 🔴🔴 承重：标签截断必须**报告**（本套件最重要的三条）---- */
  printf("\n[5] 标签截断必须报告（承重）\n");
  {
    /* 恰好放得下 */
    std::string tfits(TREND_HINT_TAG_CAP - 1, 't');
    std::string s1 = "trend:a:" + tfits;
    check(trend_hint_parse(s1.c_str(), &h) == TREND_HINT_OK, "标签恰好放得下 -> OK");
    check(h.tag_truncated == 0, "**恰好放得下不报截断**（边界不是差一）");
    check(strlen(h.tag) == TREND_HINT_TAG_CAP - 1, "标签完整");

    /* 超长：必须报截断 */
    std::string ttoo(TREND_HINT_TAG_CAP + 30, 't');
    std::string s2 = "trend:a:" + ttoo;
    check(trend_hint_parse(s2.c_str(), &h) == TREND_HINT_OK, "超长标签仍解析成功");
    check(h.tag_truncated == 1,
          "**超长标签 -> tag_truncated = 1**（原实现用 snprintf 静默截断）");
    check(strlen(h.tag) == TREND_HINT_TAG_CAP - 1, "截断后仍 NUL 结尾且在界内");

    /* ⚠️ 为什么这个标志是必要的：构造一个"截断后恰好变成另一个合法标签"的场景。
     *    前缀 63 个 'x'，第 64 个字符是 'a'。截断到 63 后得到全 'x' 串 ——
     *    而"全 x 串"完全可能是一个合法标签名。
     *    ⇒ 若不报告截断，调用方**无法区分**"用户写了这个名字"与"我们改短了"。 */
    std::string trappy(TREND_HINT_TAG_CAP - 1, 'x');
    trappy += "a";                       /* 第 64 个字符 */
    std::string s3 = "trend:a:" + trappy + "more";
    check(trend_hint_parse(s3.c_str(), &h) == TREND_HINT_OK, "陷阱样例解析成功");
    check(h.tag_truncated == 1, "**陷阱样例必须报截断**");
    check(strcmp(h.tag, trappy.substr(0, TREND_HINT_TAG_CAP - 1).c_str()) == 0,
          "截断结果确实等于一个**可能合法的**短名字 ⇒ 不报就会静默改义");
    printf("       [info] 截断成 %u 个 'x'（原本还跟着 'a' 与 more）\n",
           (unsigned)strlen(h.tag));
  }

  /* ---- 6. 尾随冒号 / 多冒号 ---- */
  printf("\n[6] 冒号边界\n");
  {
    check(trend_hint_parse("trend:a:", &h) == TREND_HINT_OK,
          "**trend:a: -> OK**（尾随冒号 = 无标签，与原实现等价）");
    check(h.has_tag == 0, "**尾随冒号不算带标签**（原实现是 colon[1] 判断）");
    check(h.tag[0] == '\0', "标签为空");

    check(trend_hint_parse("trend:a:b:c", &h) == TREND_HINT_OK, "多冒号成功");
    check(strcmp(h.mood, "a") == 0, "情绪 = a");
    check(strcmp(h.tag, "b:c") == 0,
          "**标签 = \"b:c\"**（只按第一个冒号切，后续原样保留）");
  }

  /* ---- 7. NULL 输出 ---- */
  printf("\n[7] NULL 保护\n");
  {
    check(trend_hint_parse("trend:a", nullptr) == TREND_HINT_NO_PREFIX,
          "out = NULL -> 不崩，返回 NO_PREFIX");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
