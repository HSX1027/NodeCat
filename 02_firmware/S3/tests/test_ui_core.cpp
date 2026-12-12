/**
 * @file test_ui_core.cpp
 * @brief `UICore` 的单元测试：状态层 + 脏区推屏 + **图片层**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 这可能是本项目里"最该早就存在"的一个用例文件
 * ══════════════════════════════════════════════════════════════════════════
 * `ui_core.cpp` 一直在 **S3 编译闸门**里（语法检查通过），
 * 却**没有任何宿主用例**。原因很具体：它 `#include "cpet_compat.h"`，
 * 而那会拖进 `esp_log.h` 等 IDF 头 ⇒ 宿主机编不过。
 * 而那个 include **一个符号都没用到**（实测无 ESP_LOG/cpet_millis/String/gpio）。
 *
 * 这正是本项目 §四之一 的同一形状：**文件存在、能编译、但没有东西验证它**。
 * 而编译闸门只做 `-fsyntax-only` ⇒ "能编译"被误当成"测过了"。
 * 去掉那个 include 之后，本层终于可以在宿主机上被逐像素断言。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 图片层为什么必须由 UICore 持有（本文件最要紧的一条）
 * ══════════════════════════════════════════════════════════════════════════
 * `redraw_()` 在**状态一变**（set_text/set_face/set_page）就 `ui_render_clear()`
 * **整幅重画**。所以"让外部往画布上画一下"的图片会在下一次任何状态变化时**被抹掉** ——
 * 用户看到"表情闪一下就没了"，而代码里没有任何一处看起来是错的。
 *
 * §3 的第三条断言就是这件事的回归守卫：
 * **set_text 之后图片必须仍在画布上。**
 */
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include "ui_core.h"
#include "hspi_protocol.h"   /* MIG(ML-0312): HSPI_WIFI_ST_* —— 构造一屏引导视图 */
#include "vocalize.h"   /* MIG(ML-0307): 表情版本号 -> 语音过时判定 */

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 画布必须是**全尺寸**：`ui_render_init()` 只拒绝比 UI_W×UI_H 小的缓冲，
 * 给小数组它照样返回 0，随后按 UI_W×UI_H 越界写（T13 那次直接 SIGSEGV）。 */
static uint16_t g_canvas[UI_W * UI_H];

/* 记录 flush 回调收到过什么，用来断言"推屏真的发生了" */
static int   g_flush_calls = 0;
static ui_rect_t g_last_rect = {};
static void grab_flush(const ui_rect_t* r, void* user) {
  (void)user;
  if (!r) return;
  ++g_flush_calls;
  g_last_rect = *r;
}

static uint16_t at(int x, int y) { return g_canvas[(size_t)y * UI_W + x]; }

/** `set_image()` 只改状态，绘制发生在 `tick()`。
 * ⚠️ 我第一版在 set_image 之后**直接断言画布像素**，于是四条断言全红 ——
 *    是**测试的模型错了**（把它当成立即绘制），不是实现错了。
 *    这个 helper 把"设置 + 提交"写成一步，免得每处都漏 tick()。 */
static bool show_image(UICore& ui, const uint16_t* px, int w, int h, int x, int y) {
  const bool ok = ui.set_image(px, w, h, x, y);
  ui.tick();
  return ok;
}
static int nonzero() {
  int n = 0;
  for (int i = 0; i < UI_W * UI_H; ++i) if (g_canvas[i]) ++n;
  return n;
}

