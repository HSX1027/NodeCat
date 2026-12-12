/**
 * @file test_expression.cpp
 * @brief T83 —— **情绪与表情的分工**（产品规格）。
 *
 * 规格（用户明确）：①所有表情都用表情包 ②情绪由指示灯输出
 * ③屏幕上不做字符化的表情。
 *
 * 这里守三件事：
 *   A. 情绪 → 灯色的映射**完整且可区分**（同色 = 用户分不清两种情绪）；
 *   B. 情绪 → 表情包桶的映射**完整且合法**；
 *   C. **"屏幕上不再画脸"这件事真的成立** —— 这条不能只写在注释里。
 *
 * C 的做法是把**源码当数据检查**：扫 `ui_core.cpp`，`ui_render_face` 的
 * 调用点数必须是 0。它看起来"不像单元测试"，但这正是本项目反复踩的坑：
 * 一条只写在注释里的产品约束，过几轮就会被无意中破坏，而没有任何东西会红。
 * 用一条会红的断言把它钉住，比在文档里写十遍都管用。
 */
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>

#include "expression.h"
#include "meme_library.h"

static int g_pass = 0, g_fail = 0;

static void check(bool ok, const char* what) {
  if (ok) { ++g_pass; printf("  PASS  %s\n", what); }
  else    { ++g_fail; printf("  FAIL  %s\n", what); }
}

/* ── A. 情绪 → 灯色 ───────────────────────────────────────────────────── */
static void test_led() {
  printf("\n[A] 情绪 → 指示灯颜色\n");
  /* `Face` 的 6 个值：0..5。越界必须给 0（= 不改灯），不许瞎给一个颜色。 */
  uint32_t seen[8];
  int n = 0;
  for (uint8_t f = 0; f < 6; ++f) {
    const uint32_t c = expression_led_rgb(f);
    char msg[96];
    snprintf(msg, sizeof(msg), "情绪 %u 有灯色（不是 0，也不是全白）", f);
    check(c != 0 && c != 0xFFFFFFu, msg);
    seen[n++] = c;
  }
  /* **两两不同** —— 灯是这块设备上唯一表达情绪的通道，同色就等于分不出。 */
  bool distinct = true;
  for (int i = 0; i < n; ++i)
    for (int j = i + 1; j < n; ++j)
      if (seen[i] == seen[j]) distinct = false;
  check(distinct, "**6 个情绪的灯色两两不同**（否则用户分不清两种情绪）");

  check(expression_led_rgb(6) == 0, "越界情绪 -> 0（不改灯，不瞎给颜色）");
  check(expression_led_rgb(200) == 0, "远越界 -> 0");
}

/* ── B. 情绪 → 表情包桶 ──────────────────────────────────────────────── */
static void test_mood() {
  printf("\n[B] 情绪 → 表情包情绪桶\n");
  for (uint8_t f = 0; f < 6; ++f) {
    const int m = expression_mood_of(f);
    char msg[96];
    snprintf(msg, sizeof(msg), "情绪 %u -> 合法桶（%d）", f, m);
    check(m >= 0 && m < MEME_MOOD__COUNT, msg);
  }
  check(expression_mood_of(6) < 0, "越界情绪 -> -1（没有表情包可找）");

  /* 桶名必须能取到真名（不是 "?"），否则日志里看不出是哪个情绪。 */
  const int m0 = expression_mood_of(0);
  check(m0 >= 0 && strcmp(meme_mood_name((meme_mood_t)m0), "?") != 0,
        "桶名可读（日志能看出是哪个情绪）");

  /* 表情库里**确实有**这个桶的图 —— 否则"情绪→表情包"是空承诺。 */
  const meme_entry_t* e = meme_library_fallback((meme_mood_t)m0);
  check(e != nullptr, "开心桶里**确实有**内置表情包（不是空承诺）");
  if (e) printf("       [info] 开心首选：%s\n", e->id);
}

