#!/usr/bin/env python3
"""
CyberPet AI Factory V2 云端 1:1 孪生仿真器 + 多模态视觉自调优闭环（Twin-Sim VLM Loop）。

设计定位（低配服务器友好，零 GPU / 零浏览器）：
  1. 严格还原 CyberPet rev A3 真机屏幕几何：
     - 410x502 分辨率，#080B12 AMOLED 深底，R=112 px 物理四角圆角遮罩；
     - 真实字库度量（自动发现仓库 SourceHanSansSC / NotoSansSC / Montserrat 字体，兜底系统字体）；
     - 声明式 DSL 2.0 元素渲染（card / hero / text / arc / bar / orb / button）。
  2. 多态多帧仿真（单次产出 3 帧 + 横向拼图 PNG）：
     - Frame 0: 初始态
     - Frame 1: 交互/传感器触发态（点击按钮 / 摇晃 / 计时推进）
     - Frame 2: 极值边界态（100% 满进度 / 最大数值宽度）
  3. 确定性像素+几何视觉验收器 + 真 VLM 标准接口（配置 VLM_API_KEY / CPET_VLM_API_KEY + VLM_API_URL 时启用）：
     - 自动检测越界/撞 R=112 圆角、字压字/元素重叠、低对比度、触发前后画面无变化；
     - 输出结构化视觉批注，驱动最多 2 轮自动迭代自修，并缓存历史最优合法版本。
"""

import ast
import base64
import copy
import io
import json
import logging
import math
import os
import re
import urllib.error
import urllib.request

from PIL import Image, ImageChops, ImageDraw, ImageFont

logger = logging.getLogger("cpet.ai_twin_sim")

SCREEN_W = 410
SCREEN_H = 502
CORNER_R = 112
MAX_SKILL_BUNDLE_BYTES = 12288

COL_BG = "#080B12"
COL_CARD = "#131A26"
COL_BORDER = "#24344D"
COL_TRACK = "#162032"
COL_CYAN = "#38BDF8"
COL_MINT = "#34D399"
COL_AMBER = "#FBBF24"
COL_CORAL = "#FB7185"
COL_TEXT = "#F8FAFC"
COL_SECOND = "#94A3B8"

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))

CJK_FONT_CANDIDATES = (
    os.path.join(
        REPO_ROOT,
        "02_firmware",
        "bringup",
        "blank_official",
        "managed_components",
        "lvgl__lvgl",
        "scripts",
        "generators",
        "built_in_font",
        "SourceHanSansSC-Normal.otf",
    ),
    os.path.join(
        REPO_ROOT,
        "02_firmware",
        "bringup",
        "blank_official",
        "managed_components",
        "lvgl__lvgl",
        "tests",
        "src",
        "test_files",
        "fonts",
        "noto",
        "NotoSansSC-Regular.ttf",
    ),
    r"C:\Windows\Fonts\NotoSansSC-VF.ttf",
    r"C:\Windows\Fonts\msyh.ttc",
    r"C:\Windows\Fonts\simhei.ttf",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
)

NUM_FONT_CANDIDATES = (
    os.path.join(
        REPO_ROOT,
        "02_firmware",
        "bringup",
        "blank_official",
        "managed_components",
        "lvgl__lvgl",
        "tests",
        "src",
        "test_files",
        "fonts",
        "Montserrat-Bold.ttf",
    ),
    r"C:\Windows\Fonts\segoeuib.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
)

_FONT_CACHE = {}
_CORNER_MASK_CACHE = None


def _pick_font_path(candidates):
    for p in candidates:
        if p and os.path.isfile(p):
            return p
    return None


def _get_font(tier):
    tier_map = {
        "title": ("cjk", 26),
        "body": ("cjk", 20),
        "small": ("cjk", 16),
        "num_lg": ("num", 44),
        "num_md": ("num", 28),
    }
    kind, size = tier_map.get(str(tier or "body").lower(), ("cjk", 20))
    key = (kind, size)
    if key in _FONT_CACHE:
        return _FONT_CACHE[key]

    path = _pick_font_path(NUM_FONT_CANDIDATES if kind == "num" else CJK_FONT_CANDIDATES)
    if path is None:
        path = _pick_font_path(CJK_FONT_CANDIDATES)
    try:
        font = ImageFont.truetype(path, size) if path else ImageFont.load_default()
    except Exception:
        font = ImageFont.load_default()
    _FONT_CACHE[key] = font
    return font


def _parse_hex_rgb(val, default="#F8FAFC"):
    if isinstance(val, (list, tuple)) and len(val) >= 3:
        try:
            r = max(0, min(255, int(val[0])))
            g = max(0, min(255, int(val[1])))
            b = max(0, min(255, int(val[2])))
            return r, g, b
        except (TypeError, ValueError):
            pass
    s = str(val or default).strip()
    if s.startswith("0x") or s.startswith("0X"):
        s = "#" + s[2:]
    if not s.startswith("#"):
        s = "#" + s
    if len(s) == 4:
        s = "#" + "".join(c * 2 for c in s[1:])
    if len(s) != 7:
        s = default
    try:
        return int(s[1:3], 16), int(s[3:5], 16), int(s[5:7], 16)
    except ValueError:
        return _parse_hex_rgb(default, "#FFFFFF")


def _rel_luminance(rgb):
    def _lin(c):
        x = c / 255.0
        return x / 12.92 if x <= 0.03928 else ((x + 0.055) / 1.055) ** 2.4

    r, g, b = rgb
    return 0.2126 * _lin(r) + 0.7152 * _lin(g) + 0.0722 * _lin(b)


def _contrast_ratio(rgb1, rgb2):
    l1 = _rel_luminance(rgb1)
    l2 = _rel_luminance(rgb2)
    hi, lo = max(l1, l2), min(l1, l2)
    return (hi + 0.05) / (lo + 0.05)


def ui_panel_visible(x, y, radius=CORNER_R):
    """与 03_tools/ui_preview/preview_main.c 逐像素一致的 R=112 物理圆角可见性判定。"""
    if x < 0 or x >= SCREEN_W or y < 0 or y >= SCREEN_H:
        return False
    r = radius
    if x < r and y < r:
        dx, dy = r - x, r - y
        return (dx * dx + dy * dy) <= (r * r)
    if x >= (SCREEN_W - r) and y < r:
        dx, dy = x - (SCREEN_W - 1 - r), r - y
        return (dx * dx + dy * dy) <= (r * r)
    if x < r and y >= (SCREEN_H - r):
        dx, dy = r - x, y - (SCREEN_H - 1 - r)
        return (dx * dx + dy * dy) <= (r * r)
    if x >= (SCREEN_W - r) and y >= (SCREEN_H - r):
        dx, dy = x - (SCREEN_W - 1 - r), y - (SCREEN_H - 1 - r)
        return (dx * dx + dy * dy) <= (r * r)
    return True


def safe_x_bounds_for_y(y, radius=CORNER_R):
    """返回给定纵坐标 y 处受 R=112 物理圆角约束后的合法横向像素范围 [x_min, x_max]。"""
    y = max(0, min(SCREEN_H - 1, int(y)))
    if y < radius:
        dy = radius - y
        inset = max(0, int(math.ceil(radius - math.sqrt(max(0, radius * radius - dy * dy)))))
        return inset, SCREEN_W - inset
    if y >= (SCREEN_H - radius):
        dy = y - (SCREEN_H - 1 - radius)
        inset = max(0, int(math.ceil(radius - math.sqrt(max(0, radius * radius - dy * dy)))))
        return inset, SCREEN_W - inset
    return 0, SCREEN_W


def _get_corner_mask_image():
    global _CORNER_MASK_CACHE
    if _CORNER_MASK_CACHE is not None:
        return _CORNER_MASK_CACHE
    mask = Image.new("L", (SCREEN_W, SCREEN_H), 255)
    px = mask.load()
    for y in range(SCREEN_H):
        for x in range(SCREEN_W):
            if not ui_panel_visible(x, y, CORNER_R):
                px[x, y] = 0
    _CORNER_MASK_CACHE = mask
    return mask


def _interp_text(tmpl, state):
    text = str(tmpl or "")
    for k, v in (state or {}).items():
        if isinstance(v, (int, float)) and not isinstance(v, bool):
            iv = int(v)
            text = text.replace("{%s:02}" % k, "%02d" % iv)
        text = text.replace("{%s}" % k, str(v))
    if "{" in text and "}" in text:
        def _repl_expr(m):
            expr = m.group(1).strip()
            fmt_spec = m.group(2) or ""
            if not any(op_c in expr for op_c in ("+", "-", "*", "/", "%")):
                return m.group(0)
            # 对 {remain_sec/60}:{remain_sec%60} 类时间表达式按整除与补零格式化
            use_int_div = ("/" in expr and "//" not in expr)
            val = _eval_calc_expr(
                expr.replace("/", "//") if use_int_div else expr,
                state,
                allow_bare=True,
            )
            if val is None:
                return m.group(0)
            if fmt_spec == "02" or re.search(r"%\s*60\s*$", expr):
                return "%02d" % int(val)
            return str(int(val))

        text = re.sub(r"\{([^{}:]+?)(?::([^{}]+))?\}", _repl_expr, text)
    return text


def _as_num(v, default=0.0):
    if isinstance(v, bool):
        return 1.0 if v else 0.0
    if v is None:
        return float(default)
    if isinstance(v, str) and not v.strip():
        return float(default)
    try:
        val = float(v)
        return val if math.isfinite(val) else float(default)
    except (TypeError, ValueError):
        return float(default)


def _as_int(v, default=0):
    return int(round(_as_num(v, default)))


def _resolve_elem_box(elem):
    """将绝对像素 (x,y,w,h) 或相对百分比 (rx,ry,rw,rh) 统一解析为 (x0, y0, x1, y1)。"""
    if all(k in elem for k in ("x", "y", "w", "h")):
        x0 = _as_int(elem.get("x"), 24)
        y0 = _as_int(elem.get("y"), 52)
        w = max(8, _as_int(elem.get("w"), 120))
        h = max(8, _as_int(elem.get("h"), 32))
        return x0, y0, x0 + w, y0 + h

    rx = _as_num(elem.get("rx"), 50.0)
    ry = _as_num(elem.get("ry"), 50.0)
    rw = max(4.0, _as_num(elem.get("rw"), 80.0))
    rh = max(4.0, _as_num(elem.get("rh"), 14.0))
    align = str(elem.get("align", "center")).lower()

    w = max(8, int(round(SCREEN_W * rw / 100.0)))
    h = max(8, int(round(SCREEN_H * rh / 100.0)))
    ax = int(round(SCREEN_W * rx / 100.0))
    ay = int(round(SCREEN_H * ry / 100.0))

    if align == "top_left":
        x0, y0 = ax, ay
    elif align == "top_mid":
        x0, y0 = ax - w // 2, ay
    elif align == "bottom_mid":
        x0, y0 = ax - w // 2, ay - h
    else:
        x0, y0 = ax - w // 2, ay - h // 2
    return x0, y0, x0 + w, y0 + h


