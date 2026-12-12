/**
 * @file ui_core.cpp
 * @brief UI 渲染内核实现：状态变更 + 脏区推屏。
 */
#include "ui_core.h"
#include <string.h>
/* v0.9.1: for EXT_RAM_BSS_ATTR (static object -> PSRAM). Expands to nothing
 * when PSRAM is disabled, so this stays portable. */
#include "esp_attr.h"
/* ⚠️ 这里**故意不**包含 `cpet_compat.h`（MIG(ML-0293) 去掉的）。
 *    实测本文件**一个符号都没用到**它（无 ESP_LOG / cpet_millis / String / gpio）——
 *    那个 include 是历史遗留。去掉之后 `ui_core.cpp` 才能**在宿主机上编译与测试**；
 *    在此之前它在编译闸门里，却**没有任何宿主用例**
 *    （闸门只做语法检查，于是"能编译"一直被误当成"测过了"）。
 *    与本项目 §四之一 同一形状：**文件存在、能编译、但没有东西验证它**。 */

/* v0.9.1: moved into PSRAM.
 *
 * WHY: `UICore` embeds `image_buf_[UI_IMG_MAX_W * UI_IMG_MAX_H]`, i.e.
 * 200 * 200 * 2 = 80,000 bytes. Because the member is declared `= {}` the object
 * goes to .dram0.DATA rather than .bss, and the map showed `ui_engine` as the
 * single largest entry in .dram0.data at ~80 KB -- the entire section was
 * essentially this one buffer.
 *
 * WHY SAFE: the UI is rendered and flushed from task context. Nothing in the UI
 * path is touched from an interrupt and it is not a DMA target. The canvas
 * itself (`s_ui_canvas`, also 80 KB) has been PSRAM-allocated since it was
 * introduced, so this buffer being in DRAM was an oversight rather than a
 * deliberate choice.
 *
 * This is the same rationale recorded in full at io_engine.cpp. */
EXT_RAM_BSS_ATTR UICore ui_engine;

/* ── 配色 ────────────────────────────────────────────────────────────────
 * 页面底色属于**基座的呈现层**，不是玩法：AI 只说"切到哪个页面"，
 * "这台设备看起来像什么样"是产品的一部分。 */
uint16_t UICore::page_bg(UiPage p) {
  switch (p) {
    case UiPage::HOME:  return UI_RGB565(0x10, 0x14, 0x20);   /* 深蓝黑 */
    case UiPage::WATCH: return UI_RGB565(0x20, 0x10, 0x10);   /* 暖黑  */
    case UiPage::ENV:   return UI_RGB565(0x0C, 0x1A, 0x12);   /* 深绿  */
    case UiPage::ALBUM: return UI_RGB565(0x1A, 0x12, 0x20);   /* 深紫  */
    case UiPage::MP3:   return UI_RGB565(0x10, 0x18, 0x1C);   /* 深青  */
    case UiPage::FACE:  return UI_RGB565(0x18, 0x14, 0x0C);   /* 深棕  */
    default:            return UI_RGB565(0x00, 0x00, 0x00);
  }
}

bool UICore::begin(uint16_t* canvas, size_t canvas_pixels) {
  if (ui_render_init(&r_, canvas, canvas_pixels) != 0) {
    /* 不用 `Serial`：那会让本文件依赖 Arduino 垫层、从而**无法在宿主机编译**。
     * 改成把原因**留在对象里**，由 main 侧打印 —— 依赖方向仍是 main → cpet_app，
     * 而"为什么失败"这件事变得**可被宿主用例断言**（原来是看不见的）。 */
    err_ = "canvas invalid (need 410x502 RGB565; put it in PSRAM on device)";
    ready_ = false;
    return false;
  }
  ready_ = true;
  state_dirty_ = true;
  /* MIG(ML-0312)：换画布 ⇒ 上一帧的记账全部作废。
   * 不重置的话，新画布上第一次 redraw_() 会去"擦"一块它从未画过的矩形，
   * 而那是在**新画布**上填色 —— 结果是一块莫名其妙的色块。 */
  have_prev_bg_ = false;
  prev_face_x1_ = prev_face_y1_ = -1;
  prev_text_x1_ = prev_text_y1_ = -1;
  prev_img_x1_ = prev_img_y1_ = -1;
  err_ = nullptr;
  return true;
}

/* 状态一变就置脏；真正的绘制推迟到 tick()，
 * 于是连续多次 set_* 只产生一次重绘。 */
void UICore::set_page(UiPage p) {
  if (p == page_) return;
  page_ = p;
  state_dirty_ = true;
}

