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
  3. 确定性像素+几何视觉验收器 + 真 VLM 标准接口（配置 VLM_API_KEY + VLM_API_URL 时启用）：
     - 自动检测越界/撞 R=112 圆角、字压字/元素重叠、低对比度、触发前后画面无变化；
     - 输出结构化视觉批注，驱动最多 2 轮自动迭代自修，并缓存历史最优合法版本。
"""

import base64
import copy
import io
import json
import math
import os
import urllib.error
import urllib.request

from PIL import Image, ImageChops, ImageDraw, ImageFont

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
    return text


def _resolve_elem_box(elem):
    """将绝对像素 (x,y,w,h) 或相对百分比 (rx,ry,rw,rh) 统一解析为 (x0, y0, x1, y1)。"""
    if all(k in elem for k in ("x", "y", "w", "h")):
        x0 = int(elem["x"])
        y0 = int(elem["y"])
        w = max(8, int(elem["w"]))
        h = max(8, int(elem["h"]))
        return x0, y0, x0 + w, y0 + h

    rx = float(elem.get("rx", 50))
    ry = float(elem.get("ry", 50))
    rw = max(4.0, float(elem.get("rw", 80)))
    rh = max(4.0, float(elem.get("rh", 14)))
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
    return lines[:4]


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
        eid = str(elem.get("id") or ("%s_%d" % (etype, idx)))
        x0, y0, x1, y1 = _resolve_elem_box(elem)
        w = max(1, x1 - x0)
        h = max(1, y1 - y0)

        if etype == "card":
            bg = _parse_hex_rgb(elem.get("bg", COL_CARD))
            border = _parse_hex_rgb(elem.get("border", COL_BORDER))
            rad = min(int(elem.get("radius", 18)), w // 2, h // 2)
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
            text_val = _interp_text(elem.get("text", ""), state)
            fg = _parse_hex_rgb(elem.get("color", COL_TEXT))
            tier = elem.get("tier", "body")
            # 纯数字短串且用 num_lg/num_md 时切换高清晰数字字体
            font = _get_font(tier)
            with_card = bool(elem.get("with_card", False))
            card_bg = _parse_hex_rgb(elem.get("bg", COL_CARD))
            if with_card:
                rad = min(14, w // 2, h // 2)
                draw.rounded_rectangle([x0, y0, x1, y1], radius=rad, fill=card_bg, outline=_parse_hex_rgb(COL_BORDER), width=1)
                fg_draw.rounded_rectangle([x0, y0, x1, y1], radius=rad, fill=card_bg)

            lines = _wrap_text_lines(draw, text_val, font, max(20, w - 12))
            line_hs = []
            max_lw = 0
            for ln in lines:
                bb = draw.textbbox((0, 0), ln or " ", font=font)
                lw = bb[2] - bb[0]
                lh = max(14, bb[3] - bb[1])
                line_hs.append(lh)
                max_lw = max(max_lw, lw)
            total_th = sum(line_hs) + max(0, (len(lines) - 1) * 4)
            cur_y = y0 + max(0, (h - total_th) // 2)
            for ln, lh in zip(lines, line_hs):
                bb = draw.textbbox((0, 0), ln, font=font)
                lw = bb[2] - bb[0]
                tx = x0 + max(0, (w - lw) // 2)
                draw.text((tx, cur_y), ln, fill=fg, font=font)
                fg_draw.text((tx, cur_y), ln, fill=fg, font=font)
                cur_y += lh + 4

            eff_x0 = x0 if with_card else max(x0, x0 + (w - max_lw) // 2 - 2)
            eff_x1 = x1 if with_card else min(x1, eff_x0 + max_lw + 4)
            eff_y0 = y0 if with_card else max(y0, y0 + (h - total_th) // 2 - 2)
            eff_y1 = y1 if with_card else min(y1, eff_y0 + total_th + 4)
            boxes.append({
                "id": eid,
                "type": etype,
                "x0": eff_x0, "y0": eff_y0, "x1": eff_x1, "y1": eff_y1,
                "is_backdrop": False,
                "fg_rgb": fg,
                "bg_rgb": card_bg if with_card else _parse_hex_rgb(COL_CARD),
            })

        elif etype == "arc":
            side = min(w, h)
            cx = (x0 + x1) // 2
            cy = (y0 + y1) // 2
            ax0, ay0, ax1, ay1 = cx - side // 2, cy - side // 2, cx + side // 2, cy + side // 2
            stroke = max(4, min(18, int(elem.get("stroke_px", 10))))
            val_var = elem.get("val_var")
            pct = float(state.get(val_var, elem.get("val", 50))) if val_var else float(elem.get("val", 50))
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
            pct = float(state.get(val_var, elem.get("val", 50))) if val_var else float(elem.get("val", 50))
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
            rad = min(int(elem.get("radius", 20)), w // 2, h // 2)
            draw.rounded_rectangle([x0, y0, x1, y1], radius=rad, fill=bg)
            fg_draw.rounded_rectangle([x0, y0, x1, y1], radius=rad, fill=bg)
            font = _get_font(elem.get("tier", "body"))
            bb = draw.textbbox((0, 0), label, font=font)
            tw, th = bb[2] - bb[0], bb[3] - bb[1]
            tx = x0 + max(0, (w - tw) // 2)
            ty = y0 + max(0, (h - th) // 2)
            draw.text((tx, ty), label, fill=fg, font=font)
            boxes.append({
                "id": eid,
                "type": etype,
                "x0": x0, "y0": y0, "x1": x1, "y1": y1,
                "is_backdrop": False,
                "fg_rgb": fg,
                "bg_rgb": bg,
            })

    # 物理 R=112 px 黑框遮光层：让遮罩外的一切区域变成纯黑（真机等效视野）
    black = Image.new("RGB", (SCREEN_W, SCREEN_H), (0, 0, 0))
    masked = Image.composite(base, black, _get_corner_mask_image())
    return masked, fg_only, boxes


def _build_3_states(skill):
    """生成 3 个核心生命周期状态：Frame 0 初始态、Frame 1 触发态、Frame 2 极值态。"""
    s0 = copy.deepcopy(skill.get("state") or {})
    s1 = copy.deepcopy(s0)

    # 尝试执行声明式事件动作 (on_tap / on_shake / on_key1 / on_tick)
    events = skill.get("events") or {}
    triggered = False
    for ev_key in ("on_tap", "on_shake", "on_key1", "on_tick"):
        ev_ops = events.get(ev_key)
        if not isinstance(ev_ops, list) or not ev_ops:
            continue
        for op in ev_ops:
            if not isinstance(op, dict):
                continue
            act = str(op.get("op", "")).lower()
            var = str(op.get("var", "")).strip()
            if not var:
                continue
            if act == "inc":
                s1[var] = int(s1.get(var, 0)) + int(op.get("by", 1))
                triggered = True
            elif act == "dec":
                s1[var] = int(s1.get(var, 0)) - int(op.get("by", 1))
                triggered = True
            elif act == "set":
                s1[var] = op.get("val", "")
                triggered = True
            elif act == "toggle":
                s1[var] = 0 if s1.get(var) else 1
                triggered = True
        if triggered:
            break

    # 若未显式声明事件，仅当技能本身是动态类型时不会无故造假，保留真实无变化供 VLM/检查器抓包！
    s2 = copy.deepcopy(s1)
    for k, v in list(s2.items()):
        lk = k.lower()
        if any(tok in lk for tok in ("pct", "progress", "val", "batt")):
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
        "frames": frames,
        "fg_layers": fg_layers,
        "boxes": all_boxes,
        "contact_sheet": sheet,
        "contact_sheet_bytes": sheet_bytes,
        "frame_paths": frame_paths,
        "sheet_path": sheet_path,
    }


def _call_external_vlm(sheet_bytes, prompt_text):
    api_key = os.environ.get("VLM_API_KEY", "").strip()
    api_url = os.environ.get("VLM_API_URL", "").strip()
    if not api_key or not api_url:
        return None
    model = os.environ.get("VLM_MODEL", "qwen-vl-plus").strip()
    b64 = base64.b64encode(sheet_bytes).decode("ascii")
    payload = {
        "model": model,
        "temperature": 0.1,
        "max_tokens": 400,
        "messages": [
            {
                "role": "system",
                "content": (
                    "你是 CyberPet (410x502, R=112 圆角 AMOLED) 视觉 UI 质检官。"
                    "请检查 3 帧拼图：1) 是否被黑色 R=112 四角遮罩裁切；2) 是否存在文字重叠/撞车；"
                    "3) 深底可读性与对比度；4) Frame 0 与 Frame 1 触发后是否有明显交互变化。"
                    '只输出 JSON：{"passed":bool,"score":0-100,"issues":["..."],"hints":["..."]}。'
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
            return json.loads(raw_txt[s : e + 1])
    except Exception:
        return None
    return None


def critique_frames(render_res, prompt_text=""):
    """确定性像素/几何自检 + 可选多模态 VLM 联合评审，返回 score / passed / issues / hints。"""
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
                    "将 [%s] 收缩到 [22..388, 48..454] 安全区内部" % eid,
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

        # 4. 前景元素 AABB 重叠（字压字 / 组件碰撞）
        for i in range(len(fg_boxes)):
            for j in range(i + 1, len(fg_boxes)):
                a, b = fg_boxes[i], fg_boxes[j]
                ix0 = max(a["x0"], b["x0"])
                iy0 = max(a["y0"], b["y0"])
                ix1 = min(a["x1"], b["x1"])
                iy1 = min(a["y1"], b["y1"])
                if (ix1 - ix0) > 4 and (iy1 - iy0) > 4:
                    pair_key = "%s+%s" % (a["id"], b["id"])
                    _add_issue(
                        "overlap",
                        pair_key,
                        25,
                        "Frame %d [%s] 与 [%s] 发生视觉重叠 (%d×%d px)" % (
                            f_idx, a["id"], b["id"], ix1 - ix0, iy1 - iy0
                        ),
                        "拉开 [%s] 与 [%s] 的垂直间距，保持至少 10px 留白" % (a["id"], b["id"]),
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
    vlm_ext = _call_external_vlm(render_res["contact_sheet_bytes"], prompt_text)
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
    return {
        "passed": passed,
        "score": score,
        "diff_ratio_f0_f1": round(diff_ratio, 4),
        "issues": issues,
        "hints": hints,
        "vlm_used": bool(vlm_ext is not None),
    }


def generate_initial_skill(prompt_text):
    """内置默认 DSL 2.0 生成器（未配外网 LLM 时也可直接生成结构化微技能）；若配 LLM_API_KEY 则调真 LLM。"""
    api_key = os.environ.get("LLM_API_KEY", "").strip()
    api_url = os.environ.get("LLM_API_URL", "").strip()
    if api_key and api_url:
        model = os.environ.get("LLM_MODEL", "deepseek-chat").strip()
        sys_prompt = (
            "为 CyberPet (410x502, R=112 圆角 AMOLED) 生成 DSL 2.0 微技能 JSON（仅输出 JSON）。"
            "字段: format='cpet-dsl', version=2, name, state, events{on_tap:[...]}, "
            "elements[{id,type(card|hero|text|arc|bar|orb|button),x,y,w,h,text,tier,color,bg,fg,val_var,glow_var,label}]。"
            "必须避开 R=112 四角，中心安全卡片 x=24..386, y=56..406。"
        )
        req = urllib.request.Request(
            api_url,
            data=json.dumps({
                "model": model,
                "temperature": 0.2,
                "max_tokens": 900,
                "messages": [
                    {"role": "system", "content": sys_prompt},
                    {"role": "user", "content": prompt_text},
                ],
            }, ensure_ascii=False).encode("utf-8"),
            headers={"Content-Type": "application/json", "Authorization": "Bearer " + api_key},
            method="POST",
        )
        try:
            with urllib.request.urlopen(req, timeout=15) as resp:
                data = json.loads(resp.read().decode("utf-8"))
            raw_txt = data["choices"][0]["message"]["content"]
            s, e = raw_txt.find("{"), raw_txt.rfind("}")
            if s != -1 and e > s:
                obj = json.loads(raw_txt[s : e + 1])
                if isinstance(obj, dict) and isinstance(obj.get("elements"), list):
                    return obj
        except Exception:
            pass

    p = str(prompt_text or "微技能").strip()
    is_timer = any(k in p for k in ("番茄", "倒计时", "计时", "闹钟", "timer"))
    is_env = any(k in p for k in ("温", "湿", "气压", "环境", "仪表"))
    title = (p[:12] + "…") if len(p) > 12 else (p or "AI 微技能")

    if is_timer:
        return {
            "format": "cpet-dsl",
            "version": 2,
            "name": "ai_focus_timer",
            "state": {"min": 25, "sec": 0, "pct": 30, "active": 0, "status": "点击开始专注"},
            "events": {
                "on_tap": [
                    {"op": "toggle", "var": "active"},
                    {"op": "inc", "var": "pct", "by": 35},
                    {"op": "set", "var": "status", "val": "专注计时中…"},
                ]
            },
            "elements": [
                {"id": "bg_card", "type": "card", "x": 24, "y": 54, "w": 362, "h": 346, "bg": COL_CARD, "border": COL_BORDER},
                {"id": "title_lbl", "type": "hero", "x": 58, "y": 64, "w": 294, "h": 36, "text": title, "tier": "title", "color": COL_CYAN},
                {"id": "ring_pct", "type": "arc", "x": 125, "y": 110, "w": 160, "h": 160, "val_var": "pct", "color": COL_CYAN, "stroke_px": 10},
                {"id": "time_lbl", "type": "hero", "x": 110, "y": 158, "w": 190, "h": 58, "text": "{min:02}:{sec:02}", "tier": "num_lg", "color": COL_TEXT},
                {"id": "sub_lbl", "type": "text", "x": 44, "y": 286, "w": 322, "h": 34, "text": "{status}", "tier": "body", "color": COL_SECOND},
                {"id": "btn_go", "type": "button", "x": 85, "y": 334, "w": 240, "h": 48, "label": "开始 / 暂停", "bg": COL_CYAN, "fg": "#052028"},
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
                ]
            },
            "elements": [
                {"id": "bg_card", "type": "card", "x": 24, "y": 54, "w": 362, "h": 346, "bg": COL_CARD, "border": COL_BORDER},
                {"id": "title_lbl", "type": "hero", "x": 58, "y": 64, "w": 294, "h": 36, "text": title, "tier": "title", "color": COL_MINT},
                {"id": "orb_live", "type": "orb", "x": 173, "y": 112, "w": 64, "h": 64, "glow_var": "active", "color": COL_MINT},
                {"id": "val_lbl", "type": "hero", "x": 52, "y": 188, "w": 306, "h": 54, "text": "{temp}°C · 湿度 {hum}%", "tier": "num_md", "color": COL_TEXT},
                {"id": "hum_bar", "type": "bar", "x": 54, "y": 266, "w": 302, "h": 18, "val_var": "pct", "color": COL_MINT},
                {"id": "btn_refresh", "type": "button", "x": 90, "y": 324, "w": 230, "h": 48, "label": "刷新采样", "bg": COL_MINT, "fg": "#052018"},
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
                {"op": "set", "var": "note", "val": "已记录一次互动!"},
            ]
        },
        "elements": [
            {"id": "bg_card", "type": "card", "x": 24, "y": 54, "w": 362, "h": 346, "bg": COL_CARD, "border": COL_BORDER},
            {"id": "title_lbl", "type": "hero", "x": 58, "y": 66, "w": 294, "h": 36, "text": title, "tier": "title", "color": COL_CYAN},
            {"id": "count_lbl", "type": "hero", "x": 95, "y": 120, "w": 220, "h": 64, "text": "{count}", "tier": "num_lg", "color": COL_TEXT},
            {"id": "prog_bar", "type": "bar", "x": 54, "y": 204, "w": 302, "h": 18, "val_var": "pct", "color": COL_CYAN},
            {"id": "note_lbl", "type": "text", "x": 44, "y": 246, "w": 322, "h": 42, "text": "{note}", "tier": "body", "color": COL_SECOND},
            {"id": "btn_act", "type": "button", "x": 85, "y": 324, "w": 240, "h": 48, "label": "点我触发 +1", "bg": COL_CYAN, "fg": "#062129"},
        ],
    }


def apply_deterministic_repairs(skill, critique):
    """根据视觉批注确定性修正圆角越界、元素重叠、低对比度和无事件响应问题。"""
    fixed = copy.deepcopy(skill)
    elements = fixed.get("elements") or []
    issue_codes = {it["code"] for it in critique.get("issues", [])}

    # 1. 先确保所有元素转换为明确像素坐标并修复对比度与圆角越界
    for elem in elements:
        if not isinstance(elem, dict):
            continue
        x0, y0, x1, y1 = _resolve_elem_box(elem)
        w = min(SCREEN_W - 44, max(24, x1 - x0))
        h = min(SCREEN_H - 96, max(16, y1 - y0))
        y0 = max(52, min(SCREEN_H - 52 - h, y0))
        # 按元素上下边界查 R=112 安全宽度并居中回缩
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
        if etype in ("hero", "text") and "low_contrast" in issue_codes:
            fg = _parse_hex_rgb(elem.get("color", COL_TEXT))
            if _contrast_ratio(fg, _parse_hex_rgb(COL_CARD)) < 3.5:
                elem["color"] = COL_TEXT
        elif etype == "button" and "low_contrast" in issue_codes:
            elem["bg"] = COL_CYAN
            elem["fg"] = "#052028"

    # 2. 纵向消解前景元素重叠（按 y 从上往下顺序顺排，保证 >= 12 px 间隙）
    fg_elems = [e for e in elements if isinstance(e, dict) and str(e.get("type", "")).lower() != "card"]
    fg_elems.sort(key=lambda e: (e["y"], e["x"]))
    cur_y = 60
    for e in fg_elems:
        if e["y"] < cur_y:
            e["y"] = cur_y
        # 若底部压线则整体微缩高度以留白
        if e["y"] + e["h"] > 442:
            e["y"] = max(52, 442 - e["h"])
        lx_t, rx_t = safe_x_bounds_for_y(e["y"], CORNER_R)
        lx_b, rx_b = safe_x_bounds_for_y(e["y"] + e["h"], CORNER_R)
        sl = max(24, lx_t + 6, lx_b + 6)
        sr = min(SCREEN_W - 24, rx_t - 6, rx_b - 6)
        e["w"] = min(e["w"], max(40, sr - sl))
        e["x"] = max(sl, min(sr - e["w"], e["x"]))
        cur_y = e["y"] + e["h"] + 12

    # 3. 补足交互事件响应（若 Frame 0/1 无视觉差异，确保至少有一个前景组件绑定了实际会被 events 修改的变量，并具足够视觉像素跨度）
    if "no_visual_change" in issue_codes:
        state = fixed.setdefault("state", {})
        events = fixed.setdefault("events", {})
        if not events.get("on_tap"):
            events["on_tap"] = [{"op": "inc", "var": "pct", "by": 35}]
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
            any(("{" + mv) in str(e.get("text", "")) for mv in mutated_vars)
            for e in fg_elems
        )

        if mutated_vars:
            mv = sorted(mutated_vars)[0]
            if not bound_text:
                target_txt = next(
                    (e for e in fg_elems if str(e.get("type", "")).lower() in ("text", "hero")),
                    None,
                )
                if target_txt is not None:
                    cur_t = str(target_txt.get("text", "进度"))
                    target_txt["text"] = ("%s ({%s}%%)" % (cur_t, mv)) if mv == "pct" else ("%s · {%s}" % (cur_t, mv))

            # 若仅文字插值像素变化不足或尚无进度/指示组件，追加一条安全区内的 bar 让交互状态一眼可见
            if not has_gauge_bound and cur_y + 20 <= 436:
                lx_t, rx_t = safe_x_bounds_for_y(cur_y, CORNER_R)
                lx_b, rx_b = safe_x_bounds_for_y(cur_y + 18, CORNER_R)
                sl = max(44, lx_t + 12, lx_b + 12)
                sr = min(SCREEN_W - 44, rx_t - 12, rx_b - 12)
                bw = max(80, min(302, sr - sl))
                bx = sl + max(0, (sr - sl - bw) // 2)
                elements.append({
                    "id": "auto_prog_bar",
                    "type": "bar",
                    "x": int(bx),
                    "y": int(cur_y),
                    "w": int(bw),
                    "h": 18,
                    "val_var": mv,
                    "color": COL_CYAN,
                })

    return fixed


def run_twin_sim_loop(prompt_text, out_dir=None, generator_fn=None, max_rounds=2, progress_cb=None):
    """
    执行完整“云端 1:1 孪生渲染 -> 视觉批判 -> 最多 2 轮自修”闭环。
    返回 dict(ok, skill_bundle, bundle_bytes, round_count, score, passed, issues, sheet_path, frame_paths, history)。
    """
    gen_fn = generator_fn or generate_initial_skill
    candidate = gen_fn(prompt_text)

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
            "sheet_path": r_res["sheet_path"],
        })

        if crit["score"] >= best_score:
            best_score = crit["score"]
            best_bundle = copy.deepcopy(candidate)
            best_render = r_res
            best_critique = crit

        if crit["passed"] or rnd >= max_rounds:
            break

        candidate = apply_deterministic_repairs(candidate, crit)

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
        "sheet_path": best_render["sheet_path"] if best_render else "",
        "frame_paths": best_render["frame_paths"] if best_render else [],
        "history": history,
    }