def _wrap_text_lines(draw, text, font, max_w):
    lines = []
    for raw_line in str(text).splitlines() or [""]:
        cur = ""
        for ch in raw_line:
            cand = cur + ch
            bbox = draw.textbbox((0, 0), cand, font=font)
            if cur and (bbox[2] - bbox[0]) > max_w:
                lines.append(cur)
                cur = ch
            else:
                cur = cand
        if cur or not lines:
            lines.append(cur)
    return lines[:6]


def _has_ellipsis_truncation(text):
    s = str(text or "").strip()
    return ("…" in s) or s.endswith("...")


def _condense_short_title(raw_text, fallback="AI 微技能", max_chars=8):
    s = str(raw_text or "").strip()
    lp = s.lower()
    if any(k in lp for k in ("决策", "决定")) and any(k in lp for k in ("摇", "晃", "shake")):
        return "摇一摇决策器"
    if any(k in lp for k in ("摇", "晃", "骰", "抽签", "shake", "dice")):
        return "摇一摇骰子"
    if any(k in lp for k in ("呼吸", "冥想", "breath")):
        return "呼吸引导计时"
    if any(k in lp for k in ("番茄", "倒计时", "计时", "闹钟", "timer")):
        return "专注番茄钟"
    if any(k in lp for k in ("温", "湿", "气压", "海拔", "楼层", "环境", "校园", "gps", "仪表", "baro", "campus", "env")):
        return "环境气象仪"

    for sep in ("，", ",", "。", "；", ";", "：", ":"):
        if sep in s:
            s = s.split(sep, 1)[0].strip()
    for prefix in ("帮我写一个", "帮我做一个", "请帮我写", "请帮我做", "做一个", "写一个", "创建一个", "生成一个"):
        if s.startswith(prefix):
            s = s[len(prefix):].strip()
    for suffix in ("的微技能", "的技能", "微技能", "技能", "小工具", "助手"):
        if s.endswith(suffix) and len(s) > len(suffix) + 1:
            s = s[:-len(suffix)].strip()
    s = s.replace("…", "").replace("...", "").strip()
    if not s:
        return fallback[:max_chars]
    return s[:max_chars]


