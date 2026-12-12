/**
 * @file test_ui_render.cpp
 * @brief UI 像素渲染宿主机单元测试（**纯逻辑，无需屏**）。
 *
 * 为什么值得：`ui_core` 此前只 `Serial.printf("[UI] text=%s")`，也就是说
 * AI 的 `text`/`face`/`page` **从来没有到达屏幕**。补上渲染之后，
 * "画得对不对"这件事可以被逐像素断言，而**只剩 SPI 有没有真发出去**需要真机。
 *
 * 守住的四类错误（都是"看着像没反应"的那类）：
 *   · 字模位序反了（bit0 当最左）⇒ 整屏文字镜像，肉眼像"字库坏了"
 *   · 脏矩形 stride 忘了算 ⇒ 脏区按 w 连续读，把下一行读进来 ⇒ 画面斜切
 *   · 越界绘制不裁剪 ⇒ 脏区被撑到荒谬尺寸，推送时算出错误长度
 *   · 六个表情画得一样 ⇒ 用户"换了表情但没变化"
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
#include "ui_render.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 一块画布（测试里用 vector；设备侧用 PSRAM） */
static std::vector<uint16_t> g_canvas(UI_W * UI_H);
static ui_render_t g_r;

static uint16_t px(int x, int y) { return g_canvas[(size_t)y * UI_W + x]; }

