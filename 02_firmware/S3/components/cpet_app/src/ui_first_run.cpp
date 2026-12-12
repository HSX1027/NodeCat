/**
 * @file ui_first_run.cpp
 * @brief 首用引导的排版实现。理由与边界见 `ui_first_run.h`。
 */
#include "ui_first_run.h"
#include <string.h>

/* 取一行：空指针一律当"没有这一行"。 */
static const char* nz(const char* s) { return s ? s : ""; }

ui_first_run_plan_t ui_first_run_plan(const char* title,
                                     const char* line1,
                                     const char* line2,
                                     const char* line3,
                                     int highlight_line) {
  ui_first_run_plan_t p;
  memset(&p, 0, sizeof(p));

  /* 🔴 v0.10.48（产品规格）：**这里不再有表情几何。**
   *
   * 原来这里给一张几何脸留位置（cy=98, r=70），标题基线压在它下面（178）。
   * 规格改成「所有表情都以表情包形式输出，屏幕不做字符化的表情」之后，
   * 引导屏**什么都不画**（它也不显示图片层）。
   *
   * 三个量保留但**全部置 0**：
   *   · 置 0 之后 `face_cy + face_r = 0`，于是"表情与文字不许相交"那条判据
   *     **自动成立**，不必再写一个"有没有脸"的分支（分支越多越容易漂）；
   *   · `..._fits()` / `..._readable()` 的判据**一个字都不用改** ——
   *     它们本来就在判"越界/压字"，没有脸自然全过。
   *
   * ⚠️ 结构体字段**不删**：删了会牵动 T81 的用例与序列化形状，
   *    而"表情区（现在为空）"这个语义仍然成立。 */
  p.face_cx = 0;
  p.face_cy = 0;
  p.face_r  = 0;

  const char* body[3];
  body[0] = nz(line1);
  body[1] = nz(line2);
  body[2] = nz(line3);

  const char* t = nz(title);

  /* 从标题往下依次占行。
   * ⚠️ **空行跳过位置**，不留空洞：留空洞会让"标题 + 三行"变成
   *    "标题 + 空 + 空 + 第三行"，用户看到的是排版错位。 */
  int row = 0;
  bool have_prev = false;

  if (t[0] && row < UI_FR_ROWS) {
    ui_first_run_line_t* L = &p.row[row];
    L->text  = t;
    L->scale = UI_FR_TITLE_SCALE;
    /* 用**真实测量宽度**居中，不是估算 —— 见头文件末尾那条记账。 */
    L->w = ui_render_text_width_scaled(t, L->scale);
    L->x = (UI_W - L->w) / 2;
    L->y = UI_FR_TITLE_BASELINE;
    L->h = UI_FONT_H * (int)L->scale;
    L->color = 0;                        /* 0 = 用调用方的 fg_color（标题最亮）*/
    L->highlight = false;
    have_prev = true;
    ++row;
  }

  for (int i = 0; i < 3; ++i) {
    if (!body[i][0]) continue;
    if (row >= UI_FR_ROWS) break;
    ui_first_run_line_t* L = &p.row[row];
    L->scale = UI_FR_BODY_SCALE;
    L->h = UI_FONT_H * (int)L->scale;
    /* 🔴 行的 y **按"上一行的高度"递推**，不能用一个固定行距累加。
     *    理由（实测教训，详见 ui_first_run.h 里 AFTER_TITLE_GAP 那段）：
     *    标题 scale=3 高 **21**，正文 scale=2 高 **14**。若两处都用
     *    `ROW_PITCH=20`，正文首行会落在 `170+20=190`，而标题占到 190（含）
     *    ⇒ 间距 -1 px，两行字**叠在一起** —— 而所有"越界"检查都会通过，
     *    因为重叠的像素全都在屏内。
     *    同字号之间走 ROW_PITCH；跨字号那一处走"上一行总高 + 固定空隙"。 */
    if (!have_prev) {
      L->y = UI_FR_TITLE_BASELINE;
    } else {
      const ui_first_run_line_t& prev = p.row[row - 1];
      if (prev.scale == L->scale) L->y = prev.y + UI_FR_ROW_PITCH;
      else                        L->y = prev.y + prev.h + UI_FR_AFTER_TITLE_GAP;
    }
    L->text  = body[i];
    L->w = ui_render_text_width_scaled(body[i], L->scale);
    L->x = (UI_W - L->w) / 2;
    L->color = UI_FR_BODY_COLOR;
    /* 高亮按**全局行号**（0=标题）判，而不是按正文序号 ——
     * 否则"标题被跳过的屏"会高亮错行。 */
    L->highlight = (highlight_line == row);
    have_prev = true;
    ++row;
  }

  p.lines = row;
  return p;
}

bool ui_first_run_plan_fits(const ui_first_run_plan_t* p) {
  if (!p) return false;
  for (int i = 0; i < p->lines; ++i) {
    const ui_first_run_line_t* L = &p->row[i];
    if (L->x < 0 || L->x + L->w > UI_W) return false;
    if (L->y < 0 || L->y + L->h > UI_H) return false;
  }
  /* 表情：保守地按 cy ± r 判（见 .cpp 顶部记账） */
  if (p->face_cx < 0 || p->face_cx > UI_W) return false;
  if (p->face_cy - p->face_r < 0) return false;
  if (p->face_cy + p->face_r > UI_H) return false;
  return true;
}

bool ui_first_run_plan_readable(const ui_first_run_plan_t* p) {
  if (!p) return false;
  /* 🔴 这条**不能**并进 `..._fits()`：两者是独立的性质。
   *    "所有行都在屏内"与"行与行不互相压"可以**同时为真/一真一假**，
   *    而重叠的像素**全都是屏内像素** ⇒ 边界检查对重叠完全无感。
   *    这就是它单独存在的理由（详见 ui_first_run.h 的 AFTER_TITLE_GAP 记账）。
   *
   * ⚠️ 这里**只判重叠**，不判"空白够不够宽"。
   *    我原来在这里还加了一条"至少 `UI_FR_MIN_ROW_GAP` 空白"的守卫，
   *    而**扰动实测它是空的**：把那一句删掉，12 屏依然全部通过 ——
   *    因为布局实际给出的空白是 6 px（正文之间）与 8 px（标题→正文），
   *    永远撞不到 2 px 这个门槛。那条守卫是**同义反复**（对当前常量恒真），
   *    留着只会让人以为"空白被守住了"。
   *    ⇒ 改成在 T81 里把**实测到的最小空白钉成数字**（那里能随常量变红），
   *      这里只保留真正的不变式：不许重叠。 */
  for (int i = 0; i + 1 < p->lines; ++i) {
    const ui_first_run_line_t& a = p->row[i];
    const ui_first_run_line_t& b = p->row[i + 1];
    if (b.y < a.y + a.h) return false;
  }
  /* 表情与文字块也不许相交：表情下方就是标题，压上去同样是"糊在一起"。 */
  if (p->lines > 0) {
    const int face_bottom = p->face_cy + p->face_r;
    if (p->row[0].y < face_bottom) return false;
  }
  return true;
}
