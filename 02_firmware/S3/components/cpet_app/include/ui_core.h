#ifndef UI_CORE_H
#define UI_CORE_H

/**
 * @file ui_core.h
 * @brief UI 渲染内核：把 AI 的 `text` / `face` / `page` **真正画到屏上**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么改成这样（实测缺口）
 * ══════════════════════════════════════════════════════════════════════════
 * 此前这里三个 setter 只做 `Serial.printf`，于是 AI 的 `text`/`face`/`page`
 * **从来没有到达屏幕** —— 用户看到"宠物没反应"，而串口里一切正常，
 * 与灯效、HID 键盘是同一类错误（能力面声明了动词，实现停在日志上）。
 *
 * 现在：setter 只**改状态**（廉价、任何上下文可调），真正的重绘在 `tick()` 里
 * 做**脏区**推送。两个理由：
 *   1. 屏是 410×502×2 B ≈ 402 KB，每帧全推在 QSPI 40MHz 下要 100ms+，
 *      而一行文字只有几千像素 ⇒ 必须增量；
 *   2. setter 由 HAL 在任意时刻调用，而屏推送必须在能承受阻塞的地方做。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 分层（本文件刻意不认识 AMOLED）
 * ══════════════════════════════════════════════════════════════════════════
 *   `ui_render.[ch]`（cpet_app）  纯像素渲染，**宿主机可测**
 *        ↓ 输出 ui_rect_t
 *   `UICore::flush_`（本文件）    由 main 侧注入的回调
 *        ↓
 *   `amoled_set_window()` + `amoled_draw_bitmap()`（main/amoled_co5300.c）
 *
 * 依赖方向是 **main → cpet_app**（main 注入回调），所以 cpet_app 不必反向
 * 依赖 main 的驱动头 —— 这也是它至今能在宿主机上单独编译的原因。
 */

#include "hardware_hal.h"
#include "ui_render.h"
#include "ui_first_run.h"
#include "first_run.h"    /* first_run_view_t —— 引导层的输入类型
                           * ⚠️ 这两个头是**两件事**，不要合并：
                           *   `first_run.h`   = 该显示哪一屏（不认识屏幕）
                           *   `ui_first_run.h`= 这一屏怎么排（不认识配网）
                           *   本文件是唯一同时认识两者的地方，因为它要把
                           *   前者交给后者排版、再画到画布上。 */

class UICore {
public:
  /** 推送一个脏区到屏。由 main 侧注入（见 hal_bridge.cpp）。 */
  typedef void (*flush_fn)(const ui_rect_t* rect, void* user);

  /* 图片层的上限。取 200x200（= 40000 像素 = 80 KB）：
   *   · 够放一张像样的表情/梗图；
   *   · 明显小于画布本身（402 KB），不会让 PSRAM 预算失控；
   *   · **是编译期常量**，所以超限是**可预测的拒绝**，不是运行期惊喜。
   * ⚠️ 与 `ui_render_bitmap` 不同：那层能画任意尺寸（调用方给缓冲），
   *    本层要把像素**留在内存里**以便重合成，所以必须有上限。 */
  static const int UI_IMG_MAX_W = 200;
  static const int UI_IMG_MAX_H = 200;
  static const int UI_IMG_BUF_PX = UI_IMG_MAX_W * UI_IMG_MAX_H;
  /** `set_image()` 的目的坐标传它表示"居中"。 */
  static const int UI_IMG_CENTER = -100000;

  /** 绑定画布。设备侧必须放在 **PSRAM** —— 402 KB 放不进内部 SRAM。
   * @return false = 画布为空或太小 */
  bool begin(uint16_t* canvas, size_t canvas_pixels);

  /** 注入屏推送回调。未注入时 tick() 只更新画布不推屏（宿主机测试即此模式）。 */
  void set_flush(flush_fn fn, void* user) { flush_ = fn; flush_user_ = user; }

  void set_page(UiPage p);
  void set_face(Face f);
  /** 设置要显示的一行文字。**空指针或空串 = 不显示文字层**。 */
  void set_text(const char* t);

  /** 设置字号缩放倍率（1..6，默认 1；3x 对应 15x21 像素，物理高 1.69mm，30cm 视敏度 19.4 弧分，适配 ISO 9241-3 推荐标准）。 */
  void set_font_size(uint8_t scale);
  uint8_t font_size() const { return font_scale_; }

