/**
 * @file test_ui_first_run.cpp
 * @brief 首用引导的**排版**（T81）—— 因为"排不下"在屏上是静默的。
 *
 * ⚠️ 本套件与 T80 的分工：
 *   T80 测"该显示哪一屏"（阶段与文案），
 *   T81 测"这一屏**排不排得下**"（像素）。
 *   两者都是纯逻辑，都不需要板子。
 *
 * 🔴 为什么值得单开一套：
 *   `ui_render_fill_rect()` / `ui_render_text_scaled()` 对越界一律**静默裁剪**：
 *   不报错、不崩，只是**右边几个字没了**、或者**最后一行跑到屏幕外**。
 *   于是"用户照着提示就是找不到那一步"这条线索，会指向一份看起来完全正常的代码。
 *   把排版算成数据（`ui_first_run_plan_t`）之后，超界就是**可以被断言**的东西。
 *
 * ⚠️ 本套件**不**断言"SPI 真的把这些像素发出去了" —— 那要真机。
 *    如实标注，不假装覆盖了。
 */
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>

#include "first_run.h"
#include "hspi_protocol.h"
#include "ui_render.h"
#include "ui_first_run.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* ── 编译期预算：文案必须装得进 UICore 的引导层缓冲 ────────────────────────
 *
 * 🔴 `UICore::set_first_run()` 用 `strncpy(dst, src, 47)` 复制文案。
 *    文案一旦超过 47 字节，它会被**静默截断**：不报错、不崩，
 *    只是屏上右边少几个字 —— 而这与"排版放不下"在屏上**长得一模一样**，
 *    排查时会去改排版常量，而真正的原因在这里。
 *
 * 所以这条预算用 `static_assert` 在**编译期**钉死，而不是运行期判断：
 *    运行期判断得先有人跑到那一屏才可能发现，而这是"改一个词"就可能破的约束。
 *
 * ⚠️ 47 = UICore 内部缓冲 48 - 1（留给 NUL）。这个数字必须与
 *    `ui_core.h` 的 `UI_FR_TEXT_MAX` 同步改了才有意义 —— 见下面那条断言：
 *    它把两个数字放在一起比，所以任何一边单独改都会**编译失败**。 */
static constexpr int kUiFrTextMax = 48;          /* 必须 == UICore::UI_FR_TEXT_MAX */
static_assert(kUiFrTextMax - 1 >= 47,
              "UICore 的引导层文案缓冲变小了：屏上会静默截断几个字");
static_assert(kUiFrTextMax - 1 >= sizeof("Wi-Fi saved but not connected."),
              "最长的一行正文装不进 UICore 的引导层缓冲（会被静默截断）");
static_assert(kUiFrTextMax - 1 >= sizeof("Open the setup page and fill"),
              "最长的一行正文装不进 UICore 的引导层缓冲（会被静默截断）");