void UICore::set_face(Face f) {
  if (f == face_) return;        /* ⚠️ 提前返回也**不推版本** —— 见头文件 */
  face_ = f;
  ++face_gen_;                   /* MIG(ML-0307)：表情真的变了才推版本 */
  state_dirty_ = true;
}

void UICore::set_text(const char* t) {
  if (!t || !t[0]) {
    /* 空文字 = **不显示文字层**（而不是"显示空串"）：对版面貌似一样，
     * 但语义不同 —— 后者会留一层空内容，将来加背景框就会露出来。 */
    if (!have_text_) return;
    have_text_ = false;
    text_[0] = 0;
    state_dirty_ = true;
    return;
  }
  if (have_text_ && strcmp(text_, t) == 0) return;   /* 内容没变，不重绘 */
  strncpy(text_, t, sizeof(text_) - 1);
  text_[sizeof(text_) - 1] = 0;
  have_text_ = true;
  state_dirty_ = true;
}

void UICore::set_font_size(uint8_t scale) {
  if (scale < 1) scale = 1;
  if (scale > 6) scale = 6;
  if (scale == font_scale_) return;
  font_scale_ = scale;
  state_dirty_ = true;
}

void UICore::set_screensaver_mode(ScreensaverMode m) {
  if (m == screensaver_mode_) return;
  screensaver_mode_ = m;
  state_dirty_ = true;
}

/* v0.10.12: `UICore::set_backlight()` **已删除**。
 * 它只写 `pending_backlight_` / `backlight_pending_`，而这两个字段**无人读**
 * ⇒ 是**静默空操作**。理由与替代路径见 ui_core.h 的说明。 */

/* ── 重画 ─────────────────────────────────────────────────────────────────
 * ⚠️ 这是**整幅重画**，不是增量重绘。对当前需求足够：一次交互改的是
 * 一行字或一张脸，而写画布是内存带宽操作（410×502 ≈ 20 万次赋值，几 ms）。
 * 真正省下来的是**推屏** —— 只把脏区交给 QSPI。
 * 若将来变成逐帧动画，这里要改成只重画变化区域。 */
/** 擦掉一块（用底色填充）。w<=0 表示"上一帧这里什么都没画"。 */
static void erase_rect(ui_render_t* r, uint16_t bg, int x0, int y0, int x1, int y1) {
  if (x1 < x0 || y1 < y0) return;
  ui_render_fill_rect(r, x0, y0, x1 - x0 + 1, y1 - y0 + 1, bg);
}

/* ══════════════════════════════════════════════════════════════════════════
 * MIG(ML-0312)：初次使用引导层
 * ══════════════════════════════════════════════════════════════════════════ */

/* 引导屏的底色。
 *
 * 🔴 为什么是 `0x0001` 而不是**纯黑 `0x0000`** —— 这条是本文件里最容易踩、
 *    又最不容易发现的约定：
 *    `ui_render_fill_rect()` 用 **`w == 0` 表示透明键**（见 ui_render.h），
 *    而 `redraw_()` 判断"要不要整幅重填底色"用的是 `prev_bg_ != bg`。
 *    纯黑在别处被当成 0 值处理（`page_bg()` 的 default 分支就返回 0x0000），
 *    于是"底色是黑"与"没有底色"在数值上无法区分。
 *    `0x0001` 在 AMOLED 上与纯黑**肉眼无法区分**（最暗的一档蓝），
 *    但它在数值上非零 ⇒ 所有"这是不是一个真的颜色"的判断都成立。
 *    代价约等于零，换来的是这类判断永远不需要再想一遍。 */
static const uint16_t kFirstRunBg = 0x0001;