  /** 屏保/壁纸模式。 */
  enum class ScreensaverMode : uint8_t {
    NONE = 0,       /**< 正常交互模式（常规表情+文字） */
    CLOCK = 1,      /**< AMOLED 极简时钟屏保（纯黑底省电） */
    PET_SLEEP = 2,  /**< 萌宠深睡屏保（大表情，极简） */
    WALLPAPER = 3   /**< 静态壁纸屏保（全屏画廊） */
  };

  void set_screensaver_mode(ScreensaverMode m);
  ScreensaverMode screensaver_mode() const { return screensaver_mode_; }

  /* ══════════════════════════════════════════════════════════════════════
   * MIG(ML-0312)：**初次使用引导层**
   *
   * 🔴 为什么它必须是 UICore 的一个**层**，而不是"在别处往画布上画几行字"。
   *    与图片层（ML-0293）**同一个理由**，而且这里后果更直接：
   *    `redraw_()` 在**任何状态一变**（AI 说了一句话、表情动一下、
   *    主动性回话到货）就整幅重画，于是一屏直接画在画布上的引导文字
   *    **会在下一次 tick 被抹掉**，现象是"配网提示闪了一下就没了" ——
   *    而首用引导恰恰是**用户唯一一次需要它**的时候。
   *
   * 因此引导层和图片层一样：像素留在 UICore 里，由 `redraw_()` 每帧重新合成。
   *
   * 🔴 它同时是**全屏接管**，不是"叠加":引导屏期间不画页面底色/常规文字。
   *    理由：这是配网与首次配置的现场，宠物表情与"它说了什么"在这里
   *    只会和操作步骤抢注意力。表情保留（宠物还在），正文换成操作指引。
   *
   * ⚠️ 离场会**强制整幅重绘**（见实现）：引导屏可能盖住过整块画布，
   *    若只擦"上一帧画过的矩形"，离开时会留下引导文字的残影。
   * ====================================================================== */

  /** 设置（或清除）引导层。传 nullptr = 清除，回到常规界面。
   * 像素会被复制（标题与三行字都会被 strncpy 进内部缓冲），
   * 所以调用方的 `first_run_view_t` 可以是栈上的临时对象。 */
  void set_first_run(const first_run_view_t* v);
  bool first_run_active() const { return have_fr_; }
  const ui_first_run_plan_t* first_run_plan() const { return have_fr_ ? &fr_plan_ : nullptr; }

  /* 🔴 v0.10.12 **删除**了 `void set_backlight(uint8_t level)`。
   *
   * 它是一个**静默空操作**：实现只写 `pending_backlight_` 与 `backlight_pending_`
   * 两个字段，而这两个字段**全工程没有任何地方读**
   * （`audit_orphans.py` 的字段检查报 `WRITE-ONLY-ON-S3` 抓到的）。
   * 于是调用它**什么都不会发生，也不报错** ——
   * 这是"**入口承诺了、实现是空的**"里最难查的一种：连错误都没有。
   *
   * ⚠️ 为什么是**删除**而不是"把它接上"：
   *    真正的背光通路是 `HardwareHal::backlight()` → `hal_backlight()`
   *    （`hal_bridge.cpp` 的 `S3HalIdf::backlight()`），AI 的 `backlight` 动作
   *    经 `io_engine` 就走那条，**本来就是通的**。
   *    要让 `UICore` 也能驱动背光，就得让这个**纯逻辑模块**直接碰硬件 ——
   *    那会改并发语义（背光在 tick 里改还是在动作里改？），
   *    属于**需要真机验证**的改动。
   *    ⇒ 在不能验证的前提下，**删掉陷阱**比**留下一个假装能用的 API** 好。
   *
   * 需要改背光请用 `HAL().backlight(level)`（见 `hardware_hal.h`），
   * 以及 `hard_panel_backlight()`（`hal_s3.h`，不动 HAL 实例的路径）。 */

  /* ══════════════════════════════════════════════════════════════════════
   * MIG(ML-0293)：图片层（表情包/相册的地基）
   *
   * 🔴 **为什么图片必须由 UICore 持有，而不是"让外部往画布上画一下"。**
   *    实测 `redraw_()` 在**状态一变**（`set_text`/`set_face`/`set_page`）
   *    就 `ui_render_clear()` **整幅重画**。所以外部直接画到画布上的图，
   *    会在下一次任何状态变化时被**抹掉** —— 用户看到"表情闪一下就没了"，
   *    而代码里没有任何一处看起来是错的。
   *    ⇒ 图片必须成为 UICore 的**一个层**，由 `redraw_()` 在清屏之后
   *      **重新合成**，这样它才能跨状态变化存活。
   *
   * 代价（如实记账）：多一块图片缓冲。尺寸上限见 `UI_IMG_BUF_PX`。
   * ══════════════════════════════════════════════════════════════════════ */

