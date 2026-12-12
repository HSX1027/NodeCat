/**
 * @file ui_render.cpp
 * @brief UI 像素渲染（纯逻辑）。字库在 font5x7.inc（由脚本生成，勿手改）。
 */
#include "ui_render.h"
#include <string.h>

/* 5x7 字库：95 个字形（0x20..0x7E），每字形 7 字节，bit4 = 最左像素。
 * 该文件由 40_tools/gen_font5x7.ps1 生成 —— 手改会在下次生成时被覆盖，
 * 而且手改一个字节的错误肉眼几乎看不出来。 */
#include "font5x7.inc"

/* ── 内部：脏矩形维护 ──────────────────────────────────────────────────── */

static void mark_dirty(ui_render_t* r, int x, int y, int w, int h) {
  if (w <= 0 || h <= 0) return;
  int x0 = x, y0 = y, x1 = x + w - 1, y1 = y + h - 1;
  /* 先裁剪到画布，否则越界绘制会把脏区撑大，推送时算出荒谬的尺寸 */
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > UI_W - 1) x1 = UI_W - 1;
  if (y1 > UI_H - 1) y1 = UI_H - 1;
  if (x1 < x0 || y1 < y0) return;

  if (!ui_render_has_dirty(r)) {
    r->dirty_x0 = x0; r->dirty_y0 = y0; r->dirty_x1 = x1; r->dirty_y1 = y1;
    return;
  }
  if (x0 < r->dirty_x0) r->dirty_x0 = x0;
  if (y0 < r->dirty_y0) r->dirty_y0 = y0;
  if (x1 > r->dirty_x1) r->dirty_x1 = x1;
  if (y1 > r->dirty_y1) r->dirty_y1 = y1;
}

int ui_render_has_dirty(const ui_render_t* r) {
  if (!r) return 0;
  return (r->dirty_x1 >= r->dirty_x0 && r->dirty_y1 >= r->dirty_y0) ? 1 : 0;
}

void ui_render_clear_dirty(ui_render_t* r) {
  if (!r) return;
  r->dirty_x0 = 1; r->dirty_y0 = 1; r->dirty_x1 = 0; r->dirty_y1 = 0;
}

int ui_render_init(ui_render_t* r, uint16_t* canvas, size_t canvas_pixels) {
  if (!r || !canvas) return -1;
  if (canvas_pixels < (size_t)UI_W * (size_t)UI_H) return -1;
  r->canvas = canvas;
  r->canvas_pixels = canvas_pixels;
  ui_render_clear_dirty(r);
  return 0;
}

int ui_render_take_dirty(ui_render_t* r, ui_rect_t* out) {
  if (!r || !out) return 0;
  if (!ui_render_has_dirty(r)) return 0;
  out->x = (uint16_t)r->dirty_x0;
  out->y = (uint16_t)r->dirty_y0;
  out->w = (uint16_t)(r->dirty_x1 - r->dirty_x0 + 1);
  out->h = (uint16_t)(r->dirty_y1 - r->dirty_y0 + 1);
  /* 指向画布内部。**stride = UI_W**（整幅画布的行距），而不是 out->w ——
   * 脏区是画布的子区域，行与行之间隔着画布其余部分。调用方按
   * `pixels + row*stride` 取每行起点即可。 */
  out->pixels = r->canvas + (size_t)out->y * UI_W + out->x;
  out->stride = UI_W;
  return 1;
}

/* ── 绘制 ──────────────────────────────────────────────────────────────── */

void ui_render_pixel(ui_render_t* r, int x, int y, uint16_t color) {
  if (!r || !r->canvas) return;
  if (x < 0 || y < 0 || x >= UI_W || y >= UI_H) return;
  r->canvas[(size_t)y * UI_W + x] = color;
  mark_dirty(r, x, y, 1, 1);
}

