#ifndef UI_RENDER_H
#define UI_RENDER_H

/**
 * @file ui_render.h
 * @brief 把 AI 的 UI 动作（`text` / `face` / `page`）**渲染成像素**的纯逻辑层。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么需要这一层（实测缺口）
 * ══════════════════════════════════════════════════════════════════════════
 * `amoled_co5300` 的驱动是**完整的**（`amoled_set_window` / `amoled_draw_bitmap` 都在），
 * 但 `ui_core` 此前只是 `Serial.printf("[UI] text=%s")` —— 也就是说
 * **AI 的 `text` / `face` / `page` 三个动作从来没有到达屏幕**，
 * 用户看到的是"宠物没反应"，而串口里一切正常。这与灯效、HID 键盘是同一类错误：
 * 能力面里声明了动词，动词的实现停在日志上。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 本层的边界（**只做像素，不碰硬件**）
 * ══════════════════════════════════════════════════════════════════════════
 *   · 只管**排版与画点**：文字、表情、页面底色 → RGB565 矩形；
 *   · **不认识** AMOLED/SPI/PMIC，因此可以**在宿主机上逐像素断言**；
 *   · 设备侧只负责把矩形交给 `amoled_set_window` + `amoled_draw_bitmap`。
 *
 * 这样"画得对不对"可以被测试守住；"SPI 有没有真的发出去"才需要真机。
 *
 * ⚠️ 不用 LVGL 的理由：本项目的**构建不能依赖网络**（组件管理器首次构建要联网），
 *    而当前需要的只是"一行字 + 一个表情 + 底色"。LVGL 是后续可选增强，
 *    不是这一层的替代品 —— 本接口刻意做成与 LVGL 无关，将来换成 LVGL 也不改调用方。
 */

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 显示尺寸（与 amoled_co5300.h 的 AMOLED_W/AMOLED_H 一致；此处独立定义以免本层依赖驱动头） */
#define UI_W 410
#define UI_H 502

/* 字体度量：5x7 点阵，横向每格 1 像素间距 ⇒ 字宽 6 */
#define UI_FONT_W 5
#define UI_FONT_H 7
#define UI_FONT_ADVANCE (UI_FONT_W + 1)   /* 含 1 列间距 */

/* ── RGB565 ────────────────────────────────────────────────────────────── */
#define UI_RGB565(r, g, b) \
  ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

/* 一个待绘制的矩形（左上角 + 尺寸 + 像素源）。
 *
 * ⚠️ **必须有 stride**。矩形通常是**画布的一个子区域**，宽度 w < UI_W，
 *    于是它的第 n 行起点相距 UI_W（整幅画布的行距）而不是 w。
 *    早期版本漏了 stride，等于告诉调用方"按 w 连续读"，
 *    那会把**下一行的左边部分**读进来当成本行右半 —— 表现是画面斜切。
 *    这不是理论：`ui_render_take_dirty()` 给的正是这种子区域。
 *
 * 行 n 的像素起点 = pixels + n*stride。
 *
 * ⚠️ `pixels` **不复制数据**，只指向调用方缓冲（设备侧 = PSRAM 画布）。
 *    这样可以零动态分配，代价是缓冲必须在绘制完成前有效 —— 设备侧把矩形
 *    交给 AMOLED 是同步的，所以安全。 */
typedef struct {
  uint16_t x, y, w, h;
  const uint16_t* pixels;   /* 左上角像素 */
  size_t stride;            /* 行距（以像素为单位），通常 = UI_W */
} ui_rect_t;

/* 渲染器状态：一块**画布** + 脏矩形跟踪。
 *
 * 画布尺寸固定为 UI_W × UI_H（410×502×2 B = 411,640 B ≈ 402 KB）。
 * ⚠️ 这个尺寸**放不进 S3 的内部 SRAM**（512 KB 总量，还得分给 WiFi/BT 栈），
 *    所以设备侧必须把它放在 **PSRAM**（模块自带 8 MB）。`ui_render_init()`
 *    接受调用方给的缓冲，就是为了让设备侧可以显式用 PSRAM 分配 ——
 *    本层自己**不做分配**，因此也不可能悄悄用错内存。
 */
typedef struct {
  uint16_t* canvas;         /* UI_W*UI_H，RGB565，行优先 */
  size_t    canvas_pixels;  /* 必须 >= UI_W*UI_H */

  /* 脏矩形：只把变化过的区域推给 AMOLED。整屏 402 KB 每帧全推在 QSPI 40MHz 下
   * 约需 100ms+，而一行文字只有几千像素 ⇒ 必须做增量。 */
  int32_t dirty_x0, dirty_y0, dirty_x1, dirty_y1;   /* 闭区间；空则 x1<x0 */
} ui_render_t;

/**
 * 绑定画布。画布必须由调用方提供（设备侧用 PSRAM）。
 * @return 0 成功；-1 参数非法（画布为空或太小）
 */
int ui_render_init(ui_render_t* r, uint16_t* canvas, size_t canvas_pixels);

/** 清空脏矩形（推送给 AMOLED 之后调用）。 */
void ui_render_clear_dirty(ui_render_t* r);

/** 当前是否有脏区。 */
int ui_render_has_dirty(const ui_render_t* r);

/**
 * 取出脏区并生成一个 ui_rect_t 指向画布内部。
 * @return 1 = 有脏区并已填充 out；0 = 无脏区
 */
int ui_render_take_dirty(ui_render_t* r, ui_rect_t* out);

/* ── 基本绘制（都会更新脏矩形）────────────────────────────────────────── */

/** 用纯色填满整个画布。 */
void ui_render_clear(ui_render_t* r, uint16_t color);