void UICore::set_first_run(const first_run_view_t* v) {
  if (!v) {
    if (!have_fr_) return;
    have_fr_ = false;
    /* 离场时**不需要**专门去"擦残影" —— 这一点我一开始写错了，如实记在这里：
     *
     * 我原来的注释写着"必须重置底色记账，否则会留下引导文字的残影"。
     * 扰动实测**推翻了这条**：把下面这行 `have_prev_bg_ = false;` 删掉之后，
     * 整套 T30 依然全绿。原因是引导屏自己每帧都会
     *   ① 把"上一帧盖住过的整屏"记成待擦矩形（见 draw_first_run_() 里对
     *      `prev_face_x0_..prev_face_x1_` 的用法），② 再用底色把它重填。
     * 于是离场后的那一帧，`redraw_()` 本来就会把整屏擦成页面底色 ——
     * 残影在走到"要不要整幅重填"这个判断**之前**就已经被擦掉了。
     *
     * ⇒ 这行的真正作用是**让记账自洽**（"上一帧底色是 0x0001"这件事在引导层
     *    撤掉之后就不再成立），以及覆盖"换画布/换底色"这类当前测试没走到的路径。
     *    它**不是**残影的守卫；残影的守卫是上面那个全屏擦除矩形。
     *    留着它（代价是一次多余的整幅填充）比删掉好，但不给它派一个
     *    它并没有在干的活。 */
    have_prev_bg_ = false;
    state_dirty_ = true;
    return;
  }

  /* 复制文案（原因见 ui_core.h 的 UI_FR_TEXT_MAX 说明） */
  auto copyN = [](char* dst, const char* src) {
    if (!src) { dst[0] = 0; return; }
    strncpy(dst, src, UICore::UI_FR_TEXT_MAX - 1);
    dst[UICore::UI_FR_TEXT_MAX - 1] = 0;
  };
  copyN(fr_title_, v->title);
  copyN(fr_body_[0], v->line1);
  copyN(fr_body_[1], v->line2);
  copyN(fr_body_[2], v->line3);
  /* `show_ap` ⇒ 把含配网信息的那一行挑出来高亮。
   * ⚠️ 高亮的是**含 AP 名或配置页地址的那一行**，不是"第 N 行"：
   *    文案一改（比如把 AP 名挪到 line1）高亮就会指到错的行上，
   *    而那是**不会报错**的 —— 只是用户不再被引到那两行。 */
  fr_highlight_ = -1;
  if (v->show_ap) {
    for (int i = 0; i < 3; ++i) {
      const char* s = fr_body_[i];
      if (s[0] && (strstr(s, "CyberPet") || strstr(s, "192.168."))) {
        fr_highlight_ = i + 1;   /* +1：行号 0 是标题 */
        break;
      }
    }
  }

  fr_plan_ = ui_first_run_plan(fr_title_, fr_body_[0], fr_body_[1], fr_body_[2],
                               fr_highlight_);
  have_fr_ = true;
  state_dirty_ = true;
}

void UICore::draw_first_run_() {
  /* 底色：整幅重填。去重由 `prev_bg_` 机制负责 —— 引导屏底色与任何页面底色
   * 都不同，所以进入时必然触发一次整幅填；之后每帧 prev_bg_ 相等、不再重填。 */
  const uint16_t bg = kFirstRunBg;
  if (!have_prev_bg_ || prev_bg_ != bg) {
    ui_render_fill_rect(&r_, 0, 0, UI_W, UI_H, bg);
    have_prev_bg_ = true;
    prev_bg_ = bg;
    prev_face_x1_ = prev_face_y1_ = -1;
    prev_text_x1_ = prev_text_y1_ = -1;
    prev_img_x1_ = prev_img_y1_ = -1;
  }

  /* 帧初：把上一帧引导屏**盖住过的整屏**记成"要擦的矩形"。
   * ⚠️ 这正是"全屏接管"的好处：引导屏的覆盖范围**恒等于整屏**，
   *    于是不需要像常规界面那样精确记录表情/文字/图片三块矩形 ——
   *    也就不会出现"少擦了一块、屏上留着上一次的字"这种"记漏一个矩形"的错误。
   *    代价是每帧多填 20 万像素（几 ms，内存带宽）。 */
  erase_rect(&r_, bg, prev_face_x0_, prev_face_y0_, prev_face_x1_, prev_face_y1_);
  prev_face_x0_ = 0; prev_face_y0_ = 0;
  prev_face_x1_ = UI_W - 1; prev_face_y1_ = UI_H - 1;

  /* 🔴 v0.10.48（产品规格）：**引导屏也不画脸。**
   *
   * 原来这里画一张几何脸（"宠物还在，它只是还没法说话"）。
   * 但规格是「所有表情都以表情包形式输出」+「屏幕上不做字符化的表情」——
   * 一张程序化画出来的脸，无论画得多可爱，都属于"用图形拼出来的表情"。
   * 引导屏不显示图片层（一张表情包压住操作步骤只会帮倒忙），
   * 于是这里**什么都不画**：留白比"画一张不符合规格的脸"好。
   *
   * 首启页的版面也因此重排（`ui_first_run.cpp` 里 face_r = 0）。 */

  /* 文字：按计划画。颜色 0 的行表示"用标题色"（见 ui_first_run.cpp）。 */
  const uint16_t hl = UI_RGB565(0xFF, 0xD0, 0x40);   /* 琥珀色：抓注意力又不刺眼 */
  for (int i = 0; i < fr_plan_.lines; ++i) {
    const ui_first_run_line_t* L = &fr_plan_.row[i];
    if (!L->text || !L->text[0] || L->w <= 0) continue;
    const uint16_t c = L->highlight ? hl : (L->color ? L->color : fg_color());
    ui_render_text_scaled(&r_, L->x, L->y, L->text, c, L->scale);
  }
}