void ui_render_fill_rect(ui_render_t* r, int x, int y, int w, int h, uint16_t color) {
  if (!r || !r->canvas) return;
  if (w <= 0 || h <= 0) return;
  for (int j = 0; j < h; ++j) {
    const int py = y + j;
    if (py < 0 || py >= UI_H) continue;
    for (int i = 0; i < w; ++i) {
      const int px = x + i;
      if (px < 0 || px >= UI_W) continue;
      r->canvas[(size_t)py * UI_W + px] = color;
    }
  }
  mark_dirty(r, x, y, w, h);
}

void ui_render_clear(ui_render_t* r, uint16_t color) {
  if (!r || !r->canvas) return;
  const size_t n = (size_t)UI_W * (size_t)UI_H;
  for (size_t i = 0; i < n; ++i) r->canvas[i] = color;
  mark_dirty(r, 0, 0, UI_W, UI_H);
}

/* ── 字库 ──────────────────────────────────────────────────────────────── */

void ui_render_glyph(char ch, uint8_t rows[UI_FONT_H]) {
  if (!rows) return;
  memset(rows, 0, UI_FONT_H);
  const unsigned char c = (unsigned char)ch;
  /* 不可打印字符**返回空白而不是跳过**：跳过会让整行后续字符左移，
   * 于是"字符串里混入一个控制字符"会表现为"后面的字全错位"，
   * 比"显示一个空格"难查得多。 */
  if (c < 0x20 || c > 0x7E) return;
  memcpy(rows, kFont5x7[c - 0x20], UI_FONT_H);
}

int ui_render_text_width_scaled(const char* text, uint8_t scale) {
  if (!text || !*text) return 0;
  if (scale == 0) scale = 1;
  const int n = (int)strlen(text);
  if (n == 0) return 0;
  /* **排版宽度**（advance），即"下一个光标位置"，而不是墨水宽度。
   * 最后一个字符的列间距不计入，否则居中会整体偏左。 */
  return (n * UI_FONT_ADVANCE - 1) * (int)scale;
}

int ui_render_text_width(const char* text) {
  return ui_render_text_width_scaled(text, 1);
}

/* **墨水宽度**：从最左被点亮的列到最右被点亮的列（含）的实际跨度。
 *
 * 为什么要与排版宽度分开：5x7 字模的字形大多**不满宽**（例如 'I' 只占
 * 中间 3 列、'!' 只占 1 列）。按排版宽度居中时，右侧的空白列也算进宽度，
 * 于是文字会**视觉上偏左** —— 实测 "HI" 按排版宽度居中得 左199/右201。
 * 居中要用墨水宽度，排版要用 advance，两者是两个不同的量。
 * 返回 0 表示整串没有点亮的像素（例如纯空格）。 */
/* 遍历一段文字里**每个被点亮的像素**（字模逻辑坐标，未缩放）。

 * 为什么要有它：原来"量墨水宽度"和"两档缩放绘制"里各抄了一遍三层循环
 * （字符 → 行 → 位）。三份写法必须**永远一致**，否则"量出来的宽度"
 * 和"画出来的像素"会对不上 —— 而那种错表现为"文字看着偏了一点"，
 * 不会报错，只能靠肉眼。
 *
 * 三处唯一不同的是"拿到 (col,row) 之后做什么"，所以用回调交出去。 */
template <typename F>
static void for_each_ink_pixel(const char* text, F&& on_pixel) {
  if (!text) return;
  uint8_t rows[UI_FONT_H];
  int cx = 0;
  for (const char* p = text; *p; ++p) {
    ui_render_glyph(*p, rows);
    for (int ry = 0; ry < UI_FONT_H; ++ry) {
      const uint8_t bits = rows[ry];
      if (!bits) continue;
      for (int rx = 0; rx < UI_FONT_W; ++rx) {
        /* bit (FONT_W-1) = 最左像素 */
        if (bits & (1u << (UI_FONT_W - 1 - rx))) on_pixel(cx + rx, ry);
      }
    }
    cx += UI_FONT_ADVANCE;
  }
}