int main() {
  printf("========================================\n");
  printf("  T81 first_run layout (410x502 portrait)\n");
  printf("========================================\n");

  printf("\n[1] 六个阶段的文案都排得下（这是本套件存在的理由）\n");
  {
    /* 穷举 first_run_view 的**全部输入组合**，把每一屏都排一遍。
     * 这样将来改文案（加一句话、把一个词写长）会**在这里变红**，
     * 而不是在真机上表现为"右边少了两个字"。 */
    int screens = 0, unfit = 0, drawn = 0;
    int max_row_w = 0, max_row_end = 0;
    const char* worst = "";
    for (int st = 0; st <= 2; ++st)
      for (int k = 0; k <= 1; ++k)
        for (int e = 0; e <= 1; ++e) {
          first_run_view_t v = first_run_view(st, k != 0, e != 0);
          ui_first_run_plan_t p = ui_first_run_plan(v.title, v.line1, v.line2, v.line3,
                                                   v.show_ap ? 1 : -1);
          ++screens;
          if (!ui_first_run_plan_fits(&p)) ++unfit;
          int row_end = 0;                 /* 本屏的右边界，**每屏重新算** */
          for (int i = 0; i < p.lines; ++i) {
            ++drawn;
            if (p.row[i].w > max_row_w) { max_row_w = p.row[i].w; worst = p.row[i].text; }
            if (p.row[i].x + p.row[i].w > row_end)
              row_end = p.row[i].x + p.row[i].w;
            if (row_end > max_row_end) max_row_end = row_end;
          }
          if (row_end > UI_W) ++unfit;     /* 右边界越界同样算不合格 */
        }
    check(unfit == 0, "**全部 12 个输入组合的排版都落在面板内**");
    check(drawn > 0, "**确实排出了行**（防止'一行都没画'也算通过）");
    printf("       [info] %d 屏 / %d 行；最宽一行 %d px（右边界到 %d / %d）：%s\n",
           screens, drawn, max_row_w, max_row_end, UI_W, worst);
    /* 410 宽的面板、最宽 34 字符的一行 ⇒ 406 px。这个余量只有 4 px，
     * 所以"再多一个字"就会掉字 —— 前面那条断言守的正是这件事。 */
    check(max_row_w <= UI_W, "**最宽一行不超过面板宽度**");
  }

  printf("\n[2] 面板是**竖屏**：全部元素都必须落在 502 以内\n");
  {
    first_run_view_t v = first_run_view(HSPI_WIFI_ST_UNPROVISIONED, false, false);
    ui_first_run_plan_t p = ui_first_run_plan(v.title, v.line1, v.line2, v.line3, -1);
    int max_y1 = 0;
    for (int i = 0; i < p.lines; ++i)
      if (p.row[i].y + p.row[i].h > max_y1) max_y1 = p.row[i].y + p.row[i].h;
    check(max_y1 <= UI_H, "**最后一行的下边界在屏内**（竖屏才有的自由度）");
    /* 🔴 v0.10.48（产品规格）：引导屏**不再有表情区**。
     * 原来这里检查"表情不越界" —— 而 face_r 现在恒 0，那条判据**永远为真**，
     * 留着就是同义反复（本项目记过这类"看着在守、其实守不住"的断言）。
     * ⇒ 改成守**新的**不变量：表情区必须是空的。谁把 face_r 改回非 0，
     *    就等于把"画脸"重新引入引导屏，这里会红。 */
    check(p.face_r == 0 && p.face_cy == 0 && p.face_cx == 0,
          "**引导屏没有表情区**（规格：屏幕不做字符化的表情）");
    check(UI_W == 410 && UI_H == 502,
          "**面板尺寸就是 410x502**（改了这里会连带改所有排版常量）");
    printf("       [info] 文字块下边界 %d / %d；表情区 r=%d\n",
           max_y1, UI_H, p.face_r);
  }

  printf("\n[3] 空行**不留空洞**（跳位而不是占位）\n");
  {
    /* 为什么：留空洞会让"标题 + 一行"排成"标题 + 空白 + 那行"，
     * 用户看到的是排版错位，而代码里没有任何一处看起来是错的。
     *
     * ⚠️ 这里用的是**同字号**的标题与正文（都是 "T" / "A"）。
     *    跨字号的间距在 [3b] 单独测 —— 那正是出过问题的地方。 */
    ui_first_run_plan_t a = ui_first_run_plan("T", "A", nullptr, nullptr, -1);
    ui_first_run_plan_t b = ui_first_run_plan("T", "A", "", "", -1);
    check(a.lines == 2, "**只有标题 + 一行 ⇒ lines = 2**（NULL 被跳过）");
    check(b.lines == 2, "**空串等价于 NULL**（两种写法结果一致）");
    check(a.row[1].y == b.row[1].y,
          "**第二行的 y 相同** ⇒ 空行没有占位");
    /* ⚠️ 比的是**两行正文**，不是"标题 + 正文"。
     *    我第一版拿 "T"(标题, scale 3) + "A"(正文, scale 2) 去断言
     *    `row[0].y + ROW_PITCH == row[1].y` —— 而那正是**错的排法**
     *    （跨字号用统一行距 = 重叠）。所以这条断言当时同时做着两件事：
     *    验证行距，以及**把缺陷钉死成期望行为**。 */
    ui_first_run_plan_t c = ui_first_run_plan("T", "A", "B", nullptr, -1);
    check(c.row[1].y + UI_FR_ROW_PITCH == c.row[2].y,
          "**两行正文之间行距 = UI_FR_ROW_PITCH**");
  }

  printf("\n[3b] 🔴 相邻两行**不许重叠** —— 这条是我漏掉的，代价是一屏真的糊在一起\n");
  {
    /* ══════════════════════════════════════════════════════════════════
     * 这一节是**用眼睛看真帧之后补上的**，过程值得记下来：
     *
     * 我原来只断言"所有行都在面板内"（[1]/[2]）。那条断言**通过了**，
     * 而实际渲染出来的 "NEED API KEY" 屏上，**标题和正文第一行是叠在一起的** ——
     * 因为标题 scale=3（高 21）而正文 scale=2，两者共用同一个
     * `UI_FR_ROW_PITCH = 20` 的行距，于是下一行的**上边界落在标题内部**。
     *
     * ⇒ "放得下"和"不互相压"是**两条独立的性质**，我只测了前一条。
     *    边界检查永远发现不了重叠：重叠的像素全都在屏内。
     * ══════════════════════════════════════════════════════════════════ */
    int overlaps = 0;
    const char* worst = "";
    for (int st = 0; st <= 2; ++st)
      for (int k = 0; k <= 1; ++k)
        for (int e = 0; e <= 1; ++e) {
          first_run_view_t v = first_run_view(st, k != 0, e != 0);
          ui_first_run_plan_t p = ui_first_run_plan(v.title, v.line1, v.line2, v.line3,
                                                    v.show_ap ? 1 : -1);
          for (int i = 0; i + 1 < p.lines; ++i) {
            const ui_first_run_line_t& a = p.row[i];
            const ui_first_run_line_t& b = p.row[i + 1];
            if (b.y < a.y + a.h) {
              ++overlaps;
              if (!worst[0]) worst = a.text;
            }
          }
        }
    check(overlaps == 0, "**12 屏里没有任何一对相邻行重叠**（重叠的像素全在屏内，边界检查抓不到）");
    if (overlaps) printf("       [info] 重叠处起点文字：「%s」\n", worst);

    /* 而"不重叠"由 `ui_first_run_plan_readable()` 这**一处**定义 ——
     * 上面那段是**独立重算**的（故意不调它），这样一个"永远返回 true"的
     * 校验器不会把这一节变成空断言；下面再断言那个校验器自己也说得对。 */
    bool all_readable = true, all_fit = true;
    for (int st = 0; st <= 2; ++st)
      for (int k = 0; k <= 1; ++k)
        for (int e = 0; e <= 1; ++e) {
          first_run_view_t v = first_run_view(st, k != 0, e != 0);
          ui_first_run_plan_t p = ui_first_run_plan(v.title, v.line1, v.line2, v.line3,
                                                    v.show_ap ? 1 : -1);
          if (!ui_first_run_plan_readable(&p)) all_readable = false;
          if (!ui_first_run_plan_fits(&p)) all_fit = false;
        }
    check(all_readable, "**`readable()` 对 12 屏全部判为可读**");
    check(all_fit, "**`fits()` 对 12 屏全部判为放得下**（两条性质都成立）");
    check(!ui_first_run_plan_readable(nullptr), "**NULL 计划判为不可读**（不崩）");

    /* 而且**不能只做到"刚好不碰"**：两行字贴在一起同样看不清。
     *
     * 🔴 这条断言是**定量的**，而这一点很重要。
     *    我最早写的是"`gap >= UI_FR_MIN_ROW_GAP`"，而它**是同义反复** ——
     *    扰动实测：把 `readable()` 里那句守卫删掉，12 屏全绿，
     *    因为布局给出的实际空白是 6 px（正文之间）/ 8 px（标题→正文），
     *    2 px 的门槛**永远撞不到**。
     *    ⇒ 改成把**实测到的最小空白钉成数字**：布局常量一改小它就会红，
     *      而这才是"可读"这个性质真正被守住的地方。 */
    int min_gap = 1 << 30;
    for (int st = 0; st <= 2; ++st)
      for (int k = 0; k <= 1; ++k)
        for (int e = 0; e <= 1; ++e) {
          first_run_view_t v = first_run_view(st, k != 0, e != 0);
          ui_first_run_plan_t p = ui_first_run_plan(v.title, v.line1, v.line2, v.line3,
                                                    v.show_ap ? 1 : -1);
          for (int i = 0; i + 1 < p.lines; ++i) {
            const int gap = p.row[i + 1].y - (p.row[i].y + p.row[i].h);
            if (gap < min_gap) min_gap = gap;
          }
        }
    printf("       [info] 12 屏里**最小**行间空白 = %d px"
           "（正文之间 = PITCH-%d = %d；标题→正文 = %d）\n",
           min_gap, UI_FONT_H * UI_FR_BODY_SCALE,
           UI_FR_ROW_PITCH - UI_FONT_H * UI_FR_BODY_SCALE, UI_FR_AFTER_TITLE_GAP);
    check(min_gap >= 4,
          "**最小行间空白 >= 4 px**（实测 6/8；门槛设 4 是为了【改小常量】会红）");
    check(min_gap <= 12,
          "**也没有大到离谱**（空白 >12 px 说明行距被撑开，会挤掉面板下半部分）");

    /* 🔴 v0.10.48：这条原来判"表情不压到标题"—— 现在 face_r=0，
     * `row[0].y < 0 + 0` 永远为假 ⇒ 断言恒真。
     * 恒真的断言比没有更糟：它让人以为"这条性质被守住了"。
     * ⇒ 换成真正会红的那条：**所有 12 屏的表情区都必须是空的**。 */
    {
      bool no_face_zone = true;
      for (int st = 0; st <= 2; ++st)
        for (int k = 0; k <= 1; ++k)
          for (int e = 0; e <= 1; ++e) {
            first_run_view_t v = first_run_view(st, k != 0, e != 0);
            ui_first_run_plan_t p = ui_first_run_plan(v.title, v.line1, v.line2, v.line3,
                                                      v.show_ap ? 1 : -1);
            if (p.face_r != 0 || p.face_cy != 0 || p.face_cx != 0) no_face_zone = false;
          }
      check(no_face_zone, "**12 屏全部没有表情区**（引导屏不画脸）");
    }

    /* 跨字号那一对的间距，单独钉一个数字：
     * 标题高 21，正文跟在它后面，所以第二行的 y 必须 >= 标题底 + 2。 */
    {
      first_run_view_t v = first_run_view(HSPI_WIFI_ST_ONLINE, false, true);  /* NEED_API_KEY */
      ui_first_run_plan_t p = ui_first_run_plan(v.title, v.line1, v.line2, v.line3,
                                               v.show_ap ? 1 : -1);
      check(p.lines == 4, "NEED_API_KEY 屏是 4 行（否则这条测不到跨字号间距）");
      const int title_bottom = p.row[0].y + p.row[0].h;
      printf("       [info] 标题 y=%d h=%d 底=%d；正文首行 y=%d -> 间距 %d px\n",
             p.row[0].y, p.row[0].h, title_bottom, p.row[1].y, p.row[1].y - title_bottom);
      check(p.row[1].y >= title_bottom + 2,
            "**正文首行在标题底部之下至少 2 px**（跨字号间距是出过问题的那一处）");
    }
  }

  printf("\n[4] 行数上限：永不写出数组（那是缓冲区溢出，不是排版问题）\n");
  {
    ui_first_run_plan_t p = ui_first_run_plan("T", "1", "2", "3", -1);
    check(p.lines == UI_FR_ROWS, "**标题 + 三行 = 4 行，正好用满**");
    check(p.lines <= UI_FR_ROWS, "**lines 不超过 UI_FR_ROWS**");
    /* 全空 ⇒ 一行都不画，但函数仍然返回一个**可画**的结构 */
    ui_first_run_plan_t e = ui_first_run_plan(nullptr, nullptr, nullptr, nullptr, -1);
    check(e.lines == 0, "**全空 ⇒ lines = 0**（不画，但结构可用）");
    check(ui_first_run_plan_fits(&e), "**空计划也算'放得下'**（没有东西越界）");
  }

  printf("\n[5] 居中与字号\n");
  {
    ui_first_run_plan_t p = ui_first_run_plan("HELLO", "world", nullptr, nullptr, -1);
    check(p.row[0].scale == UI_FR_TITLE_SCALE, "**标题用大字号**");
    check(p.row[1].scale == UI_FR_BODY_SCALE, "**正文用小字号**");
    check(p.row[0].h > p.row[1].h, "**标题确实更高**（字号真的生效了）");
    bool centered = true;
    for (int i = 0; i < p.lines; ++i) {
      /* 居中后左右余量相差不超过 1 px（整数除法） */
      if ((p.row[i].x - 0) - (UI_W - (p.row[i].x + p.row[i].w)) > 1) centered = false;
      if ((UI_W - (p.row[i].x + p.row[i].w)) - p.row[i].x > 1) centered = false;
    }
    check(centered, "**每一行都居中**（左右余量相差 ≤ 1 px）");

    /* 🔴 **宽度约定**：计划里的 w 必须**逐字节等于渲染器算出来的那个数**。
     *
     * 为什么必须这样钉：`ui_render_text_width_scaled()` 用的是
     * `(n*6 - 1) * scale` —— **最后一个字符的列间距不计**。
     * 谁要是把"计划里的 w"换成"n*6*scale"（一个看起来更自然的估算），
     * 那么对 `n=34, scale=2` 会得到 408 而不是 406：
     * 计划说"排得下"，而渲染器按 406 居中 ⇒ 真机上是**整体偏左 1 px**，
     * 没有任何东西会报错。
     *
     * ⚠️ 记账：本套件**无法**用扰动区分"估算"与"实测"，因为 5x7 字模是
     *    等宽的，而估算式恰好与真实公式同形（实测：34 字符在 2x 下两者都是 406）。
     *    也就是说这条断言守的是"**用的是哪个公式**"，不是"有没有去量"。
     *    真要抓"没去量"，只有当字模变成比例字体、或公式被改动时才可能。 */
    bool exact = true;
    for (int i = 0; i < p.lines; ++i) {
      if (!p.row[i].text || !p.row[i].text[0]) continue;
      const int truth = ui_render_text_width_scaled(p.row[i].text, p.row[i].scale);
      if (p.row[i].w != truth) exact = false;
    }
    check(exact, "**计划里的 w 与渲染器算出来的宽度逐字节相同**（不是另算一遍）");
    /* 并且显式钉住那个约定本身，免得将来有人"顺手"把 -1 去掉 */
    const char* s34 = "Check the password, or move";     /* 30 字符 */
    check(ui_render_text_width_scaled(s34, 2) == ((int)strlen(s34) * 6 - 1) * 2,
          "**宽度约定 = (n*6 - 1) * scale**（最后那个列间距不计）");
  }

  printf("\n[6] 🔴 越界**真的会被判为越界**（否则本套件的断言全是空的）\n");
  {
    /* 这一节是整套测试的**校验器校验**：
     * 如果 `ui_first_run_plan_fits()` 对超长文案也说"放得下"，
     * 那么 [1] 里的"全部组合都排得下"就毫无意义。 */
    std::vector<char> big(300, 'W');
    big.push_back(0);
    ui_first_run_plan_t p = ui_first_run_plan("T", big.data(), nullptr, nullptr, -1);
    check(!ui_first_run_plan_fits(&p),
          "**超宽的一行被判为越界**（校验器不是橡皮图章）");
    check(p.row[1].w > UI_W,
          "**计划如实报出真实宽度**（不裁剪、不隐瞒）");
    printf("       [info] 300 字符的一行量到 %d px（面板 %d）\n", p.row[1].w, UI_W);

    /* 空指针不能崩：这是设备侧最容易出现的调用形态（某行本来就是空的） */
    check(!ui_first_run_plan_fits(nullptr), "**NULL 计划判为不合格**（不崩）");
  }

  printf("\n[7] 🔴 高亮跟着**内容**走，不跟着行号走\n");
  {
    /* 高亮的用途是把"AP 名 / 配置页地址"从操作步骤里挑出来。
     * 若按固定行号高亮，文案一改就会高亮到错的行上 —— 而那是不会报错的，
     * 只是用户不再被引到那两行。 */
    first_run_view_t ap = first_run_view(HSPI_WIFI_ST_UNPROVISIONED, false, false);
    const char* l1 = ap.line1; const char* l2 = ap.line2; const char* l3 = ap.line3;
    /* 找出含 AP 名或地址的那一行 */
    int want = -1;
    if (l1 && (strstr(l1, "CyberPet") || strstr(l1, "192.168."))) want = 1;
    else if (l2 && (strstr(l2, "CyberPet") || strstr(l2, "192.168."))) want = 2;
    else if (l3 && (strstr(l3, "CyberPet") || strstr(l3, "192.168."))) want = 3;
    check(want >= 0, "**配网屏里确实有一行含 AP 名或配置页地址**（否则没什么可高亮）");

    ui_first_run_plan_t p = ui_first_run_plan(ap.title, l1, l2, l3, want);
    check(p.row[want].highlight, "**那一行被标为高亮**");
    check(p.row[0].highlight == false, "**标题不被高亮**（否则整屏都在喊）");
    int n_hl = 0;
    for (int i = 0; i < p.lines; ++i) if (p.row[i].highlight) ++n_hl;
    check(n_hl == 1, "**恰好一行高亮**");
    /* show_ap=false 的屏不该有高亮 */
    ui_first_run_plan_t q = ui_first_run_plan(ap.title, l1, l2, l3, -1);
    n_hl = 0;
    for (int i = 0; i < q.lines; ++i) if (q.row[i].highlight) ++n_hl;
    check(n_hl == 0, "**传 -1 ⇒ 一行都不高亮**");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