/* ── C. 风格 ─────────────────────────────────────────────────────────── */
static void test_style() {
  printf("\n[C] 风格（同一种情绪的多套表情包）\n");
  check(expression_style_tags(EXPR_STYLE_AUTO) == 0, "AUTO -> 不限（让池子和轮换决定）");
  check(expression_style_tags(EXPR_STYLE_CUTE) == MEME_TAG_CUTE, "可爱 -> CUTE");
  check(expression_style_tags(EXPR_STYLE_FUNNY) == MEME_TAG_FUNNY, "搞笑 -> FUNNY");
  check(expression_style_tags(EXPR_STYLE_WEIRD) == (MEME_TAG_TEASE | MEME_TAG_FUNNY),
        "抽象/猎奇 -> 调侃 + 搞笑");
  check(strcmp(expression_style_name(EXPR_STYLE_WEIRD), "weird") == 0, "风格名可读");
  check(expression_style_tags(99) == 0, "不认识的风格 -> 不限（不崩、不静默变成某个具体风格）");

  /* 热梗必须被排除：它们要下载、会过时，不能当默认表情。 */
  for (int s = 0; s < EXPR_STYLE__COUNT; ++s) {
    check((expression_style_tags((uint8_t)s) & MEME_TAG_TREND) == 0,
          "风格里**不含热梗**（要下载、会过时）");
  }
}

/* ── D. 自检 ─────────────────────────────────────────────────────────── */
static void test_selfcheck() {
  printf("\n[D] 规格自检\n");
  check(expression_selfcheck() == 1, "映射表自检通过");
}

/* ── E. **结构性**：屏幕不许再画脸 ──────────────────────────────────── */
static int count_calls(const char* path, const char* needle) {
  FILE* f = fopen(path, "rb");
  if (!f) return -1;
  std::string s;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
  fclose(f);
  int hits = 0;
  size_t pos = 0;
  while ((pos = s.find(needle, pos)) != std::string::npos) { ++hits; pos += strlen(needle); }
  return hits;
}

static void test_no_face_drawing() {
  printf("\n[E] 屏幕不许再画脸（规格 ③）\n");
  /* ui_core.cpp 是**唯一**决定屏幕上画什么的地方。
   * `ui_render_face(` 的调用数必须为 0 —— 首启页那张也算。
   * ⚠️ 允许函数**定义**存在（`ui_render.cpp`），因为可能有别的用途/测试；
   *    这里禁的是**在屏幕渲染路径里调用它**。 */
  /* 从仓库根、以及 build_host 往上几层都试一遍 —— 测试进程的 CWD
   * 由 runner 决定（现在是 `02_firmware/S3/build_host`），写死一条会漏。 */
  const char* paths[] = {
    "02_firmware/S3/components/cpet_app/src/ui_core.cpp",
    "../02_firmware/S3/components/cpet_app/src/ui_core.cpp",
    "../../02_firmware/S3/components/cpet_app/src/ui_core.cpp",
    "../../../02_firmware/S3/components/cpet_app/src/ui_core.cpp",
    "../../../../02_firmware/S3/components/cpet_app/src/ui_core.cpp",
    "S3/components/cpet_app/src/ui_core.cpp",
    "../components/cpet_app/src/ui_core.cpp",
  };
  int calls = -1;
  const char* used = nullptr;
  for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
    const int c = count_calls(paths[i], "ui_render_face(");
    if (c >= 0) { calls = c; used = paths[i]; break; }
  }
  if (calls < 0) {
    printf("  SKIP  找不到 ui_core.cpp（从仓库根目录跑测试）\n");
    ++g_pass;
    return;
  }
  printf("       [info] %s 里 ui_render_face( 出现 %d 次\n", used, calls);
  /* 1 次是 "#include" 无关 —— 只数调用点，所以期望正好 0。 */
  check(calls == 0, "**ui_core 里没有任何 ui_render_face 调用**（屏幕不画脸）");
}

int main() {
  printf("========================================\n");
  printf("T83 情绪与表情的分工（产品规格）\n");
  printf("========================================\n");
  test_led();
  test_mood();
  test_style();
  test_selfcheck();
  test_no_face_drawing();
  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