  /**
   * @brief 设置（或清除）图片层。像素**会被复制**到内部缓冲。
   *
   * @param px    RGB565，行优先，`w`×`h`；传 nullptr = 清除
   * @param w,h   尺寸（必须 <= `UI_IMG_MAX_W`/`UI_IMG_MAX_H`）
   * @param strided_x,strided_y 目的左上角；传 `UI_IMG_CENTER` 表示居中
   * @return true = 已受理；false = 参数非法或超出缓冲上限（**不会部分绘制**）
   */
  bool set_image(const uint16_t* px, int w, int h, int dst_x, int dst_y);
  /** 只切换可见性，不丢像素（用于"先准备好、待会儿再显示"）。 */
  void set_image_visible(bool on);
  bool image_visible() const { return have_image_ && image_visible_; }
  bool has_image() const { return have_image_; }

  /** 上一次 `begin()`/`set_image()` 失败的原因；正常时为 nullptr。
   * 设备侧由 main 打印，宿主用例可直接断言 —— 不依赖任何日志设施。 */
  const char* last_error() const { return err_; }

  /** 可写渲染器 —— 给需要直接操作画布的能力用（如 `meme_render`）。
   * ⚠️ 直接往画布上画的像素**不会**跨状态变化存活，要长期显示请用 `set_image()`。 */
  ui_render_t* renderer_ptr() { return &r_; }

  /** 全局 UI 内核（设备侧由 main 初始化；宿主机测试可直接用）。 */
  static UICore& instance();

  /** 重绘脏区并推送。由主循环周期调用。 */
  void tick();

  UiPage page() const { return page_; }
  Face face() const { return face_; }

  /** MIG(ML-0307)：**表情版本号**，只在表情真的变化时 +1。
   *
   * 为什么需要它：语音要走一次网络合成（本设备没有喇叭），
   * 所以必然**迟到**。而"迟到的话配着新的表情"就是答非所问。
   * 调用方在定下要说什么时记住当时的版本号，播出前再比一次：
   * **不等就说明画面已经翻页，放弃出声**。
   *
   * ⚠️ 必须是"只在变化时 +1"，不能每次 `set_face` 都 +1 ——
   *    否则重复设同一个表情会把版本推高，语音会被**误判为过时**，
   *    表现为"宠物越来越不爱说话"，而代码看起来正常。 */
  uint32_t face_generation() const { return face_gen_; }
  bool text_visible() const { return have_text_; }
  const char* text() const { return text_; }

  /** 是否有待推送的脏区（诊断/测试用）。 */
  bool has_dirty() const { return ui_render_has_dirty(&r_) != 0; }
  uint16_t* canvas() { return r_.canvas; }
  const ui_render_t& renderer() const { return r_; }

  /* 配色（页面 → 底色）。AI 只说"哪个页面"，配色属基座的呈现层。 */
  static uint16_t page_bg(UiPage p);
  static uint16_t fg_color() { return UI_RGB565(0xF0, 0xF0, 0xF0); }

private:
  /** 按当前状态重画（先擦上一帧画过的矩形，脏区由 ui_render 累积）。 */
  void redraw_(bool full);

  /** MIG(ML-0312)：合成引导层（整幅黑底 + 表情 + 标题与正文）。
   * 由 `redraw_()` 在**所有**分支之前调用；返回后调用方直接收尾。 */
  void draw_first_run_();

  /** MIG(ML-0312)：引导层的文字缓冲。
   * ⚠️ **必须自己复制**（`first_run_view_t` 里是指针，指向 `first_run.cpp` 的静态串）。
   *    这里仍然复制一份而不是长期持有那些指针：那份"指针指向静态串"的契约
   *    只有 `first_run.cpp` 的一句注释在守，而 UICore 的寿命比任何一次调用都长 ——
   *    存一个不由自己管的指针，等哪天文案改成动态生成，就会得到一屏乱码，
   *    而且看起来与那次改动**毫无关系**。*/
  static const int UI_FR_TEXT_MAX = 48;