static int ink_span(const char* text, int* first_col) {
  if (!text || !*text) return 0;
  int minc = 1 << 30, maxc = -1;
  for_each_ink_pixel(text, [&](int col, int) {
    if (col < minc) minc = col;
    if (col > maxc) maxc = col;
  });
  if (maxc < 0) return 0;
  if (first_col) *first_col = minc;
  return maxc - minc + 1;
}

static int ink_span_scaled(const char* text, int* first_col, uint8_t scale) {
  if (scale == 0) scale = 1;
  int first = 0;
  const int ink = ink_span(text, &first);
  if (ink <= 0) return 0;
  if (first_col) *first_col = first * (int)scale;
  return ink * (int)scale;
}

int ui_render_text_scaled(ui_render_t* r, int x, int y, const char* text, uint16_t color, uint8_t scale) {
  if (!r || !r->canvas || !text) return 0;
  if (scale == 0) scale = 1;
  const int n_chars = (int)strlen(text);
  if (scale == 1) {
    for_each_ink_pixel(text, [&](int col, int row) {
      ui_render_pixel(r, x + col, y + row, color);
    });
    return x + n_chars * UI_FONT_ADVANCE - x - 1;
  }

  for_each_ink_pixel(text, [&](int col, int row) {
    ui_render_fill_rect(r, x + col * (int)scale, y + row * (int)scale,
                       (int)scale, (int)scale, color);
  });
  return x + n_chars * UI_FONT_ADVANCE * (int)scale - x - (int)scale;
}

int ui_render_text(ui_render_t* r, int x, int y, const char* text, uint16_t color) {
  return ui_render_text_scaled(r, x, y, text, color, 1);
}

int ui_render_text_centered_scaled(ui_render_t* r, int y, const char* text, uint16_t color, uint8_t scale) {
  if (scale == 0) scale = 1;
  int first = 0;
  const int ink = ink_span_scaled(text, &first, scale);
  int x0;
  if (ink <= 0) {
    x0 = (UI_W - ui_render_text_width_scaled(text, scale)) / 2;
  } else {
    x0 = (UI_W - ink) / 2 - first;
  }
  if (x0 < 0) x0 = 0;
  return ui_render_text_scaled(r, x0, y, text, color, scale);
}

int ui_render_text_centered(ui_render_t* r, int y, const char* text, uint16_t color) {
  return ui_render_text_centered_scaled(r, y, text, color, 1);
}

/* ── 表情 ──────────────────────────────────────────────────────────────────
 * 六个表情用**几何差异**表达，而不是六张位图。理由：
 *   · 位图要么占 Flash（6 张全屏 ≈ 1.2 MB），要么要外部资源；
 *   · 几何画法的差异**可以被逐像素断言**（见 test_ui_render.cpp），
 *     于是"表情画反了/两个表情长得一样"这种错误能被测试抓住，
 *     而位图只能靠肉眼看；
 *   · 与 `Face` 枚举（0..5）一一对应，新增表情只需加一个分支。
 *
 * 坐标约定：以 (cx, cy) 为脸中心，radius 为脸半径。
 * 眼睛在中心上方、嘴在下方 —— 比例随 radius 缩放，所以同一套代码
 * 在小尺寸（头部小图标）下仍然可用。 */