/** 填充矩形（自动裁剪到画布边界）。 */
void ui_render_fill_rect(ui_render_t* r, int x, int y, int w, int h, uint16_t color);

/** 画一个像素（越界忽略）。 */
void ui_render_pixel(ui_render_t* r, int x, int y, uint16_t color);

/**
 * 画一行 ASCII 文字（5x7 点阵，含 1 列间距）。
 * 不可打印字符画成空白（**不跳过**，否则排版会错位）。
 * @return 实际绘制宽度（像素）
 */
int ui_render_text(ui_render_t* r, int x, int y, const char* text, uint16_t color);

/** 居中画一行文字（按 UI_W 居中）。 */
int ui_render_text_centered(ui_render_t* r, int y, const char* text, uint16_t color);

/**
 * 画一行 ASCII 文字（支持按比例缩放 scale: 1=5x7, 2=10x14, 3=15x21, 4=20x28 等）。
 * 3x 对应高度 21 像素（物理高度 1.69mm，30cm 持握下视角约 19.4 弧分，符合 ISO 9241-3 推荐标准）。
 * @param scale 缩放倍率（>=1）
 * @return 实际绘制宽度（像素）
 */
int ui_render_text_scaled(ui_render_t* r, int x, int y, const char* text, uint16_t color, uint8_t scale);

/** 居中画一行文字（支持按比例缩放）。 */
int ui_render_text_centered_scaled(ui_render_t* r, int y, const char* text, uint16_t color, uint8_t scale);

/**
 * 画一个"脸"。表情用**几何差异**表达，而不是贴图：
 *   HAPPY 弯眼+上扬嘴 · SAD 垂眼+下弯嘴 · TIRED 半闭眼+直线嘴
 *   ANGRY 斜眉+下弯嘴 · SLEEP 闭眼+小嘴     · IDLE 圆眼+直线嘴
 *
 * 为什么用几何而不是位图：位图要么占 Flash（6 张全屏图 ≈ 1.2 MB），
 * 要么要外部资源；而几何画法的**差异可被逐像素断言**，
 * "表情画反了"这种错误能被测试抓住。
 *
 * @param face 与 `hardware_hal.h` 的 `Face` 枚举一致：0 happy..5 idle
 */
void ui_render_face(ui_render_t* r, int cx, int cy, int radius, uint8_t face,
                    uint16_t color);

/* ── MIG(ML-0291)：位图贴图（表情包 / 相册的**共同前置**）───────────────
 *
 * ⚠️ 先说清楚本函数**不做**什么，因为它决定了两件事的边界：
 *   它**不解码**任何图片格式。全工程**没有任何图像解码器**
 *   （`jpg_decode`/`png_decode`/`tjpgd` 实测引用数均为 **0**）。
 *   它只负责把**已经解好的 RGB565 像素**贴到画布上。
 *
 * 这样切分的理由：
 *   · 贴图是**纯逻辑**（裁剪 / 缩放 / 透明键），可以在宿主机逐像素断言；
 *   · 解码是**重活**（要引入库、要内存、要真机验证），不该和绘制混在一起。
 *
 * 排版规则（全部按**目标矩形**计算，源图只按比例取样）：
 *   · `dw`/`dh` 是目标矩形尺寸；等于源尺寸时是点对点拷贝；
 *   · **裁剪**：目标矩形超出画布的部分被裁掉，**不报错** ——
 *     表情包本来就允许被屏幕边缘裁掉一半；
 *   · **透明键**：`transparent` 指定的颜色**不写入**（用于抠底的贴图）。
 *     传 `UI_TRANSPARENT_NONE` 表示不抠。
 *   · **零尺寸**（`dw<=0 || dh<=0`）直接返回，不做除零。 */
#define UI_TRANSPARENT_NONE 0x10000u   /* 超出 uint16 的哨兵，绝不可能等于真实颜色 */

/**
 * @brief 把一张 RGB565 位图贴到画布上（带裁剪/缩放/透明键）。
 *
 * @param r            渲染器
 * @param src          源像素，行优先，`sw`×`sh`
 * @param sw,sh        源尺寸（像素）
 * @param src_stride   源行距（像素）；传 0 表示 = `sw`
 * @param dst_x,dst_y  目标左上角（可为负，会正确裁剪）
 * @param dw,dh        目标尺寸（像素）
 * @param transparent  透明键颜色，或 `UI_TRANSPARENT_NONE`
 * @return 实际写入的像素数；参数非法返回 -1
 */
int ui_render_bitmap(ui_render_t* r, const uint16_t* src, int sw, int sh, size_t src_stride,
                     int dst_x, int dst_y, int dw, int dh, uint32_t transparent);

/**
 * @brief 把一张位图**居中**贴到画布上，按 `max_w`/`max_h` **等比缩放**以适应。
 *
 * 表情包/相册的正确用法就是这个：图片尺寸五花八门，要放进固定展示区且不变形。
 *
 * @return 实际写入的像素数；参数非法返回 -1
 */
int ui_render_bitmap_fit(ui_render_t* r, const uint16_t* src, int sw, int sh, size_t src_stride,
                         int max_w, int max_h, uint32_t transparent);

/* ── 5x7 字体查询（供测试与自定义绘制）────────────────────────────────── */

/**
 * 取一个字符的 7 行点阵（每行低 5 位有效，bit4 = 最左）。
 * 不可打印字符返回全 0（空白）。
 */
void ui_render_glyph(char ch, uint8_t rows[UI_FONT_H]);

/** 一行文字需要的像素宽度。 */
int ui_render_text_width(const char* text);

/** 一行文字在指定缩放倍率下的像素宽度。 */
int ui_render_text_width_scaled(const char* text, uint8_t scale);

#ifdef __cplusplus
}
#endif

#endif /* UI_RENDER_H */