  /* 🔴 编译期预算：现有文案里最长的一行必须装得下。
   *
   * 为什么用 `static_assert` 而不是运行期判断：`set_first_run()` 用的是
   * `strncpy(..., UI_FR_TEXT_MAX - 1)`，超长会被**静默截断** ——
   * 不报错、不崩，只是屏上右边少几个字。而那与"排版放不下"在屏上
   * **长得一模一样**，于是排查会跑去改排版常量，真正的原因却在文案长度上。
   *
   * 放在这里（而不是 `first_run.cpp`）是因为 `first_run` 刻意**不认识屏幕**：
   * 缓冲大小是 UI 层的事，让逻辑层去守它就把两层的边界搞反了。
   * 这两条断言正好在 `ui_core.h` 这个"同时认识引导逻辑与渲染"的地方。
   *
   * ⚠️ 文案改了、这两句也要跟着改 —— 忘了改的后果是**编译失败**（而不是静默截断），
   *    这正是想要的失败方式。 */
  static_assert(UI_FR_TEXT_MAX - 1 >= (int)sizeof("Wi-Fi saved but not connected."),
                "最长的一行引导正文装不进 UICore 的引导层缓冲（会被静默截断）");
  static_assert(UI_FR_TEXT_MAX - 1 >= (int)sizeof("Open the setup page and fill"),
                "最长的一行引导正文装不进 UICore 的引导层缓冲（会被静默截断）");

  char fr_title_[UI_FR_TEXT_MAX];
  char fr_body_[3][UI_FR_TEXT_MAX];
  int  fr_highlight_ = -1;

  UiPage page_ = UiPage::HOME;
  Face face_ = Face::HAPPY;
  uint32_t face_gen_ = 0;   /* MIG(ML-0307)：表情版本号（只在变化时 +1）*/
  char text_[64] = {0};
  bool have_text_ = false;
  uint8_t font_scale_ = 1;
  ScreensaverMode screensaver_mode_ = ScreensaverMode::NONE;
  bool state_dirty_ = true;      /* 状态变了，tick() 需要重绘 */

  /* 🔴 上一帧**实际画过**的像素矩形（MIG(ML-0293)）。
   *
   * 为什么要记：`redraw_()` 原来调 `ui_render_clear()`，而它会
   * `mark_dirty(0,0,UI_W,UI_H)` ⇒ `tick()` 那句"只推脏区"**每次都推整屏**
   * （402 KB，QSPI 40MHz 下 100ms+）。
   * 实测：只贴一张 **2x2** 的图，推出去的脏区是 **410x502**。
   *
   * 改成"只擦上一帧画过的矩形"之后，脏区是这几个矩形的**并集**，
   * 小改动就只推一小块。
   * ⚠️ `ui_render_fill_rect` 的 rect.w==0 表示**透明键**，所以底色不能用纯黑
   *    —— `page_bg()` 的取值必须都非零（T30 §7 守着这一点）。 */
  /* 上一帧**填过的底色**。底色变了（切页面）就必须整幅重填 ——
   * 否则只擦"画过的矩形"会在别处留下旧底色。 */
  uint16_t prev_bg_ = 0;
  bool have_prev_bg_ = false;
  int prev_face_x0_ = 0, prev_face_y0_ = 0, prev_face_x1_ = -1, prev_face_y1_ = -1;
  int prev_text_x0_ = 0, prev_text_y0_ = 0, prev_text_x1_ = -1, prev_text_y1_ = -1;
  int prev_img_x0_ = 0, prev_img_y0_ = 0, prev_img_x1_ = -1, prev_img_y1_ = -1;

  ui_render_t r_ = {};
  bool ready_ = false;
  flush_fn flush_ = nullptr;
  void* flush_user_ = nullptr;

  /* MIG(ML-0312)：引导层状态（它是全屏接管的，所以不需要单独记"上一帧画过哪" ——
   * 见 redraw_() 里的说明）。 */
  bool have_fr_ = false;
  ui_first_run_plan_t fr_plan_ = {};

  /* 图片层（MIG(ML-0293)）。像素**留在内存里**，由 redraw_() 每帧重新合成 ——
   * 这是它能跨状态变化存活的原因。 */
  uint16_t image_buf_[UI_IMG_BUF_PX] = {};
  int  image_w_ = 0, image_h_ = 0;
  int  image_x_ = 0, image_y_ = 0;
  bool have_image_ = false;
  bool image_visible_ = false;
  const char* err_ = nullptr;
};

extern UICore ui_engine;

#endif /* UI_CORE_H */