int main() {
  printf("=== ui_render 单元测试（像素渲染）===\n\n");

  check(ui_render_init(&g_r, g_canvas.data(), g_canvas.size()) == 0, "绑定画布成功");
  check(ui_render_init(nullptr, g_canvas.data(), g_canvas.size()) == -1, "空渲染器 -> 拒绝");
  check(ui_render_init(&g_r, nullptr, 10) == -1, "空画布 -> 拒绝");
  check(ui_render_init(&g_r, g_canvas.data(), 10) == -1, "画布过小 -> 拒绝");
  check(ui_render_init(&g_r, g_canvas.data(), g_canvas.size()) == 0, "重新绑定");

  /* ---- 1. 字模位序（bit4 = 最左）---- */
  printf("\n[1] 字模位序与字形\n");
  {
    uint8_t rows[UI_FONT_H];
    ui_render_glyph('A', rows);
    /* generator 里 'A' = 0x04,0x0A,0x11,0x11,0x1F,0x11,0x11 */
    check(rows[0] == 0x04, "'A' 第 1 行 = 0x04（顶点居中）");
    check(rows[4] == 0x1F, "'A' 第 5 行 = 0x1F（横杠满宽）");
    check(rows[1] == 0x0A, "'A' 第 2 行 = 0x0A（两侧）");

    ui_render_glyph(' ', rows);
    bool allzero = true;
    for (int i = 0; i < UI_FONT_H; ++i) if (rows[i]) allzero = false;
    check(allzero, "空格 -> 全 0");

    /* 不可打印字符画成空白，而不是跳过 —— 跳过会让后续字符左移错位 */
    ui_render_glyph('\x01', rows);
    allzero = true;
    for (int i = 0; i < UI_FONT_H; ++i) if (rows[i]) allzero = false;
    check(allzero, "不可打印字符 -> 空白（不跳过，避免排版错位）");

    /* 位序反了的话 'I'（0x0E,0x04,...）第 1 行会变成 0x1C 之类 */
    ui_render_glyph('I', rows);
    check(rows[0] == 0x0E, "'I' 第 1 行 = 0x0E（顶横，验证位序未反）");
  }

  /* ---- 2. 画字：像素落在正确位置 ---- */
  printf("\n[2] 画字定位\n");
  {
    ui_render_clear(&g_r, 0x0000);
    ui_render_clear_dirty(&g_r);
    int w = ui_render_text(&g_r, 10, 20, "I", 0xFFFF);
    check(w == UI_FONT_ADVANCE - 1, "单字符宽度 = ADVANCE-1（末列间距不计）");
    /* 'I' 第 1 行 0x0E = 0b01110 ⇒ x 偏移 1,2,3 点亮，0 与 4 不亮 */
    check(px(10 + 1, 20) == 0xFFFF, "'I' 顶行第 2 列点亮");
    check(px(10 + 3, 20) == 0xFFFF, "'I' 顶行第 4 列点亮");
    check(px(10 + 0, 20) == 0x0000, "'I' 顶行第 1 列不亮");
    check(px(10 + 4, 20) == 0x0000, "'I' 顶行第 5 列不亮");

    /* 越界像素不该被写进画布以外（这里只验证不崩、且边界内的仍在） */
    ui_render_text(&g_r, UI_W - 2, UI_H - 2, "A", 0xFFFF);
    check(true, "贴边绘制不越界崩溃");
  }

  /* ---- 3. 宽度与居中 ---- */
  printf("\n[3] 宽度与居中\n");
  {
    check(ui_render_text_width("") == 0, "空串宽度 0");
    check(ui_render_text_width("A") == UI_FONT_ADVANCE - 1, "1 字符宽度");
    check(ui_render_text_width("AB") == 2 * UI_FONT_ADVANCE - 1, "2 字符宽度");
    check(ui_render_text_width("ABC") - ui_render_text_width("AB") == UI_FONT_ADVANCE,
          "每多一字符宽度恰增 ADVANCE");

    /* 居中：左右留白之差 ≤ 1 像素。
     * 注意这里比的是**墨迹**的左右留白，不是排版盒的 —— 5x7 字形大多不满宽
     * （'I' 只占中间 3 列），按排版盒居中会让文字视觉偏左。
     * 实测差异：按排版盒 = 左199/右201；按墨迹 = ≤1。 */
    ui_render_clear(&g_r, 0x0000);
    ui_render_clear_dirty(&g_r);
    ui_render_text_centered(&g_r, 100, "HI", 0xFFFF);
    int minx = UI_W, maxx = -1;
    for (int y = 100; y < 100 + UI_FONT_H; ++y)
      for (int x = 0; x < UI_W; ++x)
        if (px(x, y)) { if (x < minx) minx = x; if (x > maxx) maxx = x; }
    const int left = minx, right = UI_W - 1 - maxx;
    int diff = left - right; if (diff < 0) diff = -diff;
    check(maxx >= 0 && diff <= 1, "居中后墨迹左右留白差 <= 1 像素");
    printf("       实测：左 %d / 右 %d（墨迹宽 %d）\n", left, right, maxx - minx + 1);

    /* 窄字形也要居中：'!' 只占 1 列，最容易暴露"按排版盒居中"的偏差 */
    ui_render_clear(&g_r, 0x0000);
    ui_render_clear_dirty(&g_r);
    ui_render_text_centered(&g_r, 200, "!", 0xFFFF);
    minx = UI_W; maxx = -1;
    for (int y = 200; y < 200 + UI_FONT_H; ++y)
      for (int x = 0; x < UI_W; ++x)
        if (px(x, y)) { if (x < minx) minx = x; if (x > maxx) maxx = x; }
    diff = minx - (UI_W - 1 - maxx); if (diff < 0) diff = -diff;
    check(diff <= 1, "单列字形 '!' 也居中（窄字形不偏）");
  }

  /* ---- 4. 脏矩形：范围正确、stride 正确 ---- */
  printf("\n[4] 脏矩形与 stride\n");
  {
    ui_render_clear(&g_r, 0x0000);
    check(ui_render_has_dirty(&g_r), "全清之后有脏区");
    ui_render_clear_dirty(&g_r);
    check(!ui_render_has_dirty(&g_r), "清脏之后无脏区");

    ui_render_pixel(&g_r, 5, 7, 0x1234);
    ui_rect_t rc;
    check(ui_render_take_dirty(&g_r, &rc) == 1, "取到脏区");
    check(rc.x == 5 && rc.y == 7 && rc.w == 1 && rc.h == 1, "单像素脏区 = 1x1 @(5,7)");
    /* 关键：stride 必须是整幅画布行距，而不是 w。
     * 错了会把下一行读进来 ⇒ 画面斜切。 */
    check(rc.stride == UI_W, "stride = UI_W（不是 w）");
    check(rc.pixels == g_canvas.data() + (size_t)7 * UI_W + 5, "pixels 指向 (5,7)");

    /* 两次分散绘制 -> 外接矩形覆盖两者 */
    ui_render_clear_dirty(&g_r);
    ui_render_pixel(&g_r, 10, 10, 1);
    ui_render_pixel(&g_r, 30, 40, 1);
    ui_render_take_dirty(&g_r, &rc);
    check(rc.x == 10 && rc.y == 10 && rc.w == 21 && rc.h == 31, "外接矩形覆盖两次绘制");

    /* 行指针验证：按 stride 走，第 n 行第 0 列应命中该行 */
    ui_render_clear(&g_r, 0x0000);
    ui_render_clear_dirty(&g_r);
    ui_render_pixel(&g_r, 100, 200, 0xBEEF);
    ui_render_pixel(&g_r, 101, 201, 0xBEEF);
    ui_render_take_dirty(&g_r, &rc);
    bool rows_ok = true;
    for (int j = 0; j < rc.h; ++j) {
      const uint16_t* rowp = rc.pixels + (size_t)j * rc.stride;
      for (int i = 0; i < rc.w; ++i) {
        const uint16_t expect = px(rc.x + i, rc.y + j);
        if (rowp[i] != expect) rows_ok = false;
      }
    }
    check(rows_ok, "按 stride 逐行读出的像素与画布一致（无斜切）");
  }

  /* ---- 5. 越界裁剪 ---- */
  printf("\n[5] 越界裁剪\n");
  {
    ui_render_clear(&g_r, 0x0000);
    ui_render_clear_dirty(&g_r);
    /* 负坐标 + 超出右下角：脏区必须被裁进画布 */
    ui_render_fill_rect(&g_r, -50, -50, 100, 100, 0x1111);
    ui_rect_t rc;
    check(ui_render_take_dirty(&g_r, &rc) == 1, "负坐标绘制产生脏区");
    check(rc.x == 0 && rc.y == 0, "脏区起点被裁到 (0,0)");
    check(rc.w == 50 && rc.h == 50, "脏区尺寸被裁到 50x50（100-50）");

    ui_render_clear_dirty(&g_r);
    ui_render_fill_rect(&g_r, UI_W - 3, UI_H - 3, 100, 100, 0x2222);
    ui_render_take_dirty(&g_r, &rc);
    check(rc.x == UI_W - 3 && rc.y == UI_H - 3 && rc.w == 3 && rc.h == 3,
          "右下越界被裁到 3x3");

    /* 完全在画布外：不产生脏区 */
    ui_render_clear_dirty(&g_r);
    ui_render_pixel(&g_r, -1, 0, 0x3333);
    ui_render_pixel(&g_r, UI_W, 0, 0x3333);
    ui_render_pixel(&g_r, 0, UI_H, 0x3333);
    check(!ui_render_has_dirty(&g_r), "画布外绘制不产生脏区");
  }

  /* ---- 6. 六个表情必须互不相同（否则"换了表情没变化"）---- */
  printf("\n[6] 表情差异\n");
  {
    /* 对每个表情抓一份小尺寸位图指纹 */
    std::vector<uint32_t> fp;
    for (int f = 0; f < 6; ++f) {
      ui_render_clear(&g_r, 0x0000);
      ui_render_face(&g_r, 100, 100, 30, (uint8_t)f, 0xFFFF);
      uint32_t h = 2166136261u;
      for (int y = 60; y < 145; ++y)
        for (int x = 60; x < 145; ++x) {
          h ^= (uint32_t)px(x, y);
          h *= 16777619u;
        }
      fp.push_back(h);
    }
    bool all_distinct = true;
    for (size_t i = 0; i < fp.size(); ++i)
      for (size_t j = i + 1; j < fp.size(); ++j)
        if (fp[i] == fp[j]) { all_distinct = false; printf("      [diag] 表情 %zu 与 %zu 相同\n", i, j); }
    check(all_distinct, "六个表情两两不同");

    /* 每个表情都必须真的画出东西（不是全空白） */
    bool all_nonempty = true;
    for (int f = 0; f < 6; ++f) {
      ui_render_clear(&g_r, 0x0000);
      ui_render_face(&g_r, 100, 100, 30, (uint8_t)f, 0xFFFF);
      int lit = 0;
      for (int y = 60; y < 145; ++y)
        for (int x = 60; x < 145; ++x) if (px(x, y)) ++lit;
      if (lit < 20) { all_nonempty = false; printf("      [diag] 表情 %d 只画了 %d 个像素\n", f, lit); }
    }
    check(all_nonempty, "每个表情都画出足够像素（非空）");

    /* radius=0 / 负半径 不该崩，也不该画东西 */
    ui_render_clear(&g_r, 0x0000);
    ui_render_clear_dirty(&g_r);
    ui_render_face(&g_r, 50, 50, 0, 0, 0xFFFF);
    check(!ui_render_has_dirty(&g_r), "半径 0 -> 不画（不崩）");
  }

  /* ---- 7. RGB565 打包 ---- */
  printf("\n[7] RGB565\n");
  {
    check(UI_RGB565(255, 0, 0) == 0xF800, "纯红 -> 0xF800");
    check(UI_RGB565(0, 255, 0) == 0x07E0, "纯绿 -> 0x07E0");
    check(UI_RGB565(0, 0, 255) == 0x001F, "纯蓝 -> 0x001F");
    check(UI_RGB565(255, 255, 255) == 0xFFFF, "纯白 -> 0xFFFF");
    check(UI_RGB565(0, 0, 0) == 0x0000, "纯黑 -> 0x0000");
  }

  /* ---- MIG(ML-0291)：位图贴图（表情包 / 相册的共同前置）----
   *
   * 这一组里最容易错的是**负坐标裁剪**：`dst_x = -3` 时若拿它和 `uint16` 比，
   * `-1` 会变成 65535 ⇒ 判定"完全在画布外"而**什么都不画**，
   * 或者反过来把越界地址写进画布。所以专门有一条负坐标用例。 */
  printf("\n[bitmap] 贴图：裁剪 / 缩放 / 抠底\n");
  {
    /* 🔴 画布**必须**是 UI_W×UI_H：`ui_render_init()` 只拒绝**比它小**的缓冲，
     *    给它一块 8x6 的数组它照样返回 0，随后 `ui_render_clear()` 会按
     *    UI_W×UI_H 去写 ⇒ **越界写，实测直接崩（SIGSEGV）**。
     *    第一版我就这么写了，看起来"初始化成功"，其实缓冲区根本不够。
     *    ⇒ 这里统一用一块全尺寸静态画布，并用 UI_W/UI_H 而不是局部常量。 */
    static uint16_t canvas[UI_W * UI_H];
    ui_render_t R;
    check(ui_render_init(&R, canvas, UI_W * UI_H) == 0, "全尺寸画布初始化");
    check(ui_render_init(&R, canvas, 64) == -1, "**太小的画布必须被拒**");
    check(ui_render_init(&R, canvas, UI_W * UI_H) == 0, "重新绑定全尺寸画布");
    const int CW = UI_W;
    /* 贴图前先整屏清成可辨识的底色 */

    /* 源图 4x3，每个像素一个可辨识的值 */
    static uint16_t src[4 * 3];
    for (int i = 0; i < 4 * 3; ++i) src[i] = (uint16_t)(0x100 + i);

    /* ① 点对点拷贝 */
    ui_render_clear(&R, 0);
    int n = ui_render_bitmap(&R, src, 4, 3, 0, 1, 1, 4, 3, UI_TRANSPARENT_NONE);
    check(n == 12, "点对点：写入 12 像素");
    check(canvas[1 * CW + 1] == src[0], "左上角像素正确");
    check(canvas[3 * CW + 4] == src[11], "右下角像素正确");
    check(canvas[0] == 0, "目标矩形之外未被触碰");

    /* ② 透明键：该颜色的像素不写入 */
    ui_render_clear(&R, 0xAAAA);
    n = ui_render_bitmap(&R, src, 4, 3, 0, 0, 0, 4, 3, (uint32_t)src[0]);
    check(n == 11, "抠底：只写入 11 像素（1 个被跳过）");
    check(canvas[0] == 0xAAAA, "**被抠的那个像素保留底色**（没被写）");
    check(canvas[1] == src[1], "其余像素正常写入");

    /* ③ 🔴 负坐标：必须**裁剪**而不是"整块丢弃" */
    ui_render_clear(&R, 0);
    n = ui_render_bitmap(&R, src, 4, 3, 0, -2, -1, 4, 3, UI_TRANSPARENT_NONE);
    /* 可见部分 = x 2..3（2 列）× y 1..2（2 行）= 4 像素 */
    printf("       [info] dst=(-2,-1) 4x3 -> 写入 %d 像素（期望 4）\n", n);
    check(n == 4, "**负坐标被正确裁剪**（不是整块丢弃）");
    check(canvas[0] == src[1 * 4 + 2], "可见区左上角对应源的 (2,1)");

    /* ④ 完全在画布外：合法，写入 0，且**不撑大脏矩形** */
    ui_render_clear(&R, 0);
    ui_render_clear_dirty(&R);
    n = ui_render_bitmap(&R, src, 4, 3, 0, -100, 0, 4, 3, UI_TRANSPARENT_NONE);
    check(n == 0, "完全在左侧画布外 -> 写入 0");
    check(!ui_render_has_dirty(&R), "**没有产生脏矩形**（不该撑大推送区域）");
    n = ui_render_bitmap(&R, src, 4, 3, 0, CW, 0, 4, 3, UI_TRANSPARENT_NONE);
    check(n == 0, "完全在右侧画布外 -> 写入 0");

    /* ⑤ 放大 2x：每个源像素被贴 4 次 */
    ui_render_clear(&R, 0);
    n = ui_render_bitmap(&R, src, 2, 2, 0, 0, 0, 4, 4, UI_TRANSPARENT_NONE);
    check(n == 16, "放大 2x：写入 16 像素");
    check(canvas[0] == src[0] && canvas[1] == src[0], "放大后左上 2 像素同源");
    check(canvas[2 * CW + 0] == src[1 * 2 + 0], "第 2 行取源第 1 行（整数映射）");
    check(canvas[2 * CW + 2] == src[1 * 2 + 1], "第 2 行第 3 列取源 (1,1)");

    /* ⑥ 缩小 2:1：源像素被跳过 */
    ui_render_clear(&R, 0);
    n = ui_render_bitmap(&R, src, 4, 4, 0, 0, 0, 2, 2, UI_TRANSPARENT_NONE);
    check(n == 4, "缩小到 2x2：写入 4 像素");
    check(canvas[0] == src[0], "缩小后左上取源 (0,0)");
    check(canvas[1] == src[2], "缩小后右上取源 (2,0)（**跳过了源像素**）");

    /* ⑦ 源行距 != 宽度（子图） */
    ui_render_clear(&R, 0);
    /* 源是一张 6 宽 2 高的图，只贴它的前 3 列 */
    static uint16_t wide[6 * 2];
    for (int i = 0; i < 6 * 2; ++i) wide[i] = (uint16_t)(0x200 + i);
    n = ui_render_bitmap(&R, wide, 3, 2, 6, 0, 0, 3, 2, UI_TRANSPARENT_NONE);
    check(n == 6, "子图（stride=6, 取 3 列）写入 6 像素");
    check(canvas[0] == wide[0], "子图第 0 行第 0 列正确");
    check(canvas[1 * CW + 0] == wide[6], "**子图第 1 行从 stride 偏移取**（不是第 3 个元素）");

    /* ⑧ 参数非法 */
    ui_render_clear(&R, 0);
    check(ui_render_bitmap(nullptr, src, 4, 3, 0, 0, 0, 4, 3, 0) == -1, "r=nullptr -> -1");
    check(ui_render_bitmap(&R, nullptr, 4, 3, 0, 0, 0, 4, 3, 0) == -1, "src=nullptr -> -1");
    check(ui_render_bitmap(&R, src, 0, 3, 0, 0, 0, 4, 3, 0) == -1, "sw=0 -> -1");
    check(ui_render_bitmap(&R, src, 4, 0, 0, 0, 0, 4, 3, 0) == -1, "sh=0 -> -1");
    check(ui_render_bitmap(&R, src, 4, 3, 0, 0, 0, 0, 3, 0) == -1, "**dw=0 -> -1（不做除零）**");
    check(ui_render_bitmap(&R, src, 4, 3, 0, 0, 0, 4, -1, 0) == -1, "dh<0 -> -1");
  }

  /* ---- fit：等比缩放 + 居中（表情包/相册的正确用法）---- */
  printf("\n[bitmap_fit] 等比缩放与居中\n");
  {
    static uint16_t canvas[UI_W * UI_H];
    ui_render_t R;
    check(ui_render_init(&R, canvas, UI_W * UI_H) == 0, "全尺寸画布");
    const int CW = UI_W;
    static uint16_t src[40 * 20];
    for (int i = 0; i < 40 * 20; ++i) src[i] = (uint16_t)(0x300 + (i & 0xFF));

    /* 宽图放进方框：应按宽度受限 */
    ui_render_clear(&R, 0);
    int n = ui_render_bitmap_fit(&R, src, 40, 20, 0, 60, 60, UI_TRANSPARENT_NONE);
    check(n > 0, "fit 有写入");
    /* 40x20 放进 60x60 -> 受宽度限制 -> 60x30；居中 dy = (UI_H-30)/2 */
    const int dy = (UI_H - 30) / 2;
    const int dx = (UI_W - 60) / 2;
    check(canvas[dy * CW + dx + 1] != 0, "**垂直居中**（从 dy 行开始有内容）");
    check(canvas[(dy - 1) * CW + dx + 1] == 0, "dy 上一行仍是空白（居中正确）");
    /* 🔴 包围盒断言：这才是抓住"fit 溢出"的那条。
     *    我第一版把比较方向写反，40x20 放进 60x60 得到 120x60（宽度溢出），
     *    而只断言"居中行有内容"照样通过。 */
    {
      int bx0 = 1 << 30, by0 = 1 << 30, bx1 = -1, by1 = -1;
      for (int yy = 0; yy < UI_H; ++yy)
        for (int xx = 0; xx < UI_W; ++xx)
          if (canvas[yy * CW + xx]) {
            if (xx < bx0) bx0 = xx; if (xx > bx1) bx1 = xx;
            if (yy < by0) by0 = yy; if (yy > by1) by1 = yy;
          }
      printf("       [info] 40x20 放进 60x60 -> 包围盒 %dx%d\n",
             bx1 - bx0 + 1, by1 - by0 + 1);
      check(bx1 - bx0 + 1 == 60 && by1 - by0 + 1 == 30,
            "**缩放结果严格装进展示区**（60x30，不是溢出的 120x60）");
      check(bx1 < UI_W && by1 < UI_H, "且没有超出画布");
    }

    /* 高图放进方框：应按高度受限 */
    static uint16_t tall[20 * 40];
    for (int i = 0; i < 20 * 40; ++i) tall[i] = (uint16_t)(0x400 + (i & 0xFF));
    ui_render_clear(&R, 0);
    n = ui_render_bitmap_fit(&R, tall, 20, 40, 0, 60, 60, UI_TRANSPARENT_NONE);
    check(n > 0, "高图 fit 有写入");
    /* 20x40 放进 60x60 -> 受高度限制 -> 30x60；居中 dx = (UI_W-30)/2 */
    const int dx2 = (UI_W - 30) / 2;
    check(canvas[(UI_H / 2) * CW + dx2 + 1] != 0, "**水平居中**（从 dx2 列开始有内容）");
    check(canvas[(UI_H / 2) * CW + dx2 - 1] == 0, "dx2 左边一列仍是空白");

    /* 1x1 源图放大到展示区也不崩 */
    static uint16_t one[1] = { 0x7BEF };
    ui_render_clear(&R, 0);
    n = ui_render_bitmap_fit(&R, one, 1, 1, 0, 10, 10, UI_TRANSPARENT_NONE);
    check(n == 100, "1x1 放大到 10x10 -> 100 像素");
    check(ui_render_bitmap_fit(nullptr, one, 1, 1, 0, 10, 10, 0) == -1, "fit r=nullptr -> -1");
    check(ui_render_bitmap_fit(&R, one, 1, 1, 0, 0, 10, 0) == -1, "fit max_w=0 -> -1");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