void ui_render_face(ui_render_t* r, int cx, int cy, int radius, uint8_t face,
                    uint16_t color) {
  if (!r || !r->canvas || radius <= 0) return;

  const int eye_dx = radius / 2;      /* 两眼离中心水平距离 */
  const int eye_dy = radius / 4;      /* 眼睛在中心上方 */
  const int eye_len = radius / 4;     /* 眼睛半长（至少 1） */
  const int el = (eye_len < 1) ? 1 : eye_len;
  const int mouth_y = cy + radius / 3;
  const int mouth_w = radius / 2;

  /* 左眼中心、右眼中心 */
  const int lx = cx - eye_dx, ly = cy - eye_dy;
  const int rx = cx + eye_dx, ry = cy - eye_dy;

  auto hline = [&](int x0, int x1, int y) {
    if (x1 < x0) { const int t = x0; x0 = x1; x1 = t; }
    for (int x = x0; x <= x1; ++x) ui_render_pixel(r, x, y, color);
  };
  auto vline = [&](int x, int y0, int y1) {
    if (y1 < y0) { const int t = y0; y0 = y1; y1 = t; }
    for (int y = y0; y <= y1; ++y) ui_render_pixel(r, x, y, color);
  };

  switch (face) {
    case 0: /* HAPPY：弯眼（^ ^）+ 上扬嘴 */
      for (int i = 0; i <= el; ++i) {
        ui_render_pixel(r, lx - el + i, ly + 1 + (i <= el / 2 ? -1 : 0), color);
        ui_render_pixel(r, lx + el - i, ly + 1 + (i <= el / 2 ? -1 : 0), color);
        ui_render_pixel(r, rx - el + i, ry + 1 + (i <= el / 2 ? -1 : 0), color);
        ui_render_pixel(r, rx + el - i, ry + 1 + (i <= el / 2 ? -1 : 0), color);
      }
      /* 上扬嘴：两段斜线 */
      for (int i = 0; i <= mouth_w; ++i) {
        ui_render_pixel(r, cx - mouth_w + i, mouth_y + (mouth_w - i) / 2, color);
        ui_render_pixel(r, cx + mouth_w - i, mouth_y + (mouth_w - i) / 2, color);
      }
      break;

    case 1: /* SAD：垂眼 + 下弯嘴 */
      hline(lx - el, lx + el, ly);
      hline(rx - el, rx + el, ry);
      for (int i = 0; i <= mouth_w; ++i) {
        ui_render_pixel(r, cx - mouth_w + i, mouth_y + i / 2, color);
        ui_render_pixel(r, cx + mouth_w - i, mouth_y + i / 2, color);
      }
      break;

    case 2: /* TIRED：半闭眼（横线）+ 直线嘴 */
      hline(lx - el, lx + el, ly);
      hline(rx - el, rx + el, ry);
      hline(cx - mouth_w, cx + mouth_w, mouth_y);
      break;

    case 3: /* ANGRY：向内的斜眉 + 下弯嘴 */
      for (int i = 0; i <= el; ++i) {
        ui_render_pixel(r, lx - el + i, ly - i / 2, color);
        ui_render_pixel(r, rx + el - i, ry - i / 2, color);
      }
      for (int i = 0; i <= mouth_w; ++i) {
        ui_render_pixel(r, cx - mouth_w + i, mouth_y + i / 2, color);
        ui_render_pixel(r, cx + mouth_w - i, mouth_y + i / 2, color);
      }
      break;

    case 4: /* SLEEP：闭眼（下弯）+ 小嘴 */
      for (int i = 0; i <= el; ++i) {
        ui_render_pixel(r, lx - el + i, ly + i / 2, color);
        ui_render_pixel(r, lx + el - i, ly + i / 2, color);
        ui_render_pixel(r, rx - el + i, ry + i / 2, color);
        ui_render_pixel(r, rx + el - i, ry + i / 2, color);
      }
      hline(cx - radius / 6, cx + radius / 6, mouth_y);
      break;

    default: /* IDLE(5) 与未知：圆眼 + 直线嘴 */
      vline(lx, ly - el, ly + el);
      hline(lx - el, lx + el, ly);
      vline(rx, ry - el, ry + el);
      hline(rx - el, rx + el, ry);
      hline(cx - mouth_w, cx + mouth_w, mouth_y);
      break;
  }
}

/* ══════════════════════════════════════════════════════════════════════════
 * MIG(ML-0291)：位图贴图（表情包 / 相册的共同前置）
 *
 * 实现要点，每一条都对应一类容易错的边界：
 *   · 目标是**有符号**坐标：dst_x/dst_y 可为负（图被左边/上边裁掉），
 *     所以裁剪比较必须用 int，不能直接拿 uint16 比 —— 那会让 -1 变成 65535。
 *   · 取样用 `sx = (dx * sw) / dw` 的**整数**映射。放大时同一个源像素会被
 *     贴多次（正常）；缩小时会跳源像素（也正常）。这里不追求质量，
 *     追求**可预测且可断言**。
 *   · 透明键比较用 `uint32_t`，因为哨兵值是 0x10000（超出 uint16）。
 *   · 只在真的写入时才 `mark_dirty` —— 全部落在画布外时脏矩形不该被撑大。
 * ══════════════════════════════════════════════════════════════════════════ */