def _render_single_frame(skill, state):
    """按 410x502 + R=112 物理遮罩渲染单帧，返回 (masked_img, unmasked_fg_img, boxes)。"""
    base = Image.new("RGB", (SCREEN_W, SCREEN_H), _parse_hex_rgb(COL_BG))
    fg_only = Image.new("RGB", (SCREEN_W, SCREEN_H), (0, 0, 0))
    draw = ImageDraw.Draw(base)
    fg_draw = ImageDraw.Draw(fg_only)
    boxes = []

    elements = skill.get("elements") or []
    for idx, elem in enumerate(elements):
        if not isinstance(elem, dict):
            continue
        etype = str(elem.get("type", "text")).lower()
        if etype == "ring":
            etype = "arc"
        eid = str(elem.get("id") or ("%s_%d" % (etype, idx)))
        x0, y0, x1, y1 = _resolve_elem_box(elem)
        w = max(1, x1 - x0)
        h = max(1, y1 - y0)

        if etype == "card":
            bg = _parse_hex_rgb(elem.get("bg", COL_CARD))
            border = _parse_hex_rgb(elem.get("border", COL_BORDER))
            rad = min(max(0, _as_int(elem.get("radius"), 18)), w // 2, h // 2)
            draw.rounded_rectangle([x0, y0, x1, y1], radius=rad, fill=bg, outline=border, width=1)
            boxes.append({
                "id": eid,
                "type": etype,
                "x0": x0, "y0": y0, "x1": x1, "y1": y1,
                "is_backdrop": True,
                "fg_rgb": border,
                "bg_rgb": _parse_hex_rgb(COL_BG),
            })
            continue

        if etype in ("hero", "text"):
            raw_tmpl = elem.get("text")
            val_var = str(elem.get("val_var") or "").strip()
            fmt_kind = str(elem.get("fmt") or "").lower().strip()
            if val_var and val_var in (state or {}) and fmt_kind == "mm:ss":
                secs = max(0, _as_int(state.get(val_var), 0))
                text_val = "%02d:%02d" % (secs // 60, secs % 60)
            else:
                if raw_tmpl is None and elem.get("text_var"):
                    raw_tmpl = "{%s}" % str(elem.get("text_var")).strip()
                text_val = _interp_text(raw_tmpl or "", state)
            fg = _parse_hex_rgb(elem.get("color", COL_TEXT))
            tier = str(elem.get("tier", "body")).lower()
            font = _get_font(tier)
            with_card = bool(elem.get("with_card", False))
            card_bg = _parse_hex_rgb(elem.get("bg", COL_CARD))
            if with_card:
                rad = min(14, w // 2, h // 2)
                draw.rounded_rectangle([x0, y0, x1, y1], radius=rad, fill=card_bg, outline=_parse_hex_rgb(COL_BORDER), width=1)
                fg_draw.rounded_rectangle([x0, y0, x1, y1], radius=rad, fill=card_bg)

            lines = _wrap_text_lines(draw, text_val, font, max(20, w - 12))
            line_metrics = []
            for ln in lines:
                bb = draw.textbbox((0, 0), ln or " ", font=font)
                lw = max(1, bb[2] - bb[0])
                lh = max(14, bb[3] - bb[1])
                line_metrics.append((ln, bb[0], bb[1], lw, lh))
            total_th = sum(m[4] for m in line_metrics) + max(0, (len(line_metrics) - 1) * 4)
            cur_y = y0 + (h - total_th) // 2

            g_x0, g_y0, g_x1, g_y1 = None, None, None, None
            for ln, ox, oy, lw, lh in line_metrics:
                tx = x0 + (w - lw) // 2
                draw_x = tx - ox
                draw_y = cur_y - oy
                draw.text((draw_x, draw_y), ln, fill=fg, font=font)
                fg_draw.text((draw_x, draw_y), ln, fill=fg, font=font)
                real_bb = draw.textbbox((draw_x, draw_y), ln or " ", font=font)
                g_x0 = real_bb[0] if g_x0 is None else min(g_x0, real_bb[0])
                g_y0 = real_bb[1] if g_y0 is None else min(g_y0, real_bb[1])
                g_x1 = real_bb[2] if g_x1 is None else max(g_x1, real_bb[2])
                g_y1 = real_bb[3] if g_y1 is None else max(g_y1, real_bb[3])
                cur_y += lh + 4

            if g_x0 is None:
                g_x0, g_y0, g_x1, g_y1 = x0, y0, x1, y1

            eff_x0 = min(x0, g_x0) if with_card else (g_x0 - 2)
            eff_x1 = max(x1, g_x1) if with_card else (g_x1 + 2)
            eff_y0 = min(y0, g_y0) if with_card else (g_y0 - 2)
            eff_y1 = max(y1, g_y1) if with_card else (g_y1 + 2)
            boxes.append({
                "id": eid,
                "type": etype,
                "tier": tier,
                "x0": int(eff_x0), "y0": int(eff_y0), "x1": int(eff_x1), "y1": int(eff_y1),
                "decl_box": (x0, y0, x1, y1),
                "glyph_box": (int(g_x0), int(g_y0), int(g_x1), int(g_y1)),
                "line_count": len(lines),
                "text_val": text_val,
                "truncated_ellipsis": _has_ellipsis_truncation(text_val),
                "text_overflow_px": max(0, int(g_y1) - y1),
                "is_backdrop": False,
                "fg_rgb": fg,
                "bg_rgb": card_bg if with_card else _parse_hex_rgb(COL_CARD),
            })

        elif etype == "arc":
            side = min(w, h)
            cx = (x0 + x1) // 2
            cy = (y0 + y1) // 2
            ax0, ay0, ax1, ay1 = cx - side // 2, cy - side // 2, cx + side // 2, cy + side // 2
            stroke = max(4, min(18, _as_int(elem.get("stroke_px"), 10)))
            val_var = elem.get("val_var")
            raw_pct = state.get(val_var, elem.get("val", 50)) if val_var else elem.get("val", 50)
            pct = _as_num(raw_pct, 50.0)
            max_var = elem.get("max_var")
            max_v = _as_num(state.get(max_var), 0.0) if max_var else _as_num(elem.get("max"), 100.0)
            if max_v > 0 and (max_var or max_v != 100.0):
                pct = 100.0 * pct / max_v
            pct = max(0.0, min(100.0, pct))
            fg = _parse_hex_rgb(elem.get("color", COL_CYAN))
            trk = _parse_hex_rgb(elem.get("track_color", COL_TRACK))
            draw.arc([ax0, ay0, ax1, ay1], start=0, end=360, fill=trk, width=stroke)
            fg_draw.arc([ax0, ay0, ax1, ay1], start=0, end=360, fill=trk, width=stroke)
            if pct > 0:
                end_deg = -90 + (360.0 * pct / 100.0)
                draw.arc([ax0, ay0, ax1, ay1], start=-90, end=end_deg, fill=fg, width=stroke)
                fg_draw.arc([ax0, ay0, ax1, ay1], start=-90, end=end_deg, fill=fg, width=stroke)
            boxes.append({
                "id": eid,
                "type": etype,
                "x0": ax0, "y0": ay0, "x1": ax1, "y1": ay1,
                "is_backdrop": False,
                "fg_rgb": fg,
                "bg_rgb": _parse_hex_rgb(COL_CARD),
            })

        elif etype == "bar":
            val_var = elem.get("val_var")
            raw_pct = state.get(val_var, elem.get("val", 50)) if val_var else elem.get("val", 50)
            pct = _as_num(raw_pct, 50.0)
            pct = max(0.0, min(100.0, pct))
            fg = _parse_hex_rgb(elem.get("color", COL_MINT))
            trk = _parse_hex_rgb(elem.get("track_color", COL_TRACK))
            rad = max(2, min(h // 2, 10))
            draw.rounded_rectangle([x0, y0, x1, y1], radius=rad, fill=trk)
            fg_draw.rounded_rectangle([x0, y0, x1, y1], radius=rad, fill=trk)
            fill_w = max(rad * 2, int(round(w * pct / 100.0))) if pct > 0 else 0
            if fill_w > 0:
                draw.rounded_rectangle([x0, y0, min(x1, x0 + fill_w), y1], radius=rad, fill=fg)
                fg_draw.rounded_rectangle([x0, y0, min(x1, x0 + fill_w), y1], radius=rad, fill=fg)
            boxes.append({
                "id": eid,
                "type": etype,
                "x0": x0, "y0": y0, "x1": x1, "y1": y1,
                "is_backdrop": False,
                "fg_rgb": fg,
                "bg_rgb": _parse_hex_rgb(COL_CARD),
            })

        elif etype == "orb":
            side = min(w, h)
            cx = (x0 + x1) // 2
            cy = (y0 + y1) // 2
            active_var = elem.get("glow_var")
            is_active = bool(state.get(active_var, elem.get("active", True))) if active_var else True
            fg = _parse_hex_rgb(elem.get("color", COL_CYAN if is_active else COL_SECOND))
            r_outer = max(8, side // 2)
            r_inner = max(5, int(r_outer * (0.68 if is_active else 0.48)))
            glow_rgb = tuple(max(12, int(c * 0.35)) for c in fg)
            draw.ellipse([cx - r_outer, cy - r_outer, cx + r_outer, cy + r_outer], fill=glow_rgb)
            draw.ellipse([cx - r_inner, cy - r_inner, cx + r_inner, cy + r_inner], fill=fg)
            fg_draw.ellipse([cx - r_outer, cy - r_outer, cx + r_outer, cy + r_outer], fill=fg)
            boxes.append({
                "id": eid,
                "type": etype,
                "x0": cx - r_outer, "y0": cy - r_outer, "x1": cx + r_outer, "y1": cy + r_outer,
                "is_backdrop": False,
                "fg_rgb": fg,
                "bg_rgb": _parse_hex_rgb(COL_CARD),
            })

        elif etype == "button":
            bg = _parse_hex_rgb(elem.get("bg", COL_CYAN))
            fg = _parse_hex_rgb(elem.get("fg", "#061520"))
            label = _interp_text(elem.get("label", elem.get("text", "按钮")), state)
            rad = min(max(0, _as_int(elem.get("radius"), 20)), w // 2, h // 2)
            draw.rounded_rectangle([x0, y0, x1, y1], radius=rad, fill=bg)
            fg_draw.rounded_rectangle([x0, y0, x1, y1], radius=rad, fill=bg)
            btier = str(elem.get("tier", "body")).lower()
            font = _get_font(btier)
            bb = draw.textbbox((0, 0), label, font=font)
            tw, th = bb[2] - bb[0], bb[3] - bb[1]
            tx = x0 + (w - tw) // 2 - bb[0]
            ty = y0 + (h - th) // 2 - bb[1]
            draw.text((tx, ty), label, fill=fg, font=font)
            real_bb = draw.textbbox((tx, ty), label or " ", font=font)
            boxes.append({
                "id": eid,
                "type": etype,
                "tier": btier,
                "x0": min(x0, int(real_bb[0])), "y0": min(y0, int(real_bb[1])),
                "x1": max(x1, int(real_bb[2])), "y1": max(y1, int(real_bb[3])),
                "decl_box": (x0, y0, x1, y1),
                "line_count": 1,
                "text_val": label,
                "truncated_ellipsis": _has_ellipsis_truncation(label),
                "text_overflow_px": max(0, int(real_bb[2]) - x1, int(real_bb[3]) - y1),
                "is_backdrop": False,
                "fg_rgb": fg,
                "bg_rgb": bg,
            })

    # 物理 R=112 px 黑框遮光层：让遮罩外的一切区域变成纯黑（真机等效视野）
    black = Image.new("RGB", (SCREEN_W, SCREEN_H), (0, 0, 0))
    masked = Image.composite(base, black, _get_corner_mask_image())
    return masked, fg_only, boxes


def _eval_calc_expr(expr_str, state, allow_bare=False):
    s = str(expr_str or "").strip()
    if s.lower().startswith("calc(") and s.endswith(")"):
        body = s[5:-1].strip()
    elif allow_bare and any(ch in s for ch in ("+", "-", "*", "/", "%")):
        body = s
    else:
        return None
    if not body:
        return None

    def _eval_node(node):
        if isinstance(node, ast.Expression):
            return _eval_node(node.body)
        if isinstance(node, ast.Constant) and isinstance(node.value, (int, float)):
            return float(node.value)
        if isinstance(node, ast.Name):
            if node.id not in (state or {}):
                raise ValueError("unknown_var")
            return _as_num(state.get(node.id, 0))
        if isinstance(node, ast.UnaryOp):
            val = _eval_node(node.operand)
            if isinstance(node.op, ast.USub):
                return -val
            if isinstance(node.op, ast.UAdd):
                return +val
            raise ValueError("unsupported_unary")
        if isinstance(node, ast.BinOp):
            lval = _eval_node(node.left)
            rval = _eval_node(node.right)
            if isinstance(node.op, ast.Add):
                return lval + rval
            if isinstance(node.op, ast.Sub):
                return lval - rval
            if isinstance(node.op, ast.Mult):
                return lval * rval
            if isinstance(node.op, ast.Div):
                return (lval / rval) if abs(rval) > 1e-9 else 0.0
            if isinstance(node.op, ast.FloorDiv):
                return (lval // rval) if abs(rval) > 1e-9 else 0.0
            if isinstance(node.op, ast.Mod):
                return (lval % rval) if abs(rval) > 1e-9 else 0.0
            raise ValueError("unsupported_binop")
        raise ValueError("unsupported_ast")

    try:
        tree = ast.parse(body, mode="eval")
        res = _eval_node(tree)
        return int(round(res))
    except Exception:
        return None


def _eval_str_cond(cond_str, state):
    s = str(cond_str or "").strip()
    if not s:
        return False
    s = re.sub(r"\bstate\.([a-zA-Z_][a-zA-Z0-9_]*)", r"\1", s)
    s = s.replace("&&", " and ").replace("||", " or ")
    s = re.sub(r"(?<![=!<>])!(?!=)", " not ", s)
    s = re.sub(r"\btrue\b", "True", s, flags=re.IGNORECASE)
    s = re.sub(r"\bfalse\b", "False", s, flags=re.IGNORECASE)

    def _eval_node(node):
        if isinstance(node, ast.Expression):
            return bool(_eval_node(node.body))
        if isinstance(node, ast.Constant):
            return node.value
        if isinstance(node, ast.Name):
            if node.id == "True":
                return True
            if node.id == "False":
                return False
            return (state or {}).get(node.id)
        if isinstance(node, ast.UnaryOp):
            val = _eval_node(node.operand)
            if isinstance(node.op, ast.Not):
                return not bool(val)
            if isinstance(node.op, ast.USub):
                return -_as_num(val)
            if isinstance(node.op, ast.UAdd):
                return +_as_num(val)
            raise ValueError("unsupported_unary")
        if isinstance(node, ast.BoolOp):
            if isinstance(node.op, ast.And):
                for v in node.values:
                    if not bool(_eval_node(v)):
                        return False
                return True
            if isinstance(node.op, ast.Or):
                for v in node.values:
                    if bool(_eval_node(v)):
                        return True
                return False
            raise ValueError("unsupported_boolop")
        if isinstance(node, ast.BinOp):
            lv = _as_num(_eval_node(node.left))
            rv = _as_num(_eval_node(node.right))
            if isinstance(node.op, ast.Add):
                return lv + rv
            if isinstance(node.op, ast.Sub):
                return lv - rv
            if isinstance(node.op, ast.Mult):
                return lv * rv
            if isinstance(node.op, ast.Div):
                return (lv / rv) if abs(rv) > 1e-9 else 0.0
            if isinstance(node.op, ast.FloorDiv):
                return (lv // rv) if abs(rv) > 1e-9 else 0.0
            if isinstance(node.op, ast.Mod):
                return (lv % rv) if abs(rv) > 1e-9 else 0.0
            raise ValueError("unsupported_binop")
        if isinstance(node, ast.Compare):
            left_val = _eval_node(node.left)
            for op_node, comp_node in zip(node.ops, node.comparators):
                right_val = _eval_node(comp_node)
                if isinstance(op_node, ast.Eq):
                    ok = (bool(left_val) == bool(right_val)) if (isinstance(left_val, bool) or isinstance(right_val, bool)) else (
                        left_val == right_val if (isinstance(left_val, str) or isinstance(right_val, str)) else (_as_num(left_val) == _as_num(right_val))
                    )
                elif isinstance(op_node, ast.NotEq):
                    ok = not ((bool(left_val) == bool(right_val)) if (isinstance(left_val, bool) or isinstance(right_val, bool)) else (
                        left_val == right_val if (isinstance(left_val, str) or isinstance(right_val, str)) else (_as_num(left_val) == _as_num(right_val))
                    ))
                elif isinstance(op_node, ast.Gt):
                    ok = _as_num(left_val) > _as_num(right_val)
                elif isinstance(op_node, ast.GtE):
                    ok = _as_num(left_val) >= _as_num(right_val)
                elif isinstance(op_node, ast.Lt):
                    ok = _as_num(left_val) < _as_num(right_val)
                elif isinstance(op_node, ast.LtE):
                    ok = _as_num(left_val) <= _as_num(right_val)
                else:
                    raise ValueError("unsupported_cmp")
                if not ok:
                    return False
                left_val = right_val
            return True
        raise ValueError("unsupported_cond_ast")

    try:
        tree = ast.parse(s, mode="eval")
        return bool(_eval_node(tree))
    except Exception:
        return False


def _eval_if_cond(cond, state):
    if isinstance(cond, str):
        return _eval_str_cond(cond, state)
    if not isinstance(cond, dict):
        return bool(cond) if isinstance(cond, bool) else False
    var = str(cond.get("var", "")).strip()
    if not var:
        return False
    cur = (state or {}).get(var)
    if "eq" in cond:
        tgt = cond["eq"]
        if isinstance(tgt, bool) or isinstance(cur, bool):
            return bool(cur) == bool(tgt)
        return _as_num(cur) == _as_num(tgt)
    if "ne" in cond:
        tgt = cond["ne"]
        if isinstance(tgt, bool) or isinstance(cur, bool):
            return bool(cur) != bool(tgt)
        return _as_num(cur) != _as_num(tgt)
    cnum = _as_num(cur)
    if "gt" in cond and not (cnum > _as_num(cond["gt"])):
        return False
    if "gte" in cond and not (cnum >= _as_num(cond["gte"])):
        return False
    if "lt" in cond and not (cnum < _as_num(cond["lt"])):
        return False
    if "lte" in cond and not (cnum <= _as_num(cond["lte"])):
        return False
    return True


def _collect_rendered_vars(skill):
    vars_set = set()
    for elem in (skill.get("elements") or []):
        if not isinstance(elem, dict):
            continue
        for k in ("val_var", "glow_var", "text_var", "bind"):
            v = str(elem.get(k) or "").strip()
            if v:
                vars_set.add(v)
        for tk in ("text", "label"):
            txt = elem.get(tk)
            if isinstance(txt, str) and "{" in txt:
                for inner in re.findall(r"\{([^{}]+)\}", txt):
                    for tok in re.findall(r"[a-zA-Z_][a-zA-Z0-9_]*", inner):
                        vars_set.add(tok)
    return vars_set


def _exec_event_ops(state, ops, rand_max_map, tick_steps=1):
    mutated = []
    if not isinstance(ops, list):
        return mutated
    for op in ops:
        if not isinstance(op, dict):
            continue
        if isinstance(op.get("if"), (dict, str)) and isinstance(op.get("then"), list):
            branch = op["then"] if _eval_if_cond(op["if"], state) else op.get("else")
            if isinstance(branch, list):
                mutated.extend(_exec_event_ops(state, branch, rand_max_map, tick_steps=tick_steps))
            continue
        if isinstance(op.get("if"), (dict, str)) and "then" not in op and op.get("op"):
            if not _eval_if_cond(op["if"], state):
                continue
        act = str(op.get("op", "")).lower().strip()
        if act == "if":
            cond_expr = op.get("cond", op.get("if", op.get("when")))
            branch = op.get("then") if _eval_if_cond(cond_expr, state) else op.get("else")
            if isinstance(branch, list):
                mutated.extend(_exec_event_ops(state, branch, rand_max_map, tick_steps=tick_steps))
            continue
        var = str(op.get("var", "")).strip()
        if not var:
            continue
        if act == "inc":
            step_by = _as_int(op.get("by", op.get("value", op.get("val", 1))), 1)
            state[var] = _as_int(state.get(var, 0), 0) + step_by * max(1, int(tick_steps))
            mutated.append(var)
        elif act == "dec":
            step_by = _as_int(op.get("by", op.get("value", op.get("val", 1))), 1)
            new_v = _as_int(state.get(var, 0), 0) - step_by * max(1, int(tick_steps))
            if any(tok in var.lower() for tok in ("sec", "min", "hour", "remain", "left", "count")):
                new_v = max(0, new_v)
            state[var] = new_v
            mutated.append(var)
        elif act in ("rand", "roll"):
            mn = _as_int(op.get("min"), 1)
            mx = _as_int(op.get("max"), 6)
            if mx < mn:
                mn, mx = mx, mn
            rand_max_map[var] = mx
            cur = state.get(var)
            cand = (mn + mx + 1) // 2
            if cur == cand and mx > mn:
                cand = mn if cur != mn else mx
            state[var] = cand
            mutated.append(var)
        elif act == "set":
            raw_v = op["val"] if "val" in op else op.get("value", "")
            if isinstance(raw_v, str):
                calc_v = _eval_calc_expr(raw_v, state, allow_bare=True)
                state[var] = calc_v if calc_v is not None else raw_v
            else:
                state[var] = raw_v
            mutated.append(var)
        elif act == "toggle":
            cur_v = state.get(var)
            if isinstance(cur_v, bool):
                state[var] = (not cur_v)
            else:
                state[var] = 0 if cur_v else 1
            mutated.append(var)
        elif act == "fmt":
            tmpl = op.get("tmpl") if "tmpl" in op else op.get("template", "")
            state[var] = _interp_text(tmpl, state)
            mutated.append(var)
    return mutated


def _pick_tick_steps(s0, tick_ops):
    for k, v in (s0 or {}).items():
        lk = k.lower()
        if any(tok in lk for tok in ("sec", "remain", "left", "timer")) and isinstance(v, (int, float)) and not isinstance(v, bool):
            iv = int(v)
            if iv >= 60:
                return max(5, min(300, iv // 5))
            if iv >= 10:
                return max(2, min(10, iv // 3))
    return 1


def _build_3_states(skill):
    """生成 3 个核心生命周期状态：Frame 0 初始态、Frame 1 触发态、Frame 2 极值态。"""
    s0 = copy.deepcopy(skill.get("state") or {})
    s1 = copy.deepcopy(s0)

    events = skill.get("events") or {}
    rendered_vars = _collect_rendered_vars(skill)
    rand_max_map = {}
    primary_key = None
    mutated = []

    for ev_key in ("on_tap", "on_shake", "on_key1", "on_tick"):
        ev_ops = events.get(ev_key)
        if ev_key == "on_tap" and (not isinstance(ev_ops, list) or not ev_ops):
            for el in (skill.get("elements") or []):
                if isinstance(el, dict) and isinstance(el.get("on_tap"), list) and el["on_tap"]:
                    ev_ops = el["on_tap"]
                    break
        if not isinstance(ev_ops, list) or not ev_ops:
            continue
        steps = _pick_tick_steps(s0, ev_ops) if ev_key == "on_tick" else 1
        mutated = _exec_event_ops(s1, ev_ops, rand_max_map, tick_steps=steps)
        if mutated:
            primary_key = ev_key
            break

    # 若 on_tap/on_key1 仅切换了 running/active/status 等控制位（或尚未改变倒计时/进度变量），且存在 on_tick，则紧接着推演 on_tick
    tick_ops = events.get("on_tick")
    visibly_changed = any(
        (mv in rendered_vars) and (s1.get(mv) != s0.get(mv))
        for mv in mutated
    )
    only_control_changed = bool(mutated) and all(
        isinstance(s0.get(mv), bool)
        or any(tok in mv.lower() for tok in ("run", "active", "pause", "start", "stop", "flag", "glow", "mode", "state", "status", "phase"))
        for mv in set(mutated)
    )
    has_timer_vars_unchanged = any(
        any(tok in k.lower() for tok in ("sec", "remain", "left", "countdown", "timer", "progress"))
        and s1.get(k) == s0.get(k)
        for k in s0
    )
    if (
        primary_key in ("on_tap", "on_key1", "on_shake")
        and (not visibly_changed or only_control_changed or has_timer_vars_unchanged)
        and isinstance(tick_ops, list)
        and tick_ops
    ):
        steps = _pick_tick_steps(s0, tick_ops)
        tick_mutated = _exec_event_ops(s1, tick_ops, rand_max_map, tick_steps=steps)
        mutated.extend(tick_mutated)

    # 同步进度条与倒计时：若倒计时变量已递减且存在展示类 progress/pct 变量尚未变化，则按比例同步
    countdown_drop_ratio = None
    for k, v0 in s0.items():
        lk = k.lower()
        if any(tok in lk for tok in ("sec", "remain", "left")) and isinstance(v0, (int, float)) and not isinstance(v0, bool) and v0 > 0:
            v1 = _as_num(s1.get(k, v0))
            if v1 < float(v0):
                countdown_drop_ratio = max(0.05, min(1.0, (float(v0) - v1) / float(v0)))
                break
    if countdown_drop_ratio is not None:
        for k in list(s1.keys()):
            lk = k.lower()
            if k in rendered_vars and any(tok in lk for tok in ("pct", "progress", "ratio")) and s1.get(k) == s0.get(k):
                s1[k] = max(15, min(100, int(round(countdown_drop_ratio * 100.0))))

    s2 = copy.deepcopy(s1)
    for k, v in list(s2.items()):
        lk = k.lower()
        if k in rand_max_map:
            s2[k] = rand_max_map[k]
        elif any(tok in lk for tok in ("pct", "progress", "val", "batt")):
            s2[k] = 100
        elif any(tok in lk for tok in ("sec", "min", "hour")):
            s2[k] = 59
        elif isinstance(v, (int, float)) and not isinstance(v, bool):
            s2[k] = max(int(v), 99)

    return [s0, s1, s2]


def render_skill_frames(skill, out_dir=None):
    """渲染 3 帧真实 410x502 R=112 PNG 与 3 帧横向拼图，返回元数据字典。"""
    states = _build_3_states(skill)
    titles = ("Frame 0: 初始态", "Frame 1: 触发态", "Frame 2: 极值边界")
    frames = []
    fg_layers = []
    all_boxes = []

    for st in states:
        img, fg_img, boxes = _render_single_frame(skill, st)
        frames.append(img)
        fg_layers.append(fg_img)
        all_boxes.append(boxes)

    pad = 16
    sheet_w = SCREEN_W * 3 + pad * 4
    sheet_h = SCREEN_H + 54
    sheet = Image.new("RGB", (sheet_w, sheet_h), (16, 23, 39))
    sdraw = ImageDraw.Draw(sheet)
    lbl_font = _get_font("small")
    for idx, img in enumerate(frames):
        ox = pad + idx * (SCREEN_W + pad)
        sdraw.text((ox + 8, 12), titles[idx], fill=(148, 163, 184), font=lbl_font)
        sheet.paste(img, (ox, 40))

    buf = io.BytesIO()
    sheet.save(buf, format="PNG")
    sheet_bytes = buf.getvalue()

    frame_paths = []
    sheet_path = ""
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
        for idx, img in enumerate(frames):
            p = os.path.join(out_dir, "frame_%d.png" % idx)
            img.save(p, format="PNG")
            frame_paths.append(p)
        sheet_path = os.path.join(out_dir, "contact_sheet.png")
        with open(sheet_path, "wb") as f:
            f.write(sheet_bytes)

    return {
        "states": states,
        "frames": frames,
        "fg_layers": fg_layers,
        "boxes": all_boxes,
        "contact_sheet": sheet,
        "contact_sheet_bytes": sheet_bytes,
        "frame_paths": frame_paths,
        "sheet_path": sheet_path,
    }


DEFAULT_DEEPSEEK_API_URL = "https://api.deepseek.com/chat/completions"


def _resolve_llm_config():
    """按 LLM_API_KEY -> CPET_LLM_API_KEY -> DEEPSEEK_API_KEY 解析 LLM 配置，缺省 URL 自动回退 DeepSeek。"""
    api_key = (
        os.environ.get("LLM_API_KEY", "").strip()
        or os.environ.get("CPET_LLM_API_KEY", "").strip()
        or os.environ.get("DEEPSEEK_API_KEY", "").strip()
    )
    api_url = (
        os.environ.get("LLM_API_URL", "").strip()
        or os.environ.get("CPET_LLM_API_URL", "").strip()
    )
    if api_key and not api_url:
        api_url = DEFAULT_DEEPSEEK_API_URL
    model = (
        os.environ.get("LLM_MODEL", "").strip()
        or os.environ.get("CPET_LLM_MODEL", "").strip()
        or "deepseek-chat"
    )
    return api_key, api_url, model


def _resolve_vlm_config():
    """按 VLM_API_KEY -> CPET_VLM_API_KEY 解析 VLM 视觉评审配置。"""
    api_key = (
        os.environ.get("VLM_API_KEY", "").strip()
        or os.environ.get("CPET_VLM_API_KEY", "").strip()
    )
    api_url = (
        os.environ.get("VLM_API_URL", "").strip()
        or os.environ.get("CPET_VLM_API_URL", "").strip()
    )
    model = (
        os.environ.get("VLM_MODEL", "").strip()
        or os.environ.get("CPET_VLM_MODEL", "").strip()
        or "qwen-vl-plus"
    )
    return api_key, api_url, model


def _safe_exc_msg(exc):
    if isinstance(exc, urllib.error.HTTPError):
        body = ""
        try:
            body = exc.read().decode("utf-8", errors="replace").strip().replace("\n", " ")[:180]
        except Exception:
            body = ""
        return "HTTP %s%s" % (exc.code, (": " + body) if body else "")
    return "%s: %s" % (type(exc).__name__, str(exc)[:180])


def _call_external_vlm_with_diag(sheet_bytes, prompt_text):
    api_key, api_url, model = _resolve_vlm_config()
    if not api_key or not api_url:
        return None, ""
    b64 = base64.b64encode(sheet_bytes).decode("ascii")
    payload = {
        "model": model,
        "temperature": 0.1,
        "max_tokens": 500,
        "messages": [
            {
                "role": "system",
                "content": (
                    "你是 CyberPet (410x502, R=112 圆角 AMOLED, 280x456 居中安全区) 视觉 UI 质检官。"
                    "请逐项审查 3 帧拼图（Frame 0 初始 / Frame 1 触发 / Frame 2 极值）："
                    "1) 是否撞入黑色 R=112 四角盲区或屏幕外；"
                    "2) 是否存在元素/文字重叠（特别检查标题折行下边是否压到 arc/orb 或数字重叠）；"
                    "3) 是否存在按钮/文字溢出或骑跨圆角卡片底边线；"
                    "4) 标题是否粗暴截断成 '…' 或折成多行（要求 ≤8 汉字单行）；"
                    "5) 深底对比度与 Frame 0 vs Frame 1 交互变化。"
                    '只输出 JSON：{"passed":bool,"score":0-100,"issues":["包含具体元素与像素定位"],"hints":["包含精确坐标/字数修改建议"]}。'
                ),
            },
            {
                "role": "user",
                "content": [
                    {"type": "text", "text": "用户需求: %s" % prompt_text},
                    {"type": "image_url", "image_url": {"url": "data:image/png;base64," + b64}},
                ],
            },
        ],
    }
    req = urllib.request.Request(
        api_url,
        data=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        headers={
            "Content-Type": "application/json",
            "Authorization": "Bearer " + api_key,
        },
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=12) as resp:
            data = json.loads(resp.read().decode("utf-8"))
        raw_txt = data["choices"][0]["message"]["content"]
        s = raw_txt.find("{")
        e = raw_txt.rfind("}")
        if s != -1 and e > s:
            return json.loads(raw_txt[s : e + 1]), ""
        err_msg = "VLM response missing JSON object"
        logger.warning("%s", err_msg)
        return None, err_msg
    except Exception as exc:
        err_msg = _safe_exc_msg(exc)
        logger.warning("External VLM call failed: %s", err_msg)
        return None, err_msg


def _call_external_vlm(sheet_bytes, prompt_text):
    obj, _ = _call_external_vlm_with_diag(sheet_bytes, prompt_text)
    return obj


def _is_concentric_ring_inner(ring_box, inner_box):
    """判定 inner_box (orb 或非标题居中短标签) 是否同心/嵌套位于 ring_box (arc/ring) 内部。"""
    if ring_box.get("type") not in ("arc", "ring"):
        return False
    it = inner_box.get("type")
    inner_is_title = (
        inner_box.get("tier") == "title"
        or "title" in inner_box["id"].lower()
        or "hdr" in inner_box["id"].lower()
    )
    if it == "orb":
        pass
    elif it in ("hero", "text") and not inner_is_title:
        txt = str(inner_box.get("text_val", "")).strip()
        if inner_box.get("line_count", 1) > 1 or len(txt) > 10:
            return False
    else:
        return False

    margin = 4
    inside = (
        inner_box["x0"] >= ring_box["x0"] + margin
        and inner_box["x1"] <= ring_box["x1"] - margin
        and inner_box["y0"] >= ring_box["y0"] + margin
        and inner_box["y1"] <= ring_box["y1"] - margin
    )
    if not inside:
        return False

    rcx = (ring_box["x0"] + ring_box["x1"]) * 0.5
    rcy = (ring_box["y0"] + ring_box["y1"]) * 0.5
    icx = (inner_box["x0"] + inner_box["x1"]) * 0.5
    icy = (inner_box["y0"] + inner_box["y1"]) * 0.5
    rw = max(1, ring_box["x1"] - ring_box["x0"])
    rh = max(1, ring_box["y1"] - ring_box["y0"])
    return abs(icx - rcx) <= rw * 0.30 and abs(icy - rcy) <= rh * 0.30


def critique_frames(render_res, prompt_text="", skip_external_vlm=False):
    """确定性真实像素包围盒自检 + 可选多模态 VLM 联合评审，返回 score / passed / issues / hints。"""
    issues = []
    hints = []
    score = 100
    seen_issue_keys = set()

    def _add_issue(code, elem_id, penalty, msg, hint):
        nonlocal score
        key = (code, elem_id)
        if key in seen_issue_keys:
            return
        seen_issue_keys.add(key)
        score -= penalty
        issues.append({"code": code, "element": elem_id, "message": msg})
        hints.append(hint)

    for f_idx, boxes in enumerate(render_res["boxes"]):
        card_boxes = [b for b in boxes if b.get("type") == "card"]
        fg_boxes = [b for b in boxes if not b["is_backdrop"]]
        for b in fg_boxes:
            eid = b["id"]
            # 1. 屏幕越界
            if b["x0"] < 0 or b["y0"] < 0 or b["x1"] > SCREEN_W or b["y1"] > SCREEN_H:
                _add_issue(
                    "out_of_bounds",
                    eid,
                    30,
                    "Frame %d 元素 [%s] 超出 410x502 屏幕边界 (%d,%d..%d,%d)" % (
                        f_idx, eid, b["x0"], b["y0"], b["x1"], b["y1"]
                    ),
                    "将 [%s] 收缩到 [24..386, 52..436] 安全区内部" % eid,
                )

            # 2. R=112 物理圆角裁切检查（采样四角包络点）
            corners = (
                (max(0, b["x0"]), max(0, b["y0"])),
                (min(SCREEN_W - 1, b["x1"] - 1), max(0, b["y0"])),
                (max(0, b["x0"]), min(SCREEN_H - 1, b["y1"] - 1)),
                (min(SCREEN_W - 1, b["x1"] - 1), min(SCREEN_H - 1, b["y1"] - 1)),
            )
            clipped_pts = [pt for pt in corners if not ui_panel_visible(pt[0], pt[1], CORNER_R)]
            if clipped_pts:
                _add_issue(
                    "corner_clip",
                    eid,
                    30,
                    "Frame %d 元素 [%s] 撞入 R=112 物理圆角盲区（角点 %s）" % (f_idx, eid, clipped_pts[0]),
                    "将 [%s] 向内缩进避开 R=112 圆角（顶部/底部安全宽度 x=64..346，中间安全 y=52..450）" % eid,
                )

            # 3. 对比度检查
            cr = _contrast_ratio(b["fg_rgb"], b["bg_rgb"])
            if cr < 3.0:
                _add_issue(
                    "low_contrast",
                    eid,
                    20,
                    "Frame %d 元素 [%s] 对比度过低 (%.2f < 3.0)" % (f_idx, eid, cr),
                    "将 [%s] 前景色提高为高对比亮色（如 #F8FAFC 或 #38BDF8）" % eid,
                )

            # 4. 标题粗暴截断 / 多行溢出检查（基于真实 PIL textbbox）
            is_title_like = (
                b.get("tier") == "title"
                or "title" in eid.lower()
                or "hdr" in eid.lower()
            )
            if is_title_like and (
                b.get("truncated_ellipsis")
                or b.get("line_count", 1) >= 2
                or b.get("text_overflow_px", 0) > 2
            ):
                _add_issue(
                    "title_truncation",
                    eid,
                    20,
                    "Frame %d 标题 [%s] 存在截断或折行溢出 (%d 行, 底越界 %d px, \"%s\")" % (
                        f_idx, eid, b.get("line_count", 1), b.get("text_overflow_px", 0), b.get("text_val", "")
                    ),
                    "将标题 [%s] 精简至 ≤8 个汉字单行显示，严禁直接照抄长 prompt 或带 '…' 截断" % eid,
                )

            # 5. 卡片容器溢出检查（包含底部骑跨卡片底边线）
            if card_boxes:
                card = card_boxes[0]
                ov_bot = b["y1"] - card["y1"]
                ov_top = card["y0"] - b["y0"]
                ov_left = card["x0"] - b["x0"]
                ov_right = b["x1"] - card["x1"]
                # 若元素整体原本就在卡片区域内/附近（而非故意独立放到卡片外部的顶部/底部悬浮条），或其边框骑跨/超出卡片边界，严判溢出
                straddles_or_inside = not (b["y1"] < card["y0"] - 4 or b["y0"] > card["y1"] + 4)
                if ov_bot > 0 and b["y0"] < card["y1"] + 4:
                    _add_issue(
                        "card_overflow",
                        eid,
                        25,
                        "Frame %d [%s] 底边 y=%d 溢出/骑跨卡片 [%s] 底边 y=%d 达 %d px" % (
                            f_idx, eid, b["y1"], card["id"], card["y1"], ov_bot
                        ),
                        "将 [%s] 上移至少 %d px（保留 ≥10px 内边距）或扩高卡片 [%s] 至 h>=%d" % (
                            eid, ov_bot + 10, card["id"], (b["y1"] - card["y0"]) + 10
                        ),
                    )
                elif straddles_or_inside and (ov_top > 0 or ov_left > 0 or ov_right > 0):
                    max_ov = max(ov_top, ov_left, ov_right)
                    _add_issue(
                        "card_overflow",
                        eid,
                        25,
                        "Frame %d [%s](%d,%d..%d,%d) 溢出卡片 [%s](%d,%d..%d,%d) %d px" % (
                            f_idx, eid, b["x0"], b["y0"], b["x1"], b["y1"],
                            card["id"], card["x0"], card["y0"], card["x1"], card["y1"], max_ov
                        ),
                        "将 [%s] 收缩到卡片 [%s] 内边距范围 [%d..%d, %d..%d]" % (
                            eid, card["id"], card["x0"] + 8, card["x1"] - 8, card["y0"] + 8, card["y1"] - 10
                        ),
                    )

        # 6. 前景元素真实像素 AABB 重叠（字压字 / 标题压圆环 / 组件碰撞；跳过环内同心嵌套 orb/短标签）
        for i in range(len(fg_boxes)):
            for j in range(i + 1, len(fg_boxes)):
                a, b = fg_boxes[i], fg_boxes[j]
                if _is_concentric_ring_inner(a, b) or _is_concentric_ring_inner(b, a):
                    continue
                ix0 = max(a["x0"], b["x0"])
                iy0 = max(a["y0"], b["y0"])
                ix1 = min(a["x1"], b["x1"])
                iy1 = min(a["y1"], b["y1"])
                ov_w = ix1 - ix0
                ov_h = iy1 - iy0
                if ov_w > 2 and ov_h > 2:
                    pair_key = "%s+%s" % (a["id"], b["id"])
                    top_e, bot_e = (a, b) if a["y0"] <= b["y0"] else (b, a)
                    _add_issue(
                        "overlap",
                        pair_key,
                        25,
                        "Frame %d [%s](y=%d..%d) 与 [%s](y=%d..%d) 发生视觉重叠 (%d×%d px，垂直重叠 %d px)" % (
                            f_idx, top_e["id"], top_e["y0"], top_e["y1"],
                            bot_e["id"], bot_e["y0"], bot_e["y1"],
                            ov_w, ov_h, ov_h
                        ),
                        "%s 下边界 y=%d 与 %s 上边界 y=%d 重叠 %d px，请精简标题或将 %s 下移至少 %d px 保持 ≥10px 间距" % (
                            top_e["id"], top_e["y1"], bot_e["id"], bot_e["y0"], ov_h, bot_e["id"], ov_h + 10
                        ),
                    )

    # 5. 跨帧触发像素变化（验证 Frame 0 vs Frame 1 真有状态变化）
    f0, f1 = render_res["frames"][0], render_res["frames"][1]
    diff = ImageChops.difference(f0, f1).convert("L")
    changed_px = sum(1 for v in diff.getdata() if v > 12)
    diff_ratio = changed_px / float(SCREEN_W * SCREEN_H)
    if diff_ratio < 0.0015:
        _add_issue(
            "no_visual_change",
            "events",
            22,
            "Frame 0 与 Frame 1 像素差异仅 %.3f%%，交互触发后画面几乎无变化" % (diff_ratio * 100.0),
            "为按钮/摇晃事件绑定可见 state 变量变化并在文本或进度条中插值展示",
        )

    score = max(0, min(100, score))
    vlm_ext, vlm_err = (None, "") if skip_external_vlm else _call_external_vlm_with_diag(render_res["contact_sheet_bytes"], prompt_text)
    if isinstance(vlm_ext, dict):
        for h in vlm_ext.get("hints") or []:
            if isinstance(h, str) and h.strip() and h.strip() not in hints:
                hints.append(h.strip())
        for msg in vlm_ext.get("issues") or []:
            if isinstance(msg, str) and msg.strip():
                issues.append({"code": "vlm_review", "element": "global", "message": msg.strip()})
        if "score" in vlm_ext:
            try:
                score = int(round((score + int(vlm_ext["score"])) / 2.0))
            except (TypeError, ValueError):
                pass
        if vlm_ext.get("passed") is False:
            score = min(score, 75)

    passed = (len(issues) == 0 and score >= 85)
    vlm_used = bool(vlm_ext is not None)
    return {
        "passed": passed,
        "score": score,
        "diff_ratio_f0_f1": round(diff_ratio, 4),
        "issues": issues,
        "hints": hints,
        "vlm_used": vlm_used,
        "vlm_mode": "remote_vlm" if vlm_used else "heuristic_bbox",
        "vlm_error": vlm_err,
    }


LLM_SYSTEM_PROMPT_V2 = (
    "你是 CyberPet revA3 嵌入式微技能工程师。为 410x502 AMOLED 圆角屏 (R=112，居中 280x456 逻辑安全区) "
    "生成声明式 DSL 2.0 JSON（严格只输出 JSON）。\n"
    "1. 顶层字段: format='cpet-dsl', version=2, name, state, events{on_tap/on_shake/on_tick/on_key1:[...]}, elements[...]。\n"
    "2. 安全区与防截断硬预算:\n"
    "   - card 背景框: x=24, y=52, w=362, h=340 (即 x=24..386, y=52..392)，严禁碰撞四角 R=112 盲区。\n"
    "   - 标题 hero(tier='title'): x=44, y=62, w=322, h=32，必须 ≤8 个汉字单行显示；严禁直接照抄长 prompt，严禁出现 '…' 截断！\n"
    "   - 副标题/提示 text(tier='body'): ≤12 个汉字；按钮 button label: ≤6 个汉字。\n"
    "   - 卡片内垂直间距预算: 相邻元素纵向间距 >=10px，最底部按钮底边 y+h <= card.y+card.h-12（严禁骑跨卡片底边线）。\n"
    "3. 完整 skill_canvas_fx 与传感动作:\n"
    "   - elements type 支持: card | hero | text | arc (val_var/stroke_px) | bar (val_var) | orb (glow_var) | button。\n"
    "   - arc 圆环若放在标题下方，需与标题保持 >=10px，数字读数优先独立排在圆环下方避免描边压字。\n"
    "   - events op 支持: inc, dec, set, toggle, rand(min,max), vibrate(ms,level), led(rgb,ms), a2dp, fmt。\n"
    "4. 三档权限与安全红线: 严禁生成任何 USER_ONLY 工具/指令 (pmic_raw_0x22, power_off, pin_modify, nvs_erase, "
    "export_keys, usbmsc, net_wifi_config, bt_pair_config, raw_hw_access, music.set_playlist, music.current_track, "
    "gallery.delete, gallery.import, voice.transcribe) 或把屏幕亮度/背光设为 0。"
)


def format_pixel_repair_feedback(critique, twin_report=None):
    """生成结构化像素级修复反馈（真实包围盒重叠、底边溢出、截断与 BoardTwin 硬件激励回执）。"""
    lines = []
    if critique:
        lines.append("视觉评分: %s/100 (passed=%s)" % (critique.get("score"), critique.get("passed")))
        for it in critique.get("issues") or []:
            lines.append("- [%s/%s] %s" % (it.get("code"), it.get("element"), it.get("message")))
        for h in critique.get("hints") or []:
            lines.append("  建议: %s" % h)
    if isinstance(twin_report, dict) and twin_report:
        periph = twin_report.get("peripherals_triggered") or {}
        lines.append(
            "BoardTwin 硬件激励回执: hw_passed=%s, pixel_changed=%s (diff=%.4f), "
            "stimuli=%s, motor=%s, led=%s, imu_shakes=%s, security_violations=%s" % (
                twin_report.get("hw_stimuli_passed"),
                twin_report.get("pixel_changed"),
                float(twin_report.get("pixel_diff_ratio", 0.0)),
                twin_report.get("stimuli_injected"),
                periph.get("dldo1_motor_events"),
                periph.get("ws2812_led_events"),
                periph.get("imu_shakes"),
                twin_report.get("security_violations"),
            )
        )
    return "\n".join(lines)


def _call_external_llm_repair_with_diag(skill, critique, prompt_text, twin_report=None):
    api_key, api_url, model = _resolve_llm_config()
    if not api_key or not api_url:
        return None, ""
    feedback = format_pixel_repair_feedback(critique, twin_report=twin_report)
    user_msg = (
        "原始需求: %s\n\n当前候选 DSL:\n%s\n\n像素级质检与硬件回执:\n%s\n\n"
        "请严格按建议修复所有重叠、溢出、截断与事件绑定问题，只输出修复后的完整 JSON。"
    ) % (prompt_text, json.dumps(skill, ensure_ascii=False), feedback)
    req = urllib.request.Request(
        api_url,
        data=json.dumps({
            "model": model,
            "temperature": 0.1,
            "max_tokens": 1400,
            "messages": [
                {"role": "system", "content": LLM_SYSTEM_PROMPT_V2},
                {"role": "user", "content": user_msg},
            ],
        }, ensure_ascii=False).encode("utf-8"),
        headers={"Content-Type": "application/json", "Authorization": "Bearer " + api_key},
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=20) as resp:
            data = json.loads(resp.read().decode("utf-8"))
        raw_txt = data["choices"][0]["message"]["content"]
        s, e = raw_txt.find("{"), raw_txt.rfind("}")
        if s != -1 and e > s:
            obj = json.loads(raw_txt[s : e + 1])
            if isinstance(obj, dict) and isinstance(obj.get("elements"), list):
                return obj, ""
        err_msg = "LLM repair JSON missing elements list"
        logger.warning("%s", err_msg)
        return None, err_msg
    except Exception as exc:
        err_msg = _safe_exc_msg(exc)
        logger.warning("External LLM repair failed: %s", err_msg)
        return None, err_msg


def _call_external_llm_repair(skill, critique, prompt_text, twin_report=None):
    obj, _ = _call_external_llm_repair_with_diag(skill, critique, prompt_text, twin_report=twin_report)
    return obj


def _generate_initial_skill_with_diag(prompt_text):
    """内置默认 DSL 2.0 生成器；按 LLM_API_KEY->CPET_LLM_API_KEY->DEEPSEEK_API_KEY 调真 LLM，返回 (skill, used_remote_llm, llm_error)。"""
    api_key, api_url, model = _resolve_llm_config()
    llm_error = ""
    if api_key and api_url:
        req = urllib.request.Request(
            api_url,
            data=json.dumps({
                "model": model,
                "temperature": 0.2,
                "max_tokens": 1400,
                "messages": [
                    {"role": "system", "content": LLM_SYSTEM_PROMPT_V2},
                    {"role": "user", "content": prompt_text},
                ],
            }, ensure_ascii=False).encode("utf-8"),
            headers={"Content-Type": "application/json", "Authorization": "Bearer " + api_key},
            method="POST",
        )
        try:
            with urllib.request.urlopen(req, timeout=20) as resp:
                data = json.loads(resp.read().decode("utf-8"))
            raw_txt = data["choices"][0]["message"]["content"]
            s, e = raw_txt.find("{"), raw_txt.rfind("}")
            if s != -1 and e > s:
                obj = json.loads(raw_txt[s : e + 1])
                if isinstance(obj, dict) and isinstance(obj.get("elements"), list):
                    return obj, True, ""
                llm_error = "LLM initial response missing elements list"
            else:
                llm_error = "LLM initial response missing JSON object"
            logger.warning("%s", llm_error)
        except Exception as exc:
            llm_error = _safe_exc_msg(exc)
            logger.warning("External LLM initial generation failed: %s", llm_error)

    skill = _build_fallback_skill(prompt_text)
    return skill, False, llm_error


def _generate_initial_skill_impl(prompt_text):
    """内置默认 DSL 2.0 生成器（兼容返回 (skill, used_remote_llm)）。"""
    skill, used, _ = _generate_initial_skill_with_diag(prompt_text)
    return skill, used


def generate_initial_skill(prompt_text):
    """内置默认 DSL 2.0 生成器（兼容返回 skill dict；按 LLM_API_KEY->CPET_LLM_API_KEY->DEEPSEEK_API_KEY 调真 LLM）。"""
    skill, _ = _generate_initial_skill_impl(prompt_text)
    return skill


def _build_fallback_skill(prompt_text):
    p = str(prompt_text or "微技能").strip()
    lp = p.lower()
    is_shake = any(k in lp for k in ("摇", "晃", "骰", "抽签", "shake", "dice"))
    is_timer = any(k in lp for k in ("番茄", "倒计时", "计时", "闹钟", "timer"))
    is_env = any(k in lp for k in ("温", "湿", "气压", "海拔", "楼层", "环境", "校园", "gps", "位置", "仪表", "baro", "campus", "env"))
    title = _condense_short_title(p, fallback="AI 微技能", max_chars=8)

    if is_shake:
        return {
            "format": "cpet-dsl",
            "version": 2,
            "name": "ai_shake_dice",
            "state": {"dice": 1, "rolls": 0, "pct": 16, "note": "摇一摇或点击决策"},
            "events": {
                "on_shake": [
                    {"op": "rand", "var": "dice", "min": 1, "max": 6},
                    {"op": "inc", "var": "rolls", "by": 1},
                    {"op": "inc", "var": "pct", "by": 28},
                    {"op": "vibrate", "ms": 120, "level": 2},
                    {"op": "led", "rgb": COL_CYAN, "ms": 400},
                    {"op": "set", "var": "note", "val": "摇晃结果已锁定"},
                ],
                "on_tap": [
                    {"op": "rand", "var": "dice", "min": 1, "max": 6},
                    {"op": "inc", "var": "rolls", "by": 1},
                    {"op": "inc", "var": "pct", "by": 28},
                    {"op": "vibrate", "ms": 80, "level": 1},
                    {"op": "set", "var": "note", "val": "点击结果已锁定"},
                ],
            },
            "elements": [
                {"id": "bg_card", "type": "card", "x": 24, "y": 52, "w": 362, "h": 340, "bg": COL_CARD, "border": COL_BORDER},
                {"id": "title_lbl", "type": "hero", "x": 44, "y": 62, "w": 322, "h": 32, "text": title, "tier": "title", "color": COL_CYAN},
                {"id": "dice_lbl", "type": "hero", "x": 115, "y": 112, "w": 180, "h": 60, "text": "{dice}", "tier": "num_lg", "color": COL_TEXT},
                {"id": "roll_bar", "type": "bar", "x": 54, "y": 190, "w": 302, "h": 18, "val_var": "pct", "color": COL_MINT},
                {"id": "note_lbl", "type": "text", "x": 44, "y": 230, "w": 322, "h": 36, "text": "{note}", "tier": "body", "color": COL_SECOND},
                {"id": "btn_roll", "type": "button", "x": 85, "y": 318, "w": 240, "h": 46, "label": "摇一摇 / 再试", "bg": COL_CYAN, "fg": "#052028"},
            ],
        }

    if is_timer:
        return {
            "format": "cpet-dsl",
            "version": 2,
            "name": "ai_focus_timer",
            "state": {"min": 25, "sec": 0, "pct": 30, "active": 0, "status": "点击开始节奏"},
            "events": {
                "on_tap": [
                    {"op": "toggle", "var": "active"},
                    {"op": "inc", "var": "pct", "by": 35},
                    {"op": "vibrate", "ms": 80, "level": 1},
                    {"op": "set", "var": "status", "val": "呼吸引导中"},
                ]
            },
            "elements": [
                {"id": "bg_card", "type": "card", "x": 24, "y": 52, "w": 362, "h": 340, "bg": COL_CARD, "border": COL_BORDER},
                {"id": "title_lbl", "type": "hero", "x": 44, "y": 62, "w": 322, "h": 32, "text": title, "tier": "title", "color": COL_CYAN},
                {"id": "ring_pct", "type": "arc", "x": 147, "y": 106, "w": 116, "h": 116, "val_var": "pct", "color": COL_CYAN, "stroke_px": 10},
                {"id": "time_lbl", "type": "hero", "x": 115, "y": 232, "w": 180, "h": 44, "text": "{min:02}:{sec:02}", "tier": "num_md", "color": COL_TEXT},
                {"id": "sub_lbl", "type": "text", "x": 44, "y": 284, "w": 322, "h": 30, "text": "{status}", "tier": "body", "color": COL_SECOND},
                {"id": "btn_go", "type": "button", "x": 85, "y": 326, "w": 240, "h": 46, "label": "开始 / 暂停", "bg": COL_CYAN, "fg": "#052028"},
            ],
        }

    if is_env:
        return {
            "format": "cpet-dsl",
            "version": 2,
            "name": "ai_env_gauge",
            "state": {"temp": 25, "hum": 54, "pct": 54, "active": 0},
            "events": {
                "on_tap": [
                    {"op": "inc", "var": "temp", "by": 2},
                    {"op": "inc", "var": "pct", "by": 20},
                    {"op": "toggle", "var": "active"},
                    {"op": "vibrate", "ms": 80, "level": 1},
                    {"op": "led", "rgb": COL_MINT, "ms": 350},
                ]
            },
            "elements": [
                {"id": "bg_card", "type": "card", "x": 24, "y": 52, "w": 362, "h": 340, "bg": COL_CARD, "border": COL_BORDER},
                {"id": "title_lbl", "type": "hero", "x": 44, "y": 62, "w": 322, "h": 32, "text": title, "tier": "title", "color": COL_MINT},
                {"id": "orb_live", "type": "orb", "x": 173, "y": 110, "w": 64, "h": 64, "glow_var": "active", "color": COL_MINT},
                {"id": "val_lbl", "type": "hero", "x": 52, "y": 188, "w": 306, "h": 48, "text": "{temp}°C · 湿度 {hum}%", "tier": "num_md", "color": COL_TEXT},
                {"id": "hum_bar", "type": "bar", "x": 54, "y": 256, "w": 302, "h": 18, "val_var": "pct", "color": COL_MINT},
                {"id": "btn_refresh", "type": "button", "x": 90, "y": 318, "w": 230, "h": 46, "label": "刷新采样", "bg": COL_MINT, "fg": "#052018"},
            ],
        }

    return {
        "format": "cpet-dsl",
        "version": 2,
        "name": "ai_counter_skill",
        "state": {"count": 0, "pct": 20, "active": 0, "note": "点击或摇一摇触发"},
        "events": {
            "on_tap": [
                {"op": "inc", "var": "count", "by": 1},
                {"op": "inc", "var": "pct", "by": 25},
                {"op": "toggle", "var": "active"},
                {"op": "vibrate", "ms": 80, "level": 1},
                {"op": "led", "rgb": COL_CYAN, "ms": 350},
                {"op": "set", "var": "note", "val": "已记录一次互动!"},
            ]
        },
        "elements": [
            {"id": "bg_card", "type": "card", "x": 24, "y": 52, "w": 362, "h": 340, "bg": COL_CARD, "border": COL_BORDER},
            {"id": "title_lbl", "type": "hero", "x": 44, "y": 62, "w": 322, "h": 32, "text": title, "tier": "title", "color": COL_CYAN},
            {"id": "count_lbl", "type": "hero", "x": 95, "y": 112, "w": 220, "h": 60, "text": "{count}", "tier": "num_lg", "color": COL_TEXT},
            {"id": "prog_bar", "type": "bar", "x": 54, "y": 190, "w": 302, "h": 18, "val_var": "pct", "color": COL_CYAN},
            {"id": "note_lbl", "type": "text", "x": 44, "y": 230, "w": 322, "h": 36, "text": "{note}", "tier": "body", "color": COL_SECOND},
            {"id": "btn_act", "type": "button", "x": 85, "y": 318, "w": 240, "h": 46, "label": "点我触发 +1", "bg": COL_CYAN, "fg": "#062129"},
        ],
    }


def apply_deterministic_repairs(skill, critique, prompt_text=""):
    """根据视觉批注确定性修正圆角越界、标题截断、卡片溢出、元素重叠、低对比度和无事件响应问题。"""
    fixed = copy.deepcopy(skill)
    elements = fixed.get("elements") or []
    issue_codes = {it["code"] for it in critique.get("issues", [])}

    # 1. 先确保所有元素转换为明确像素坐标并修复对比度、标题截断与圆角越界
    for elem in elements:
        if not isinstance(elem, dict):
            continue
        x0, y0, x1, y1 = _resolve_elem_box(elem)
        w = min(SCREEN_W - 44, max(24, x1 - x0))
        h = min(SCREEN_H - 96, max(16, y1 - y0))
        y0 = max(52, min(SCREEN_H - 52 - h, y0))
        lx_top, rx_top = safe_x_bounds_for_y(y0, CORNER_R)
        lx_bot, rx_bot = safe_x_bounds_for_y(y0 + h, CORNER_R)
        safe_l = max(24, lx_top + 6, lx_bot + 6)
        safe_r = min(SCREEN_W - 24, rx_top - 6, rx_bot - 6)
        avail_w = max(40, safe_r - safe_l)
        if w > avail_w:
            w = avail_w
        x0 = max(safe_l, min(safe_r - w, x0))

        for k in ("rx", "ry", "rw", "rh", "align"):
            elem.pop(k, None)
        elem["x"] = int(x0)
        elem["y"] = int(y0)
        elem["w"] = int(w)
        elem["h"] = int(h)

        etype = str(elem.get("type", "")).lower()
        if etype == "ring":
            etype = "arc"
            elem["type"] = "arc"
        eid = str(elem.get("id", "")).lower()
        is_title_like = (
            str(elem.get("tier", "")).lower() == "title"
            or "title" in eid
            or "hdr" in eid
        )
        if etype in ("hero", "text") and is_title_like and "title_truncation" in issue_codes:
            src_txt = prompt_text or elem.get("text", "")
            elem["text"] = _condense_short_title(src_txt, fallback="AI 微技能", max_chars=8)
            elem["h"] = min(max(30, elem["h"]), 36)
            elem["w"] = min(avail_w, max(elem["w"], min(322, avail_w)))
            elem["x"] = max(safe_l, min(safe_r - elem["w"], (SCREEN_W - elem["w"]) // 2))

        if etype in ("hero", "text") and "low_contrast" in issue_codes:
            fg = _parse_hex_rgb(elem.get("color", COL_TEXT))
            if _contrast_ratio(fg, _parse_hex_rgb(COL_CARD)) < 3.5:
                elem["color"] = COL_TEXT
        elif etype == "button" and "low_contrast" in issue_codes:
            elem["bg"] = COL_CYAN
            elem["fg"] = "#052028"

    card_elem = next((e for e in elements if isinstance(e, dict) and str(e.get("type", "")).lower() == "card"), None)
    fg_elems = [e for e in elements if isinstance(e, dict) and str(e.get("type", "")).lower() != "card"]

    # 识别同心/嵌套在 arc/ring 内部的 orb 或短居中标签，保持嵌套关系不被纵向重排拆散
    ring_elems = [e for e in fg_elems if str(e.get("type", "")).lower() == "arc"]
    nested_map = {}  # id(child_elem) -> parent_ring_elem
    for child in fg_elems:
        ct = str(child.get("type", "")).lower()
        cid = str(child.get("id", "")).lower()
        c_is_title = str(child.get("tier", "")).lower() == "title" or "title" in cid or "hdr" in cid
        if ct == "orb":
            cand_txt = ""
        elif ct in ("hero", "text") and not c_is_title:
            cand_txt = str(child.get("text") if child.get("text") is not None else (child.get("text_var") or "")).strip()
            if len(cand_txt) > 12:
                continue
        else:
            continue
        ccx = child["x"] + child["w"] * 0.5
        ccy = child["y"] + child["h"] * 0.5
        for ring in ring_elems:
            rcx = ring["x"] + ring["w"] * 0.5
            rcy = ring["y"] + ring["h"] * 0.5
            if (
                child["x"] >= ring["x"] - 4
                and child["x"] + child["w"] <= ring["x"] + ring["w"] + 4
                and child["y"] >= ring["y"] - 4
                and child["y"] + child["h"] <= ring["y"] + ring["h"] + 4
                and abs(ccx - rcx) <= ring["w"] * 0.35
                and abs(ccy - rcy) <= ring["h"] * 0.35
            ):
                nested_map[id(child)] = ring
                break

    layout_elems = [e for e in fg_elems if id(e) not in nested_map]
    layout_elems.sort(key=lambda e: (e["y"], e["x"]))

    # 文本真实换行高度估算：防止声明 h=24 但实际折两行时居中渲染向上/下凸出导致 overlap
    _tmp_img = Image.new("RGB", (SCREEN_W, SCREEN_H), (0, 0, 0))
    _tmp_draw = ImageDraw.Draw(_tmp_img)
    _ref_state = copy.deepcopy(fixed.get("state") or {})
    for e in layout_elems:
        et = str(e.get("type", "")).lower()
        if et in ("hero", "text"):
            raw_t = e.get("text")
            if raw_t is None and e.get("text_var"):
                raw_t = "{%s}" % str(e.get("text_var")).strip()
            txt_v = _interp_text(raw_t or "", _ref_state)
            font = _get_font(str(e.get("tier", "body")).lower())
            lines = _wrap_text_lines(_tmp_draw, txt_v, font, max(20, int(e["w"]) - 12))
            lh_sum = 0
            for ln in lines:
                bb = _tmp_draw.textbbox((0, 0), ln or " ", font=font)
                lh_sum += max(14, bb[3] - bb[1])
            real_th = lh_sum + max(0, (len(lines) - 1) * 4) + 6
            if real_th > e["h"]:
                e["h"] = int(min(120, real_th))

    # 2. 卡片边界与纵向间距统一重排（消除 overlap 与 card_overflow，保持 >=10px 间距与底边留白）
    y_top = (card_elem["y"] + 10) if card_elem is not None else 60
    max_bottom = 432
    gap = 10
    total_fg_h = sum(e["h"] for e in layout_elems) + max(0, (len(layout_elems) - 1) * gap)
    avail_h = max_bottom - y_top - 12

    if total_fg_h > avail_h and layout_elems:
        gap = 8
        total_fg_h = sum(e["h"] for e in layout_elems) + max(0, (len(layout_elems) - 1) * gap)
        if total_fg_h > avail_h:
            excess = total_fg_h - avail_h
            for e in layout_elems:
                if excess <= 0:
                    break
                et = str(e.get("type", "")).lower()
                min_h = 38 if et == "button" else (110 if et == "arc" else (22 if et in ("text", "hero") else 14))
                can_cut = max(0, e["h"] - min_h)
                cut = min(can_cut, excess)
                if cut > 0:
                    e["h"] -= cut
                    if et == "arc":
                        e["w"] = min(e["w"], e["h"])
                        e["x"] = max(24, (SCREEN_W - e["w"]) // 2)
                    excess -= cut

    cur_y = y_top
    for e in layout_elems:
        e["y"] = int(cur_y)
        lx_t, rx_t = safe_x_bounds_for_y(e["y"], CORNER_R)
        lx_b, rx_b = safe_x_bounds_for_y(e["y"] + e["h"], CORNER_R)
        sl = max((card_elem["x"] + 8) if card_elem else 24, lx_t + 6, lx_b + 6)
        sr = min((card_elem["x"] + card_elem["w"] - 8) if card_elem else (SCREEN_W - 24), rx_t - 6, rx_b - 6)
        e["w"] = int(min(e["w"], max(40, sr - sl)))
        if str(e.get("type", "")).lower() == "arc":
            side = min(e["w"], e["h"])
            e["w"] = int(side)
            e["h"] = int(side)
            e["x"] = int(max(sl, min(sr - e["w"], (SCREEN_W - e["w"]) // 2)))
        else:
            e["x"] = int(max(sl, min(sr - e["w"], e["x"])))
        cur_y = e["y"] + e["h"] + gap

    # 将同心/嵌套子元素重对齐到父 arc 内部中心安全区
    for child in fg_elems:
        ring = nested_map.get(id(child))
        if ring is None:
            continue
        max_cw = max(24, ring["w"] - 28)
        max_ch = max(20, ring["h"] - 28)
        child["w"] = int(min(child["w"], max_cw))
        child["h"] = int(min(child["h"], max_ch))
        if str(child.get("type", "")).lower() == "orb":
            side = min(child["w"], child["h"])
            child["w"] = int(side)
            child["h"] = int(side)
        child["x"] = int(ring["x"] + (ring["w"] - child["w"]) // 2)
        child["y"] = int(ring["y"] + (ring["h"] - child["h"]) // 2)

    # 3. 补足交互事件响应（确保自动加入的进度条也在卡片安全边界内）
    if "no_visual_change" in issue_codes:
        state = fixed.setdefault("state", {})
        events = fixed.setdefault("events", {})
        if not events.get("on_tap"):
            events["on_tap"] = [
                {"op": "inc", "var": "pct", "by": 35},
                {"op": "vibrate", "ms": 80, "level": 1},
            ]
        mutated_vars = {
            str(op.get("var", "")).strip()
            for ev_list in events.values()
            if isinstance(ev_list, list)
            for op in ev_list
            if isinstance(op, dict) and op.get("var")
        }
        for mv in mutated_vars:
            if mv not in state:
                state[mv] = 25

        has_gauge_bound = any(
            str(e.get("type", "")).lower() in ("bar", "arc", "orb")
            and (e.get("val_var") in mutated_vars or e.get("glow_var") in mutated_vars)
            for e in fg_elems
        )
        bound_text = any(
            (e.get("text_var") in mutated_vars)
            or any(("{" + mv) in str(e.get("text", "")) for mv in mutated_vars)
            for e in fg_elems
        )

        if mutated_vars:
            mv = sorted(mutated_vars)[0]
            if not bound_text:
                target_txt = next(
                    (e for e in layout_elems if str(e.get("type", "")).lower() == "text" and str(e.get("tier", "")).lower() != "title"),
                    None,
                )
                if target_txt is None:
                    target_txt = next(
                        (e for e in layout_elems if str(e.get("type", "")).lower() in ("text", "hero")),
                        None,
                    )
                if target_txt is not None:
                    cur_t = str(target_txt.get("text", "进度"))
                    target_txt["text"] = ("%s ({%s}%%)" % (cur_t, mv)) if mv == "pct" else ("%s · {%s}" % (cur_t, mv))
                    if str(target_txt.get("tier", "")).lower() == "title":
                        target_txt["h"] = max(int(target_txt.get("h", 32)), 38)

            if not has_gauge_bound and cur_y + 20 <= max_bottom:
                lx_t, rx_t = safe_x_bounds_for_y(cur_y, CORNER_R)
                lx_b, rx_b = safe_x_bounds_for_y(cur_y + 18, CORNER_R)
                sl = max((card_elem["x"] + 16) if card_elem else 44, lx_t + 12, lx_b + 12)
                sr = min((card_elem["x"] + card_elem["w"] - 16) if card_elem else (SCREEN_W - 44), rx_t - 12, rx_b - 12)
                bw = max(80, min(302, sr - sl))
                bx = sl + max(0, (sr - sl - bw) // 2)
                new_bar = {
                    "id": "auto_prog_bar",
                    "type": "bar",
                    "x": int(bx),
                    "y": int(cur_y),
                    "w": int(bw),
                    "h": 18,
                    "val_var": mv,
                    "color": COL_CYAN,
                }
                elements.append(new_bar)
                fg_elems.append(new_bar)
                cur_y += 18 + gap

    # 4. 确保 card 底部完整包裹所有前景组件并保留 >=12px 内边距（且 card 自身不撞 R=112）
    if card_elem is not None and fg_elems:
        needed_bot = max(e["y"] + e["h"] for e in fg_elems) + 12
        max_card_bot = min(444, SCREEN_H - 52)
        if needed_bot > (card_elem["y"] + card_elem["h"]):
            card_elem["h"] = int(min(max_card_bot, needed_bot) - card_elem["y"])
        lx_t, rx_t = safe_x_bounds_for_y(card_elem["y"], CORNER_R)
        lx_b, rx_b = safe_x_bounds_for_y(card_elem["y"] + card_elem["h"], CORNER_R)
        csl = max(24, lx_t + 4, lx_b + 4)
        csr = min(SCREEN_W - 24, rx_t - 4, rx_b - 4)
        card_elem["x"] = int(max(csl, card_elem["x"]))
        card_elem["w"] = int(min(card_elem["w"], max(80, csr - card_elem["x"])))

    return fixed


def run_twin_sim_loop(prompt_text, out_dir=None, generator_fn=None, max_rounds=2, progress_cb=None):
    """
    执行完整“云端 1:1 孪生渲染 -> 真实包围盒+VLM视觉批判 -> 最多 2 轮自修”闭环。
    返回 dict(ok, skill_bundle, bundle_bytes, rounds, score, passed, issues, llm_mode, vlm_mode, llm_error, sheet_path, frame_paths, history)。
    """
    llm_error = ""
    if generator_fn is not None:
        candidate = generator_fn(prompt_text)
        used_remote_llm = False
    else:
        candidate, used_remote_llm, llm_error = _generate_initial_skill_with_diag(prompt_text)

    best_bundle = copy.deepcopy(candidate)
    best_score = -1
    best_render = None
    best_critique = None
    history = []

    for rnd in range(max_rounds + 1):
        if progress_cb:
            progress_cb("rendering", rnd)
        rdir = os.path.join(out_dir, "round_%d" % rnd) if out_dir else None
        r_res = render_skill_frames(candidate, out_dir=rdir)

        if progress_cb:
            progress_cb("critiquing", rnd)
        crit = critique_frames(r_res, prompt_text=prompt_text)

        history.append({
            "round": rnd,
            "score": crit["score"],
            "passed": crit["passed"],
            "issues": crit["issues"],
            "hints": crit["hints"],
            "vlm_mode": crit.get("vlm_mode", "heuristic_bbox"),
            "sheet_path": r_res["sheet_path"],
        })

        if crit["score"] >= best_score:
            best_score = crit["score"]
            best_bundle = copy.deepcopy(candidate)
            best_render = r_res
            best_critique = crit

        if crit["passed"] or rnd >= max_rounds:
            break

        repaired, rep_err = _call_external_llm_repair_with_diag(candidate, crit, prompt_text)
        if rep_err:
            llm_error = rep_err
        if repaired is not None:
            used_remote_llm = True
            if rnd >= max_rounds - 1:
                pre_r = render_skill_frames(repaired)
                pre_c = critique_frames(pre_r, prompt_text=prompt_text, skip_external_vlm=True)
                if not pre_c["passed"]:
                    repaired = apply_deterministic_repairs(repaired, pre_c, prompt_text=prompt_text)
            candidate = repaired
        else:
            candidate = apply_deterministic_repairs(candidate, crit, prompt_text=prompt_text)

    raw_bytes = json.dumps(best_bundle, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    if len(raw_bytes) > MAX_SKILL_BUNDLE_BYTES:
        # 极简裁剪保体积 < 12 KB
        best_bundle.pop("_meta", None)
        raw_bytes = json.dumps(best_bundle, ensure_ascii=False, separators=(",", ":")).encode("utf-8")

    return {
        "ok": True,
        "skill_bundle": best_bundle,
        "bundle_bytes": len(raw_bytes),
        "rounds": len(history),
        "score": best_critique["score"] if best_critique else 0,
        "passed": bool(best_critique and best_critique["passed"]),
        "issues": best_critique["issues"] if best_critique else [],
        "llm_mode": "remote_llm" if used_remote_llm else "local_fallback",
        "vlm_mode": best_critique.get("vlm_mode", "heuristic_bbox") if best_critique else "heuristic_bbox",
        "llm_error": llm_error,
        "vlm_error": best_critique.get("vlm_error", "") if best_critique else "",
        "sheet_path": best_render["sheet_path"] if best_render else "",
        "frame_paths": best_render["frame_paths"] if best_render else [],
        "history": history,
    }