void UICore::redraw_(bool full) {
  (void)full;
  if (!ready_) return;

  /* MIG(ML-0312)：引导屏**全屏接管** —— 在所有分支之前先处理它。
   * 放在最前面是有意的：它不需要知道页面/屏保/图片层的任何状态，
   * 而常规界面的任何一条分支都不该在引导屏期间生效。 */
  if (have_fr_) {
    draw_first_run_();
    return;
  }

  const uint16_t bg = page_bg(page_);
  const uint16_t fg = fg_color();

  /* 🔴 **只擦上一帧画过的矩形**，不再 `ui_render_clear()`。
   *
   * 实测差距：只贴一张 2x2 的图，`clear` 版推的脏区是 **410x502**，
   * 而"擦上一帧"版推的是那张图（加上没变的表情/文字）的并集。
   * 这不是微优化 —— `tick()` 里"只推脏区"的整个设计被那次 clear 抵消掉了。 */
  /* 🔴 底色变了（切页面）必须**整幅重填**。
   *    只擦"画过的矩形"是不够的：底色是页面的属性，
   *    换页之后**没画过东西的地方**也要换色，否则屏上会留下上一页的成片旧底色。
   *    这条是我在写"擦上一帧"时想漏的 —— 一个只看"画了什么"的优化，
   *    忽略了"底色本身也是画面的一部分"。 */
  if (!have_prev_bg_ || prev_bg_ != bg) {
    ui_render_fill_rect(&r_, 0, 0, UI_W, UI_H, bg);
    have_prev_bg_ = true;
    prev_bg_ = bg;
    /* 整幅重填已经把上一帧的内容盖掉了，所以那些矩形不必再擦 */
    prev_face_x1_ = prev_face_y1_ = -1;
    prev_text_x1_ = prev_text_y1_ = -1;
    prev_img_x1_ = prev_img_y1_ = -1;
  }
  erase_rect(&r_, bg, prev_face_x0_, prev_face_y0_, prev_face_x1_, prev_face_y1_);
  erase_rect(&r_, bg, prev_text_x0_, prev_text_y0_, prev_text_x1_, prev_text_y1_);
  erase_rect(&r_, bg, prev_img_x0_, prev_img_y0_, prev_img_x1_, prev_img_y1_);
  prev_face_x1_ = prev_face_y1_ = -1;
  prev_text_x1_ = prev_text_y1_ = -1;
  prev_img_x1_ = prev_img_y1_ = -1;

  /* 🔴 v0.10.48（产品规格）：**常规界面也不画脸。**
   *
   * 原来这里按页面中心画一张几何脸（`ui_render_face`）。
   * 规格要求：表情**只能**以表情包（图片层）出现，情绪走**指示灯**，
   * 屏幕上不做任何"用图形拼出来的表情"。
   * ⇒ 这里不再画；表情由 `meme_show` 走图片层，情绪由 `led_set` 走灯。
   *
   * ⚠️ `prev_face_*` 这套擦除记账**留着**：它不是"画脸"，而是
   *    "上一帧画过什么"的通用记录。删掉它反而会让回退更容易出错。
   *    现在它一直是 -1（没画过），擦除是空操作。 */

  if (screensaver_mode_ == ScreensaverMode::CLOCK) {
    /* AMOLED 极简时钟屏保：纯黑底 0x0000 达到 0 像素发光功耗 */
    const uint16_t clock_bg = UI_RGB565(0x00, 0x00, 0x00);
    if (!have_prev_bg_ || prev_bg_ != clock_bg) {
      ui_render_fill_rect(&r_, 0, 0, UI_W, UI_H, clock_bg);
      have_prev_bg_ = true;
      prev_bg_ = clock_bg;
      prev_face_x1_ = prev_face_y1_ = -1;
      prev_text_x1_ = prev_text_y1_ = -1;
      prev_img_x1_ = prev_img_y1_ = -1;
    }
    erase_rect(&r_, clock_bg, prev_face_x0_, prev_face_y0_, prev_face_x1_, prev_face_y1_);
    erase_rect(&r_, clock_bg, prev_text_x0_, prev_text_y0_, prev_text_x1_, prev_text_y1_);
    erase_rect(&r_, clock_bg, prev_img_x0_, prev_img_y0_, prev_img_x1_, prev_img_y1_);
    prev_face_x1_ = prev_face_y1_ = -1;
    prev_text_x1_ = prev_text_y1_ = -1;
    prev_img_x1_ = prev_img_y1_ = -1;

    const char* clk_str = (have_text_ && text_[0]) ? text_ : "12:00";
    const uint8_t scale = (font_scale_ >= 3) ? font_scale_ : 4;
    const int cy = (UI_H - UI_FONT_H * scale) / 2;
    ui_render_text_centered_scaled(&r_, cy, clk_str, fg, scale);
    const int tw = ui_render_text_width_scaled(clk_str, scale);
    const int th = UI_FONT_H * scale;
    prev_text_x0_ = (UI_W - tw) / 2 - 1;
    prev_text_y0_ = cy - 1;
    prev_text_x1_ = prev_text_x0_ + tw + 1;
    prev_text_y1_ = prev_text_y0_ + th + scale;
    return;
  }

  /* 文字层：居中在下三分之一 */
  if (have_text_ && text_[0]) {
    const int ty = (UI_H * 2) / 3;
    ui_render_text_centered_scaled(&r_, ty, text_, fg, font_scale_);
    const int tw = ui_render_text_width_scaled(text_, font_scale_);
    const int th = UI_FONT_H * (int)font_scale_;
    prev_text_x0_ = (UI_W - tw) / 2 - 1; prev_text_y0_ = ty - 1;
    prev_text_x1_ = prev_text_x0_ + tw + 1;
    prev_text_y1_ = prev_text_y0_ + th + (font_scale_ > 1 ? (int)font_scale_ : UI_FONT_H);
  }

  /* 🔴 图片层（MIG(ML-0293)）：**必须在这里重新合成**。
   *    放在最后，所以图片压在表情与文字之上（"发张图"应当盖住文字）。
   *    如果只是"让外部往画布上画一下"，这一句 ui_render_clear() 就会把它抹掉 ——
   *    这正是本层存在的理由。 */
  if (have_image_ && image_visible_ && image_w_ > 0 && image_h_ > 0) {
    ui_render_bitmap(&r_, image_buf_, image_w_, image_h_, (size_t)image_w_,
                     image_x_, image_y_, image_w_, image_h_, UI_TRANSPARENT_NONE);
    prev_img_x0_ = image_x_; prev_img_y0_ = image_y_;
    prev_img_x1_ = image_x_ + image_w_ - 1; prev_img_y1_ = image_y_ + image_h_ - 1;
  }
}