int ui_render_bitmap(ui_render_t* r, const uint16_t* src, int sw, int sh, size_t src_stride,
                     int dst_x, int dst_y, int dw, int dh, uint32_t transparent) {
  if (!r || !r->canvas || !src) return -1;
  if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return -1;
  if (src_stride == 0) src_stride = (size_t)sw;

  /* 目标矩形与画布求交。注意全部用 **int** 算 —— dst_x 可能是负数。 */
  int x0 = dst_x < 0 ? 0 : dst_x;
  int y0 = dst_y < 0 ? 0 : dst_y;
  int x1 = dst_x + dw; if (x1 > UI_W) x1 = UI_W;
  int y1 = dst_y + dh; if (y1 > UI_H) y1 = UI_H;
  if (x1 <= x0 || y1 <= y0) return 0;        /* 完全在画布外：合法，只是没画 */

  int written = 0;
  for (int y = y0; y < y1; ++y) {
    /* 目标行 -> 源行（整数映射，可预测） */
    const int sy = (int)(((int64_t)(y - dst_y) * sh) / dh);
    const uint16_t* srow = src + (size_t)sy * src_stride;
    uint16_t* drow = r->canvas + (size_t)y * UI_W;
    for (int x = x0; x < x1; ++x) {
      const int sx = (int)(((int64_t)(x - dst_x) * sw) / dw);
      const uint16_t c = srow[sx];
      if ((uint32_t)c == transparent) continue;   /* 抠底：不写入，保留底色 */
      drow[x] = c;
      ++written;
    }
    mark_dirty(r, x0, y, x1 - x0, 1);
  }
  return written;
}

int ui_render_bitmap_fit(ui_render_t* r, const uint16_t* src, int sw, int sh, size_t src_stride,
                         int max_w, int max_h, uint32_t transparent) {
  if (!r || !r->canvas || !src) return -1;
  if (sw <= 0 || sh <= 0 || max_w <= 0 || max_h <= 0) return -1;

  /* 等比缩放，取两个方向里**更严格**的那个比例，保证两边都不超出展示区。
   *
   * 🔴 比较方向是这里最容易写反的地方，我第一版就写反了：
   *    判断"宽是否相对受限"要看 `sw/max_w >= sh/max_h`，
   *    交叉相乘即 `sw*max_h >= sh*max_w`。
   *    我写成了 `<=` ⇒ 对一张 40x20 放进 60x60 的方框，
   *    算出的目标是 **120x60** —— 宽度直接**溢出**展示区一倍。
   *    （实测：写入 7200 像素、包围盒 x=145..264，而正确的结果应是 60x30。）
   *
   *    为什么单看代码不容易发现：它"看起来"在做等比缩放，
   *    而且小尺寸用例也照样通过 —— 是**包围盒断言**把它抓出来的。 */
  int dw, dh;
  if ((int64_t)sw * max_h >= (int64_t)sh * max_w) {
    dw = max_w;                                   /* 宽是更严格的一侧 */
    dh = (int)(((int64_t)sh * max_w) / sw);
  } else {
    dh = max_h;                                   /* 高是更严格的一侧 */
    dw = (int)(((int64_t)sw * max_h) / sh);
  }
  if (dw < 1) dw = 1;
  if (dh < 1) dh = 1;

  const int dst_x = (UI_W - dw) / 2;
  const int dst_y = (UI_H - dh) / 2;
  return ui_render_bitmap(r, src, sw, sh, src_stride,
                          dst_x, dst_y, dw, dh, transparent);
}
