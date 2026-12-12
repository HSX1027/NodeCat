#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_lucide_icons.py -- CyberPet OS 2.0 极简 2px 开源线框矢量图标字体生成器 (LVGL 8.4 4bpp)

图标几何严格遵循 Lucide Icons (ISC 开源可商用) 24x24 网格与 2px 圆头等宽线框规范，
使用 8x 超采样抗锯齿光栅化并打包为标准 LVGL 8.4 4bpp 字体：
  - 02_firmware/S3/main/ui_lvgl/fonts/cpet_icons.h
  - 02_firmware/S3/main/ui_lvgl/fonts/cpet_font_icons_20.c
"""

import math
from pathlib import Path
from PIL import Image, ImageDraw

ROOT_DIR = Path(__file__).resolve().parents[1]  # 02_firmware/S3
FONTS_OUT = ROOT_DIR / "main" / "ui_lvgl" / "fonts"

SIZE = 20          # 目标字号 20x20 px
SUPERSAMPLE = 8    # 8x 超采样 (160x160)
GRID = 24.0        # Lucide 24x24 坐标系
SCALE = (SIZE * SUPERSAMPLE) / GRID
STROKE_W = 2.0 * SCALE  # 2px 等宽圆头线


def sx(x: float) -> float:
    return x * SCALE


def draw_round_line(draw: ImageDraw.ImageDraw, x1, y1, x2, y2, w=None):
    w = int(round(STROKE_W if w is None else w * SCALE))
    p1 = (sx(x1), sx(y1))
    p2 = (sx(x2), sx(y2))
    draw.line([p1, p2], fill=255, width=w)
    r = w / 2.0
    draw.ellipse([p1[0] - r, p1[1] - r, p1[0] + r, p1[1] + r], fill=255)
    draw.ellipse([p2[0] - r, p2[1] - r, p2[0] + r, p2[1] + r], fill=255)


def draw_polyline(draw: ImageDraw.ImageDraw, pts, closed=False, w=None):
    n = len(pts)
    for i in range(n - 1):
        draw_round_line(draw, pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1], w=w)
    if closed and n > 2:
        draw_round_line(draw, pts[-1][0], pts[-1][1], pts[0][0], pts[0][1], w=w)


def draw_circle(draw: ImageDraw.ImageDraw, cx, cy, r, w=None, fill_solid=False):
    if fill_solid:
        draw.ellipse([sx(cx - r), sx(cy - r), sx(cx + r), sx(cy + r)], fill=255)
        return
    steps = 48
    pts = []
    for i in range(steps + 1):
        a = 2.0 * math.pi * i / steps
        pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    draw_polyline(draw, pts, closed=False, w=w)


def draw_arc(draw: ImageDraw.ImageDraw, cx, cy, r, deg_start, deg_end, w=None):
    steps = max(12, int(abs(deg_end - deg_start) / 6))
    pts = []
    for i in range(steps + 1):
        a = math.radians(deg_start + (deg_end - deg_start) * i / steps)
        pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    draw_polyline(draw, pts, closed=False, w=w)


def draw_round_rect(draw: ImageDraw.ImageDraw, x, y, w, h, r, sw=None):
    r = min(r, w / 2.0, h / 2.0)
    # 4 条直边
    if w > 2 * r:
        draw_round_line(draw, x + r, y, x + w - r, y, w=sw)
        draw_round_line(draw, x + r, y + h, x + w - r, y + h, w=sw)
    if h > 2 * r:
        draw_round_line(draw, x, y + r, x, y + h - r, w=sw)
        draw_round_line(draw, x + w, y + r, x + w, y + h - r, w=sw)
    # 4 个圆角
    if r > 0.1:
        draw_arc(draw, x + r, y + r, r, 180, 270, w=sw)
        draw_arc(draw, x + w - r, y + r, r, 270, 360, w=sw)
        draw_arc(draw, x + w - r, y + h - r, r, 0, 90, w=sw)
        draw_arc(draw, x + r, y + h - r, r, 90, 180, w=sw)


# ── Lucide 风格 24x24 极简线框图标定义 ──

def ic_mic(d):
    draw_round_rect(d, 9, 2, 6, 11, 3)
    draw_arc(d, 12, 10, 7, 0, 180)
    draw_round_line(d, 12, 17, 12, 22)
    draw_round_line(d, 8, 22, 16, 22)

def ic_keyboard(d):
    draw_round_rect(d, 2, 5, 20, 14, 2.5)
    for x in (6, 10, 14, 18):
        draw_circle(d, x, 9.5, 0.7, fill_solid=True)
    for x in (7, 11, 15, 18):
        draw_circle(d, x, 13, 0.7, fill_solid=True)
    draw_round_line(d, 7, 16, 17, 16, w=1.7)

def ic_sparkles(d):
    # 大四角星 (AI工坊)
    pts = [(12, 2.5), (14.2, 9.8), (21.5, 12), (14.2, 14.2), (12, 21.5), (9.8, 14.2), (2.5, 12), (9.8, 9.8)]
    draw_polyline(d, pts, closed=True, w=1.8)
    # 右上小十字星
    draw_round_line(d, 19, 3, 19, 6.5, w=1.5)
    draw_round_line(d, 17.25, 4.75, 20.75, 4.75, w=1.5)

def ic_music(d):
    draw_polyline(d, [(9, 17), (9, 5), (20, 3.5), (20, 15)])
    draw_circle(d, 6.5, 17.5, 2.5)
    draw_circle(d, 17.5, 15.5, 2.5)

def ic_timer(d):
    draw_round_line(d, 10, 2.5, 14, 2.5)
    draw_round_line(d, 12, 2.5, 12, 5.5)
    draw_circle(d, 12, 13.5, 8)
    draw_round_line(d, 12, 13.5, 15.5, 10)

def ic_book(d):
    draw_round_rect(d, 4, 3, 16, 18, 2)
    draw_round_line(d, 8, 3, 8, 21)
    draw_round_line(d, 11.5, 8.5, 16.5, 8.5, w=1.7)
    draw_round_line(d, 11.5, 12.5, 15.5, 12.5, w=1.7)

def ic_image(d):
    draw_round_rect(d, 3, 3, 18, 18, 2.5)
    draw_circle(d, 9, 9, 1.8)
    draw_polyline(d, [(21, 15.5), (16, 10.5), (6.5, 20.5)])

def ic_settings(d):
    draw_circle(d, 12, 12, 3.3)
    draw_circle(d, 12, 12, 7.6, w=1.8)
    for k in range(8):
        a = math.radians(k * 45)
        draw_round_line(d, 12 + 7.6 * math.cos(a), 12 + 7.6 * math.sin(a),
                        12 + 10.2 * math.cos(a), 12 + 10.2 * math.sin(a), w=2.0)

def ic_cpu(d):
    draw_round_rect(d, 6, 6, 12, 12, 2)
    draw_round_rect(d, 9.5, 9.5, 5, 5, 0.8, sw=1.6)
    for p in (9, 15):
        draw_round_line(d, p, 2.5, p, 6)
        draw_round_line(d, p, 18, p, 21.5)
        draw_round_line(d, 2.5, p, 6, p)
        draw_round_line(d, 18, p, 21.5, p)

def ic_usb(d):
    draw_round_line(d, 12, 20, 12, 5)
    draw_polyline(d, [(9.5, 7.5), (12, 4.5), (14.5, 7.5)])
    draw_polyline(d, [(12, 16), (6.5, 12), (6.5, 9.5)])
    draw_circle(d, 6.5, 8.5, 1.3, fill_solid=True)
    draw_polyline(d, [(12, 14), (17.5, 10.5), (17.5, 8.5)])
    draw_round_rect(d, 16.3, 6.5, 2.4, 2.4, 0.4, sw=1.6)
    draw_circle(d, 12, 20.2, 1.5, fill_solid=True)

def ic_cat(d):
    # 极简猫脸线框图标
    draw_polyline(d, [(5, 10), (5, 4.5), (9.5, 7.5), (14.5, 7.5), (19, 4.5), (19, 10)])
    draw_arc(d, 12, 12.5, 7.2, 0, 180)
    draw_circle(d, 9.5, 12.5, 1.0, fill_solid=True)
    draw_circle(d, 14.5, 12.5, 1.0, fill_solid=True)
    draw_round_line(d, 11.2, 15.2, 12.8, 15.2, w=1.6)

def ic_edit(d):
    draw_polyline(d, [(16.5, 3.5), (20.5, 7.5), (8.5, 19.5), (3.5, 20.5), (4.5, 15.5)], closed=True)
    draw_round_line(d, 13.8, 6.2, 17.8, 10.2, w=1.7)

def ic_undo(d):
    draw_polyline(d, [(7, 5), (3, 9), (7, 13)])
    draw_round_line(d, 3.5, 9, 14, 9)
    draw_arc(d, 14, 14.5, 5.5, -90, 90)
    draw_round_line(d, 14, 20, 9, 20)

def ic_trash(d):
    draw_round_line(d, 3.5, 6.5, 20.5, 6.5)
    draw_round_line(d, 9, 6.5, 9.5, 3.5)
    draw_round_line(d, 9.5, 3.5, 14.5, 3.5)
    draw_round_line(d, 14.5, 3.5, 15, 6.5)
    draw_polyline(d, [(6, 6.5), (7, 20.5), (17, 20.5), (18, 6.5)])
    draw_round_line(d, 10, 10.5, 10, 16.5, w=1.7)
    draw_round_line(d, 14, 10.5, 14, 16.5, w=1.7)

def ic_play(d):
    draw_polyline(d, [(7, 4.5), (19.5, 12), (7, 19.5)], closed=True)

def ic_pause(d):
    draw_round_rect(d, 6, 4.5, 4, 15, 1.2)
    draw_round_rect(d, 14, 4.5, 4, 15, 1.2)

def ic_skip_back(d):
    draw_round_line(d, 5.5, 5, 5.5, 19)
    draw_polyline(d, [(18.5, 5.5), (9.5, 12), (18.5, 18.5)], closed=True)

def ic_skip_fwd(d):
    draw_round_line(d, 18.5, 5, 18.5, 19)
    draw_polyline(d, [(5.5, 5.5), (14.5, 12), (5.5, 18.5)], closed=True)

def ic_wifi(d):
    draw_arc(d, 12, 18.5, 11.5, 225, 315)
    draw_arc(d, 12, 18.5, 7.5, 225, 315)
    draw_arc(d, 12, 18.5, 3.8, 225, 315)
    draw_circle(d, 12, 19, 1.1, fill_solid=True)

def ic_bluetooth(d):
    draw_polyline(d, [(7, 7), (17, 16.5), (12, 21), (12, 3), (17, 7.5), (7, 17)])

def ic_chevron_left(d):
    draw_polyline(d, [(15, 5.5), (8.5, 12), (15, 18.5)])

def ic_chevron_right(d):
    draw_polyline(d, [(9, 5.5), (15.5, 12), (9, 18.5)])

def ic_chevron_down(d):
    draw_polyline(d, [(5.5, 9), (12, 15.5), (18.5, 9)])

def ic_chevron_up(d):
    draw_polyline(d, [(5.5, 15), (12, 8.5), (18.5, 15)])

def ic_plus(d):
    draw_round_line(d, 12, 5, 12, 19)
    draw_round_line(d, 5, 12, 19, 12)

def ic_check(d):
    draw_polyline(d, [(4.5, 12.5), (9.5, 17.5), (19.5, 6.5)])

def ic_backspace(d):
    draw_polyline(d, [(9, 6), (20.5, 6), (20.5, 18), (9, 18), (3.5, 12)], closed=True)
    draw_round_line(d, 12, 9.5, 17, 14.5, w=1.8)
    draw_round_line(d, 17, 9.5, 12, 14.5, w=1.8)

def ic_volume(d):
    draw_polyline(d, [(4, 9.5), (8, 9.5), (13, 5.5), (13, 18.5), (8, 14.5), (4, 14.5)], closed=True)
    draw_arc(d, 13.5, 12, 3.8, -45, 45)
    draw_arc(d, 13.5, 12, 7.0, -48, 48)


ICONS = [
    ("MIC",           0xE900, ic_mic),
    ("KEYBOARD",      0xE901, ic_keyboard),
    ("SPARKLES",      0xE902, ic_sparkles),
    ("MUSIC",         0xE903, ic_music),
    ("TIMER",         0xE904, ic_timer),
    ("BOOK",          0xE905, ic_book),
    ("IMAGE",         0xE906, ic_image),
    ("SETTINGS",      0xE907, ic_settings),
    ("CPU",           0xE908, ic_cpu),
    ("USB",           0xE909, ic_usb),
    ("CAT",           0xE90A, ic_cat),
    ("EDIT",          0xE90B, ic_edit),
    ("UNDO",          0xE90C, ic_undo),
    ("TRASH",         0xE90D, ic_trash),
    ("PLAY",          0xE90E, ic_play),
    ("PAUSE",         0xE90F, ic_pause),
    ("SKIP_BACK",     0xE910, ic_skip_back),
    ("SKIP_FWD",      0xE911, ic_skip_fwd),
    ("WIFI",          0xE912, ic_wifi),
    ("BLUETOOTH",     0xE913, ic_bluetooth),
    ("CHEVRON_LEFT",  0xE914, ic_chevron_left),
    ("CHEVRON_RIGHT", 0xE915, ic_chevron_right),
    ("CHEVRON_DOWN",  0xE916, ic_chevron_down),
    ("CHEVRON_UP",    0xE917, ic_chevron_up),
    ("PLUS",          0xE918, ic_plus),
    ("CHECK",         0xE919, ic_check),
    ("BACKSPACE",     0xE91A, ic_backspace),
    ("VOLUME",        0xE91B, ic_volume),
]


def render_icon_4bpp(fn):
    hi = Image.new("L", (SIZE * SUPERSAMPLE, SIZE * SUPERSAMPLE), 0)
    draw = ImageDraw.Draw(hi)
    fn(draw)
    lo = hi.resize((SIZE, SIZE), Image.Resampling.LANCZOS)
    raw = list(lo.getdata())
    packed = bytearray()
    for i in range(0, len(raw), 2):
        hi_n = min(15, (raw[i] * 15 + 127) // 255)
        lo_n = min(15, (raw[i + 1] * 15 + 127) // 255) if (i + 1) < len(raw) else 0
        packed.append((hi_n << 4) | lo_n)
    return bytes(packed)


def utf8_c_escape(cp: int) -> str:
    b = chr(cp).encode("utf-8")
    return "".join(f"\\x{x:02X}" for x in b)


def main():
    FONTS_OUT.mkdir(parents=True, exist_ok=True)

    # 1. Generate cpet_icons.h
    h_lines = [
        "/**",
        " * @file cpet_icons.h",
        " * @brief CyberPet OS 2.0 极简 2px 开源线框矢量图标 (Lucide 风格, ISC 开源免费商用)",
        " * 由 tools/gen_lucide_icons.py 自动生成，请勿手改。",
        " */",
        "#ifndef CPET_ICONS_H",
        "#define CPET_ICONS_H",
        "",
        "#include \"lvgl.h\"",
        "",
        "#ifdef __cplusplus",
        "extern \"C\" {",
        "#endif",
        "",
        "LV_FONT_DECLARE(cpet_font_icons_20);",
        "#define CPET_FONT_ICON_20 (&cpet_font_icons_20)",
        "",
    ]
    for name, cp, _ in ICONS:
        h_lines.append(f"#define CPET_ICON_{name:<14s} \"{utf8_c_escape(cp)}\" /* U+{cp:04X} */")
    h_lines += [
        "",
        "#ifdef __cplusplus",
        "}",
        "#endif",
        "",
        "#endif /* CPET_ICONS_H */",
        "",
    ]
    (FONTS_OUT / "cpet_icons.h").write_text("\n".join(h_lines), encoding="utf-8")

    # 2. Generate cpet_font_icons_20.c
    bitmap_bytes = bytearray()
    glyph_dsc_lines = [
        "    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0} /* id = 0 reserved */"
    ]
    for name, cp, fn in ICONS:
        data = render_icon_4bpp(fn)
        idx = len(bitmap_bytes)
        bitmap_bytes.extend(data)
        adv_fp4 = SIZE * 16
        glyph_dsc_lines.append(
            f"    {{.bitmap_index = {idx}, .adv_w = {adv_fp4}, .box_w = {SIZE}, .box_h = {SIZE}, .ofs_x = 0, .ofs_y = -2}} /* U+{cp:04X} {name} */"
        )

    c_lines = [
        "/*",
        " * cpet_font_icons_20.c -- CyberPet OS 2.0 20px 4bpp Lucide-style Minimal Line Icons",
        " * Auto-generated by tools/gen_lucide_icons.py",
        " */",
        "#include \"lvgl.h\"",
        "",
        "static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {",
    ]
    for i in range(0, len(bitmap_bytes), 16):
        chunk = ", ".join(f"0x{b:02x}" for b in bitmap_bytes[i:i + 16])
        c_lines.append(f"    {chunk},")
    c_lines += [
        "};",
        "",
        "static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {",
        ",\n".join(glyph_dsc_lines),
        "};",
        "",
        "static const lv_font_fmt_txt_cmap_t cmaps[] = {",
        "    {",
        f"        .range_start = 0x{ICONS[0][1]:04X},",
        f"        .range_length = {len(ICONS)},",
        "        .glyph_id_start = 1,",
        "        .unicode_list = NULL,",
        "        .glyph_id_ofs_list = NULL,",
        f"        .list_length = 0,",
        "        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY",
        "    }",
        "};",
        "",
        "static const lv_font_fmt_txt_dsc_t font_dsc = {",
        "    .glyph_bitmap = glyph_bitmap,",
        "    .glyph_dsc = glyph_dsc,",
        "    .cmaps = cmaps,",
        "    .kern_dsc = NULL,",
        "    .kern_scale = 0,",
        "    .cmap_num = 1,",
        "    .bpp = 4,",
        "    .kern_classes = 0,",
        "    .bitmap_format = 0,",
        "};",
        "",
        "const lv_font_t cpet_font_icons_20 = {",
        "    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,",
        "    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,",
        f"    .line_height = {SIZE},",
        "    .base_line = 2,",
        "    .subpx = LV_FONT_SUBPX_NONE,",
        "    .underline_position = 0,",
        "    .underline_thickness = 0,",
        "    .dsc = &font_dsc,",
        "    .fallback = NULL,",
        "};",
        "",
    ]
    (FONTS_OUT / "cpet_font_icons_20.c").write_text("\n".join(c_lines), encoding="utf-8")
    print(f"[OK] Generated {len(ICONS)} Lucide-style 20px 4bpp icons ({len(bitmap_bytes)} bytes bitmap)")


if __name__ == "__main__":
    main()