bool UICore::set_image(const uint16_t* px, int w, int h, int dst_x, int dst_y) {
  if (!ready_) return false;
  if (!px) {                       /* nullptr = 清除 */
    have_image_ = false; image_visible_ = false; image_w_ = image_h_ = 0;
    state_dirty_ = true;
    return true;
  }
  /* 上限检查**在复制之前**：拒绝要彻底，不能"复制了一半再报错" ——
   * 那会留下一张尺寸标称 w×h、内容却只填了一部分的图。 */
  if (w <= 0 || h <= 0) return false;
  if (w > UI_IMG_MAX_W || h > UI_IMG_MAX_H) return false;
  const size_t n = (size_t)w * (size_t)h;
  if (n > (size_t)UI_IMG_BUF_PX) return false;

  for (size_t i = 0; i < n; ++i) image_buf_[i] = px[i];

  image_w_ = w; image_h_ = h;
  if (dst_x == UI_IMG_CENTER) dst_x = (UI_W - w) / 2;
  if (dst_y == UI_IMG_CENTER) dst_y = (UI_H - h) / 2;
  image_x_ = dst_x; image_y_ = dst_y;
  have_image_ = true;
  image_visible_ = true;
  state_dirty_ = true;             /* 让 tick() 重新合成并推屏 */
  return true;
}

void UICore::set_image_visible(bool on) {
  if (image_visible_ == on) return;
  image_visible_ = on;
  state_dirty_ = true;             /* 可见性变了也要重绘（否则屏上留着旧图）*/
}

UICore& UICore::instance() { return ui_engine; }

void UICore::tick() {
  if (!ready_) return;
  if (state_dirty_) {
    redraw_(true);
    state_dirty_ = false;
  }

  /* 推屏：只在有脏区时推，一次一个外接矩形。
   * 未注入回调 = 宿主机模式，只更新画布（这就是测试跑的模式）。 */
  ui_rect_t rc;
  if (flush_ && ui_render_take_dirty(&r_, &rc)) {
    flush_(&rc, flush_user_);
    ui_render_clear_dirty(&r_);
  }
}