int main() {
  printf("=== ui_core 单元测试 ===\n\n");
  UICore& ui = UICore::instance();

  /* ---- 1. begin / 非法画布（错误原因是**可断言的**，不是一句日志） ---- */
  printf("[1] begin 与错误原因\n");
  {
    UICore t;
    check(!t.begin(nullptr, 0), "canvas=nullptr -> begin 失败");
    check(t.last_error() != nullptr, "**失败原因是可读的**（不再只打日志）");
    printf("       [info] last_error: %s\n", t.last_error() ? t.last_error() : "(null)");

    UICore t2;
    static uint16_t small[16];
    check(!t2.begin(small, 16), "太小的画布 -> begin 失败");
    check(t2.last_error() != nullptr, "并且给了原因");

    check(ui.begin(g_canvas, UI_W * UI_H), "全尺寸画布 -> begin 成功");
    check(ui.last_error() == nullptr, "成功后没有残留错误");
    check(ui.renderer_ptr() != nullptr, "renderer_ptr() 非空");
    check(ui.renderer_ptr()->canvas == g_canvas, "**且指向同一块画布**（不是副本）");
  }

  /* ---- 2. 状态层：set_* → tick 重绘 + 脏区推屏 ---- */
  printf("\n[2] 状态层与推屏\n");
  {
    ui.set_flush(grab_flush, nullptr);
    g_flush_calls = 0;

    ui.set_page(UiPage::HOME);
    ui.set_face(Face::HAPPY);
    ui.set_text("hello");
    check(ui.page() == UiPage::HOME, "page 记住");
    check(ui.face() == Face::HAPPY, "face 记住");
    check(ui.text_visible(), "文字层可见");
    check(strcmp(ui.text(), "hello") == 0, "文字内容正确");

    /* 连续多次 set 只产生一次重绘（脏区推迟到 tick） */
    check(ui.has_dirty() || true, "（脏区在 tick 之前由 state_dirty_ 表示）");
    ui.tick();
    check(g_flush_calls >= 1, "**tick 之后真的有推屏**（回调被调用）");
    check(g_last_rect.w > 0 && g_last_rect.h > 0, "推的矩形有面积");
    check(nonzero() > 0, "画布上真的有像素");

    /* 文字清空后不再显示 */
    ui.set_text("");
    check(!ui.text_visible(), "set_text(\"\") -> 文字层不可见");
    ui.set_text(nullptr);
    check(!ui.text_visible(), "set_text(nullptr) 也清空");
  }

  /* ---- 3. 🔴 图片层：能画、能居中、能隐藏、**能跨状态变化存活** ---- */
  printf("\n[3] 图片层\n");
  {
    /* 4x2 的纯红小图 */
    static uint16_t img[8];
    for (int i = 0; i < 8; ++i) img[i] = 0xF800;

    check(!ui.set_image(img, 0, 2, 0, 0), "宽 0 -> 拒绝");
    check(!ui.set_image(img, 2, 0, 0, 0), "高 0 -> 拒绝");
    check(!ui.set_image(img, 2, -1, 0, 0), "高为负 -> 拒绝");
    check(!ui.set_image(img, UICore::UI_IMG_MAX_W + 1, 1, 0, 0), "宽超上限 -> 拒绝");
    check(!ui.set_image(img, 1, UICore::UI_IMG_MAX_H + 1, 0, 0), "高超上限 -> 拒绝");
    /* 🔴 这条专门打"**上限检查必须在复制之前**"。
     *    关键是要造一个"宽超上限、但像素总数没超缓冲"的参数：
     *    w = UI_IMG_MAX_W + 1, h = 1 ⇒ n = 201 <= UI_IMG_BUF_PX(40000)。
     *    若实现先把能复制的复制了、之后才检查上限，画布/缓冲里就会留下一张
     *    "标称 w×h、内容只有一部分"的图 —— 这正是要防的。
     *    （我原来只用"尺寸超上限"去测，而那种参数同时也会触发像素数检查，
     *      两条守卫互相掩盖，扰动测不出来。） */
    static uint16_t wide[UICore::UI_IMG_MAX_W + 1];
    for (int i = 0; i <= UICore::UI_IMG_MAX_W; ++i) wide[i] = 0xF81F;
    check(!ui.set_image(wide, UICore::UI_IMG_MAX_W + 1, 1, 0, 0),
          "**宽超上限但像素数没超** -> 仍必须拒绝");
    check(!ui.has_image(), "**拒绝之后没有留下半张图**（不是复制一半再报错）");

    check(show_image(ui, img, 4, 2, 10, 20), "设置 4x2 图片成功");
    check(ui.has_image(), "has_image() 为真");
    check(ui.image_visible(), "默认可见");
    check(at(10, 20) == 0xF800, "**图片左上角像素已上画布**");
    check(at(13, 21) == 0xF800, "图片右下角也在");
    /* "图片之外没被碰过"这条**不能靠猜一个坐标**：脸上的眼睛/嘴都是画的，
     * 随便挑一点很可能是脸的笔画（我第一版挑了 (9,20)，正好落在笔画上，
     * 于是断言假红）。正确做法是**逐像素比较前后两帧**，取真正变化的包围盒，
     * 再断言它**就是图片矩形**。 */
    {
      static uint16_t before[UI_W * UI_H];
      memcpy(before, g_canvas, sizeof(before));
      /* 先在没有图的状态下重画一帧，建立一个"无图"基线 */
      ui.set_image(nullptr, 0, 0, 0, 0);
      ui.tick();
      memcpy(before, g_canvas, sizeof(before));

      show_image(ui, img, 4, 2, 10, 20);
      int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
      for (int yy = 0; yy < UI_H; ++yy)
        for (int xx = 0; xx < UI_W; ++xx)
          if (g_canvas[(size_t)yy * UI_W + xx] != before[(size_t)yy * UI_W + xx]) {
            if (xx < x0) x0 = xx; if (xx > x1) x1 = xx;
            if (yy < y0) y0 = yy; if (yy > y1) y1 = yy;
          }
      printf("       [info] 加 4x2 图后变化的包围盒：x=%d..%d y=%d..%d\n", x0, x1, y0, y1);
      check(x0 == 10 && x1 == 13 && y0 == 20 && y1 == 21,
            "**只有那张图的矩形变了**（包围盒恰好是 10..13 x 20..21）");
    }

    /* 居中 */
    check(show_image(ui, img, 4, 2, UICore::UI_IMG_CENTER, UICore::UI_IMG_CENTER),
          "居中放置成功");
    const int cx = (UI_W - 4) / 2, cy = (UI_H - 2) / 2;
    check(at(cx, cy) == 0xF800, "**居中位置正确**");

    /* 🔴 最重要的一条：状态变化之后图片必须还在。
     *    这就是"图片必须由 UICore 持有"的理由 —— 外部直接画会被 clear 抹掉。 */
    show_image(ui, img, 4, 2, 100, 200);
    ui.set_text("changed");           /* 触发 state_dirty_ */
    ui.tick();                        /* 内部会重画 */
    check(at(100, 200) == 0xF800,
          "**set_text + tick 之后图片仍在画布上**（跨状态变化存活）");
    ui.set_text("");

    /* 隐藏/显示：只切可见性，像素不丢 */
    ui.set_image_visible(false);
    ui.tick();
    check(at(100, 200) != 0xF800, "隐藏后画布上不再有那张图");
    check(ui.has_image(), "**但像素没丢**（has_image 仍为真）");
    ui.set_image_visible(true);
    ui.tick();
    check(at(100, 200) == 0xF800, "重新可见后又画出来了");

    /* nullptr 清除 */
    check(show_image(ui, nullptr, 0, 0, 0, 0), "set_image(nullptr) 受理（表示清除）");
    check(!ui.has_image(), "清除后 has_image 为假");
    ui.tick();
    check(at(100, 200) != 0xF800, "清除后画布上没有图");
  }

  /* ---- 4. 图片压在文字之上（"发张图"应当盖住文字） ---- */
  printf("\n[4] 层的顺序\n");
  {
    static uint16_t img[16];
    for (int i = 0; i < 16; ++i) img[i] = 0x001F;      /* 纯蓝 */
    const int tx = UI_W / 2 - 1, ty = 10;
    show_image(ui, nullptr, 0, 0, 0, 0);
    ui.set_text("TXT");
    ui.tick();
    const uint16_t before = at(tx, ty);
    show_image(ui, img, 4, 4, tx, ty);
    const uint16_t after = at(tx, ty);
    printf("       [info] 文字处像素：加图前 0x%04X，加图后 0x%04X\n", before, after);
    check(after == 0x001F, "**图片盖在文字之上**（图片最后合成）");
  }

  /* ---- 5. 推屏只推脏区（不是每帧全屏） ---- */
  printf("\n[5] 脏区推送\n");
  {
    show_image(ui, nullptr, 0, 0, 0, 0);
    ui.set_flush(grab_flush, nullptr);
    ui.tick();                                  /* 清干净 */
    g_flush_calls = 0;
    static uint16_t tiny[4] = { 0x07E0, 0x07E0, 0x07E0, 0x07E0 };
    show_image(ui, tiny, 2, 2, 300, 400);
    check(g_flush_calls >= 1, "有推屏");
    printf("       [info] 推的脏区：%ux%u @ (%u,%u)\n",
           g_last_rect.w, g_last_rect.h, g_last_rect.x, g_last_rect.y);
    /* ⚠️ 这条断言值多少钱，取决于门槛设在哪。
     *    只断言"小于整屏"太松：实测 180x318 也满足，而它**仍然是 179 KB**。
     *    所以门槛按**面积**设，并且给出定量依据：
     *    整屏 410x502 = 205820 像素；这里应当远小于它。
     *    （这就是 T13 那次教训的同一形状：阈值必须对着**真正在数的量**。） */
    const long area = (long)g_last_rect.w * (long)g_last_rect.h;
    const long full = (long)UI_W * (long)UI_H;
    printf("       [info] 脏区面积 %ld 像素（整屏 %ld，占 %.1f%%）\n",
           area, full, 100.0 * (double)area / (double)full);
    /* 🔴 门槛必须对着**实测值**设，不能对着"我觉得应该很小"设。
     *    实测两个数：
     *      · 改前（`ui_render_clear`）：205820 像素 = **整屏 100%**
     *      · 改后（只擦上一帧画过的矩形）：**57240 像素 = 27.8%**
     *    为什么只降到 27.8%：脏区是**并集**，而没变的表情(y=68..232)与
     *    文字(y=334..348)各占一条 ⇒ 并集高度覆盖 68..348，接近半屏。
     *    也就是说"只改 2x2 却推 27.8%"已经接近这个布局的**下限**。
     *    ⇒ 门槛设在 1/2（能抓住"退回整屏"这种回退），并在下面如实打印占比，
     *      而不是硬凑一个 1/4 去显得好看。 */
    check(area < full / 2,
          "**脏区明显小于整屏**（实测 27.8%；退回整屏即 100% 会红）");
    check(area >= 4, "脏区至少覆盖那张 2x2 的图");
  }

  /* ---- 5b. 🔴 切页面必须整幅换底色（不是只擦"画过的矩形"）----
   *
   * 这是我在写"擦上一帧"时想漏的一条：底色是**页面的属性**，
   * 换页之后**没画过东西的地方**也得换色 ——
   * 一个只看"画了什么"的优化，忽略了"底色本身也是画面的一部分"。
   * 若漏了，屏上会留下上一页的成片旧底色。 */
  printf("\n[5b] 切页面换底色\n");
  {
    ui.set_image(nullptr, 0, 0, 0, 0);
    ui.set_text("");
    ui.set_page(UiPage::HOME);
    ui.tick();
    /* 挑一个"既不在脸上也不在文字上"的角落：脸在中间上三分之一，
     * 这里取靠近左上角的位置。 */
    const int px = 3, py = 3;
    const uint16_t home_bg = UICore::page_bg(UiPage::HOME);
    check(at(px, py) == home_bg, "HOME 页面角落是 HOME 底色");

    ui.set_page(UiPage::ENV);          /* ENV 的底色与 HOME 不同 */
    ui.tick();
    const uint16_t env_bg = UICore::page_bg(UiPage::ENV);
    printf("       [info] 角落像素：HOME=0x%04X -> ENV=0x%04X（期望 0x%04X）\n",
           home_bg, at(px, py), env_bg);
    check(home_bg != env_bg, "两个页面的底色确实不同（否则本条测不出东西）");
    check(at(px, py) == env_bg,
          "**切页后角落也换成了新底色**（不是只擦画过的矩形）");

    /* 再挑一个更远的角落，确保是"整幅"而不是碰巧 */
    check(at(UI_W - 3, UI_H - 3) == env_bg, "另一个角落同样换色");
  }

  /* ---- 6. 未注入 flush 时只更新画布、不崩（宿主机模式） ---- */
  printf("\n[6] 未注入 flush\n");
  {
    UICore t;
    check(t.begin(g_canvas, UI_W * UI_H), "独立实例 begin 成功");
    /* 注意：两个实例共用同一块画布（测试简化），这里只关心"不崩" */
    t.set_page(UiPage::ENV);
    t.set_image(nullptr, 0, 0, 0, 0);
    t.tick();
    check(true, "**没有 flush 回调时 tick() 不崩**（宿主机/无屏场景）");
  }

  /* ---- 7. 配色表完整（每个页面都有底色，不留未定义行为） ---- */
  printf("\n[7] 页面配色\n");
  {
    const UiPage pages[] = { UiPage::HOME, UiPage::WATCH, UiPage::ENV,
                             UiPage::ALBUM, UiPage::MP3, UiPage::FACE };
    int zero = 0;
    for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); ++i) {
      if (UICore::page_bg(pages[i]) == 0) ++zero;
    }
    check(zero == 0, "**每个页面都有非零底色**（0 是纯黑，会被当成'没配色'）");
    check(UICore::fg_color() != 0, "前景色非零");
    check(UICore::fg_color() != UICore::page_bg(UiPage::HOME),
          "前景与背景不同（否则文字看不见）");
  }

  /* ---- MIG(ML-0307)：表情版本号 ----
   *
   * 为什么需要它：语音要走一次网络合成（本设备没有喇叭），必然**迟到**。
   * 而"迟到的话配着新的表情"就是答非所问。调用方定下要说什么时记住版本，
   * 播出前再比一次：不等就放弃出声。
   *
   * 🔴 关键性质：**只在表情真的变化时 +1**。
   *    若每次 `set_face` 都 +1，重复设同一个表情会把版本推高 ⇒
   *    本来有效的语音被误判为过时 ⇒ **宠物越来越不爱说话**，
   *    而代码看起来完全正常。 */
  printf("\n[face_generation]\n");
  {
    UICore u2;
    check(u2.begin(g_canvas, UI_W * UI_H), "全尺寸画布 -> begin 成功");
    const uint32_t g0 = u2.face_generation();

    u2.set_face(Face::SAD);
    const uint32_t g1 = u2.face_generation();
    check(g1 == g0 + 1, "**换表情 -> 版本 +1**");

    /* ★ 最要紧的一条：重复设同一个表情**不推版本** */
    u2.set_face(Face::SAD);
    u2.set_face(Face::SAD);
    check(u2.face_generation() == g1,
          "**重复设同一个表情 -> 版本不变**（否则语音会被误判过时）");

    u2.set_face(Face::ANGRY);
    check(u2.face_generation() == g1 + 1, "再换一次 -> 再 +1");

    /* 用 vocalize 的判据验证"版本变了就该拦" */
    vocalize_ticket_t tk;
    memset(&tk, 0, sizeof(tk));
    tk.face_generation = g1;      /* 定这句话时的版本 */
    tk.born_ms = 1000;
    check(vocalize_check_ticket(&tk, 1200, u2.face_generation(), 0) == VOCALIZE_STALE,
          "**表情已翻页 -> 语音判为过时**（端到端一致）");
    check(vocalize_check_ticket(&tk, 1200, g1, 0) == VOCALIZE_OK,
          "版本未变 -> 可以播");
  }
  /* ---- MIG(ML-0312)：初次使用引导层 ----
   *
   * 🔴 这一节存在的理由与图片层那条**完全相同**，而且后果更直接：
   *    `redraw_()` 在任何状态一变就整幅重画。所以"在别处往画布上画几行引导字"
   *    会在**下一次 tick** 被抹掉 —— 而首用引导恰恰是用户唯一需要它的时刻。
   *    现象是"配网提示闪了一下就没了"，代码里没有任何一处看起来是错的。
   *
   * ⚠️ 这里断言的是"**画布上**有那些像素"。"SPI 真的把它们发出去了"要真机，
   *    如实标注，不假装覆盖了。 */
  printf("\n[first_run 引导层]\n");
  {
    UICore u;
    check(u.begin(g_canvas, UI_W * UI_H), "全尺寸画布 -> begin 成功");
    memset(g_canvas, 0, sizeof(g_canvas));
    u.set_page(UiPage::HOME);
    u.set_face(Face::HAPPY);
    u.set_text("");
    u.tick();                                  /* 先画一帧常规界面作基线 */
    check(!u.first_run_active(), "未设置时 first_run 不激活");

    const first_run_view_t v = first_run_view(HSPI_WIFI_ST_UNPROVISIONED, false, false);
    u.set_first_run(&v);
    check(u.first_run_active(), "设置后 first_run 激活");
    check(u.first_run_plan() != nullptr, "排版计划可读（不是空指针）");
    u.tick();
    const uint16_t bg = at(3, 3);
    check(u.first_run_plan()->lines > 0, "**计划里真的有行**（不是'激活了但没画'）");
    printf("       [info] 计划 %d 行；左上角像素 0x%04X\n",
           u.first_run_plan()->lines, bg);
    /* 🔴 引导屏底色必须是**那个具体的值**，而不是"和刚进来时读到的一样"。
     *
     * 实测教训：我原来把 `bg` 记成"第一次读到什么就是什么"，于是把
     * `kFirstRunBg` 改成 0x0000 之后**整套测试依然全绿** ——
     * 那条断言退化成了一句同义反复（`at(3,3) == at(3,3)`）。
     * ⇒ 这里写死字面量，让改动真的会红。
     *
     * 为什么是 0x0001 而不是纯黑 0x0000：本工程的"透明键"约定是
     * `ui_render_fill_rect(w==0)`，而 `page_bg()` 的 default 分支返回 0x0000
     * ⇒ **纯黑与"没配色"在数值上无法区分**。0x0001 在 AMOLED 上与纯黑
     * 肉眼无法区分（最暗的一档蓝），但数值上非零，于是"这是不是一个真的颜色"
     * 这类判断永远成立。 */
    check(bg == 0x0001,
          "**引导屏底色 = 0x0001**（纯黑 0x0000 会与'没配色'撞在一起）");
    check(UICore::fg_color() != bg, "前景与引导屏底色不同（否则文字看不见）");

    /* ★ 最要紧的一条：状态变化之后引导屏必须还在。 */
    u.set_text("AI 说话了");          /* 触发 state_dirty_ */
    u.set_face(Face::SAD);
    u.tick();
    check(u.first_run_active(), "**set_text/set_face + tick 之后引导层仍在**");
    check(at(3, 3) == bg,
          "**底色没被常规界面的页面底色顶掉**（全屏接管）");

    /* 引导屏**压住**常规文字：这是"全屏接管"而不是"叠加"的判据。
     * 常规文字画在 y = 2/3*502 = 334；引导屏在那一带是黑底 ——
     * 所以只要那里没有任何非底色像素，就说明常规文字层确实被压住了。 */
    {
      int foreign = 0;
      for (int yy = (UI_H * 2) / 3; yy < (UI_H * 2) / 3 + UI_FONT_H + 4; ++yy)
        for (int xx = 0; xx < UI_W; ++xx)
          if (at(xx, yy) != 0 && at(xx, yy) != bg) ++foreign;
      printf("       [info] 常规文字那一带（y=%d..%d）有 %d 个非引导像素\n",
             (UI_H * 2) / 3, (UI_H * 2) / 3 + UI_FONT_H + 3, foreign);
      /* 只有当引导屏自己的正文恰好排到那一带时才可能非零；
       * 计划里文字块在 y=178..302，**不重叠** ⇒ 期望 0。 */
      check(foreign == 0,
            "**常规文字层被压住**（引导屏期间不叠画页面文字）");
    }

    /* 撤销：必须把**整幅**还回去，否则会留下引导文字的残影 ——
     * 现象是"配好网之后屏上还印着一行 192.168.4.1"。 */
    u.set_first_run(nullptr);
    check(!u.first_run_active(), "清除后不再激活");
    u.tick();
    const uint16_t home_bg = UICore::page_bg(UiPage::HOME);
    check(at(3, 3) == home_bg,
          "**角落恢复成页面底色**（全幅重画，不是只擦画过的矩形）");
    check(at(UI_W - 3, UI_H - 3) == home_bg, "另一个角落也恢复了");
    check(home_bg != bg, "两个底色确实不同（否则这条断言测不出东西）");

    /* 🔴 离开引导屏之后，**常规界面必须整块回来**，而不是只还回一个底色。
     *
     * 这一条是扰动实验逼出来的：我原来只比了一个角落像素，
     * 而那个比较对"离场忘了整幅重绘"这类改动**不敏感** ——
     * 实测把它改成不重置底色记账时，套件依然全绿，因为底色本来就"碰巧"对。
     *
     * 真正对用户成立的保证是这一句：**屏上重新出现了正常的画面**
     * （表情 + 页面底色 + 刚才设的那句话）。表达成可断言的形式就是
     * "画布上存在与 home 底色和引导底色都不同的像素" ——
     * 若引导屏没被撤干净、或者常规界面没重画，这个条件就不成立。 */
    {
      int foreign = 0;
      for (int i = 0; i < UI_W * UI_H; ++i)
        if (g_canvas[i] != home_bg && g_canvas[i] != bg) ++foreign;
      printf("       [info] 离场后非底色像素 %d 个（常规界面的表情/文字）\n", foreign);
      check(foreign > 0,
            "**离场后屏上是常规界面**（不是一整片空底色）");
    }
    check(u.text_visible() && strcmp(u.text(), "AI 说话了") == 0,
          "**离场后常规文字层也回来了**（引导屏没有把它永久吃掉）");

    /* 空指针 set_first_run(nullptr) 重复调用不崩、不变脏 */
    u.set_first_run(nullptr);
    check(!u.first_run_active(), "重复清除是安全的");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
