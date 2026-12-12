#!/usr/bin/env python3
"""
Extract Ascent Dynamics geometric logo (excluding bottom Chinese text):
  1. Keep the ENTIRE upper logo (Main 'A' + lower-right triangle + shooting arrow & trail) unified.
  2. Join contours into a single continuous closed path, resample N=360, compute 72-term Fourier series.
  3. Extract simplified fill polygons in unified [-1, 1] space for bottom-up starry deep-blue fill.
  4. Export:
       - 02_firmware/S3/main/ui_lvgl/cpet_boot_logo_fourier.h
       - .../ui_preview/boot_anim/01_logo_fourier_72_check.png
"""

from __future__ import annotations

import argparse
import os
from collections import deque
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont


DEFAULT_INPUT = os.environ.get(
    "CPET_LOGO_INPUT",
    str(Path(__file__).resolve().parents[1] / "assets" / "boot_logo.png"),
)
DEFAULT_HEADER = (
    Path(__file__).resolve().parents[1]
    / "main"
    / "ui_lvgl"
    / "cpet_boot_logo_fourier.h"
)
DEFAULT_CHECK_IMG = os.environ.get(
    "CPET_LOGO_CHECK_IMG",
    str(Path(__file__).resolve().parents[3] / "build_host" / "boot_anim" / "01_logo_fourier_72_check.png"),
)


def load_logo_without_text(img_path: str) -> tuple[np.ndarray, np.ndarray]:
    """Load PNG and strip bottom Chinese text band via empty Y-gap detection."""
    img = Image.open(img_path).convert("RGBA")
    arr = np.array(img)
    alpha = arr[:, :, 3].astype(np.float32) / 255.0
    if alpha.min() > 0.9:
        lum = arr[:, :, :3].mean(axis=2)
        fg_score = np.clip((235.0 - lum) / 180.0, 0.0, 1.0)
    else:
        fg_score = alpha

    binary = fg_score > 0.40
    row_counts = binary.sum(axis=1)
    segs: list[tuple[int, int]] = []
    in_seg = False
    start = 0
    for y, cnt in enumerate(row_counts):
        if cnt > 2 and not in_seg:
            start = y
            in_seg = True
        elif cnt <= 2 and in_seg:
            segs.append((start, y - 1))
            in_seg = False
    if in_seg:
        segs.append((start, len(row_counts) - 1))

    if not segs:
        raise RuntimeError("No foreground pixels detected in logo image.")

    logo_seg = max(segs, key=lambda se: binary[se[0] : se[1] + 1].sum())
    cut_y = logo_seg[1] + 2

    clean_score = fg_score.copy()
    clean_score[cut_y:, :] = 0.0
    clean_bin = clean_score > 0.40
    return clean_score, clean_bin


def connected_components_8(mask: np.ndarray, min_pixels: int = 32) -> list[np.ndarray]:
    h, w = mask.shape
    vis = np.zeros_like(mask, dtype=bool)
    comps: list[tuple[int, np.ndarray]] = []
    for y in range(h):
        for x in range(w):
            if mask[y, x] and not vis[y, x]:
                q = deque([(y, x)])
                vis[y, x] = True
                pts = []
                while q:
                    cy, cx = q.popleft()
                    pts.append((cy, cx))
                    for dy in (-1, 0, 1):
                        for dx in (-1, 0, 1):
                            ny, nx = cy + dy, cx + dx
                            if 0 <= ny < h and 0 <= nx < w and mask[ny, nx] and not vis[ny, nx]:
                                vis[ny, nx] = True
                                q.append((ny, nx))
                if len(pts) >= min_pixels:
                    cmask = np.zeros_like(mask, dtype=bool)
                    py, px = zip(*pts)
                    cmask[py, px] = True
                    comps.append((len(pts), cmask))
    comps.sort(key=lambda t: t[0], reverse=True)
    return [c[1] for c in comps]


def marching_squares_outer_loop(score_field: np.ndarray, level: float = 0.45) -> np.ndarray:
    f = np.pad(score_field, 1, mode="constant", constant_values=0.0)
    CASE_EDGES = {
        1: [(3, 0)], 2: [(0, 1)], 3: [(3, 1)], 4: [(1, 2)],
        5: [(3, 0), (1, 2)], 6: [(0, 2)], 7: [(3, 2)], 8: [(2, 3)],
        9: [(2, 0)], 10: [(0, 1), (2, 3)], 11: [(2, 1)], 12: [(1, 3)],
        13: [(1, 0)], 14: [(0, 3)],
    }

    def edge_key(cx: int, cy: int, e: int) -> tuple[int, int, int]:
        if e == 0:
            return (0, cx, cy)
        if e == 2:
            return (0, cx, cy + 1)
        if e == 3:
            return (1, cx, cy)
        return (1, cx + 1, cy)

    def edge_point(cx: int, cy: int, e: int) -> tuple[float, float]:
        if e == 0:
            v0, v1 = f[cy, cx], f[cy, cx + 1]
            t = (level - v0) / (v1 - v0 + 1e-12)
            return (cx + float(np.clip(t, 0.0, 1.0)) - 1.0, cy - 1.0)
        if e == 1:
            v0, v1 = f[cy, cx + 1], f[cy + 1, cx + 1]
            t = (level - v0) / (v1 - v0 + 1e-12)
            return (cx, cy + float(np.clip(t, 0.0, 1.0)) - 1.0)
        if e == 2:
            v0, v1 = f[cy + 1, cx], f[cy + 1, cx + 1]
            t = (level - v0) / (v1 - v0 + 1e-12)
            return (cx + float(np.clip(t, 0.0, 1.0)) - 1.0, cy)
        v0, v1 = f[cy, cx], f[cy + 1, cx]
        t = (level - v0) / (v1 - v0 + 1e-12)
        return (cx - 1.0, cy + float(np.clip(t, 0.0, 1.0)) - 1.0)

    adj: dict[tuple[int, int, int], list[tuple[int, int, int]]] = {}
    pts_map: dict[tuple[int, int, int], tuple[float, float]] = {}

    b0 = f[:-1, :-1] >= level
    b1 = f[:-1, 1:] >= level
    b2 = f[1:, 1:] >= level
    b3 = f[1:, :-1] >= level
    cases = b0.astype(np.uint8) | (b1.astype(np.uint8) << 1) | (b2.astype(np.uint8) << 2) | (b3.astype(np.uint8) << 3)
    ys, xs = np.where((cases > 0) & (cases < 15))

    for cy, cx in zip(ys.tolist(), xs.tolist()):
        c = int(cases[cy, cx])
        for e0, e1 in CASE_EDGES[c]:
            k0, k1 = edge_key(cx, cy, e0), edge_key(cx, cy, e1)
            if k0 not in pts_map:
                pts_map[k0] = edge_point(cx, cy, e0)
            if k1 not in pts_map:
                pts_map[k1] = edge_point(cx, cy, e1)
            adj.setdefault(k0, []).append(k1)
            adj.setdefault(k1, []).append(k0)

    visited: set[tuple[int, int, int]] = set()
    loops: list[np.ndarray] = []
    for start_k in adj:
        if start_k in visited:
            continue
        loop_pts = []
        curr = start_k
        prev = None
        while curr is not None and curr not in visited:
            visited.add(curr)
            loop_pts.append(pts_map[curr])
            nxt = None
            for nb in adj[curr]:
                if nb != prev and nb not in visited:
                    nxt = nb
                    break
            prev = curr
            curr = nxt
        if len(loop_pts) >= 12:
            loops.append(np.array(loop_pts, dtype=np.float64))

    if not loops:
        raise RuntimeError("Marching squares produced no valid loops.")

    def perim(arr: np.ndarray) -> float:
        d = np.diff(np.vstack([arr, arr[0:1]]), axis=0)
        return float(np.sqrt((d ** 2).sum(axis=1)).sum())

    return max(loops, key=perim)


def extract_loops_for_mask(clean_score: np.ndarray, part_mask: np.ndarray, other_mask: np.ndarray) -> list[np.ndarray]:
    comps = connected_components_8(part_mask)
    loops = []
    for cmask in comps:
        ys, xs = np.where(cmask)
        y0, y1 = max(0, ys.min() - 3), min(clean_score.shape[0], ys.max() + 4)
        x0, x1 = max(0, xs.min() - 3), min(clean_score.shape[1], xs.max() + 4)
        local_field = np.zeros_like(clean_score)
        # Use binary mask smoothed slightly where split cuts happen, or clean_score where unsplit
        local_field[y0:y1, x0:x1] = np.where(
            cmask[y0:y1, x0:x1], np.maximum(clean_score[y0:y1, x0:x1], 0.85), 0.0
        )
        local_field[other_mask] = 0.0
        loops.append(marching_squares_outer_loop(local_field, level=0.45))
    return loops


def join_contours_nearest(loops: list[np.ndarray]) -> np.ndarray:
    if len(loops) == 1:
        return loops[0]
    path = loops[0].copy()
    remaining = [lp.copy() for lp in loops[1:]]
    while remaining:
        best_dist = 1e18
        best_idx = 0
        best_i = 0
        best_j = 0
        for r_idx, lp in enumerate(remaining):
            diff = path[:, None, :] - lp[None, :, :]
            d2 = (diff ** 2).sum(axis=2)
            flat = int(np.argmin(d2))
            i, j = divmod(flat, lp.shape[0])
            if d2[i, j] < best_dist:
                best_dist = float(d2[i, j])
                best_idx = r_idx
                best_i = i
                best_j = j
        sub = remaining.pop(best_idx)
        sub_rot = np.vstack([sub[best_j:], sub[:best_j], sub[best_j : best_j + 1]])
        path = np.vstack([path[: best_i + 1], sub_rot, path[best_i:]])
    return path


def resample_closed_arc_length(poly: np.ndarray, n_pts: int) -> np.ndarray:
    closed = np.vstack([poly, poly[0:1]])
    diffs = np.diff(closed, axis=0)
    seg_len = np.sqrt((diffs ** 2).sum(axis=1))
    cum = np.concatenate([[0.0], np.cumsum(seg_len)])
    total = cum[-1]
    targets = np.linspace(0.0, total, n_pts, endpoint=False)
    xs = np.interp(targets, cum, closed[:, 0])
    ys = np.interp(targets, cum, closed[:, 1])
    return np.column_stack([xs, ys])


def rdp_closed(pts: np.ndarray, eps: float) -> np.ndarray:
    """Douglas-Peucker simplification on a closed loop."""
    # Find two farthest points to split closed loop into two open polylines
    n = len(pts)
    if n <= 8:
        return pts
    i0 = 0
    d2 = ((pts - pts[0]) ** 2).sum(axis=1)
    i1 = int(np.argmax(d2))

    def rdp_open(arr: np.ndarray) -> np.ndarray:
        if len(arr) <= 2:
            return arr
        p0, p1 = arr[0], arr[-1]
        v = p1 - p0
        vlen = float(np.hypot(v[0], v[1]))
        if vlen < 1e-9:
            dists = np.hypot(arr[:, 0] - p0[0], arr[:, 1] - p0[1])
        else:
            dists = np.abs(v[0] * (p0[1] - arr[:, 1]) - (p0[0] - arr[:, 0]) * v[1]) / vlen
        idx = int(np.argmax(dists))
        if dists[idx] > eps:
            left = rdp_open(arr[: idx + 1])
            right = rdp_open(arr[idx:])
            return np.vstack([left[:-1], right])
        return np.vstack([p0, p1])

    s1 = rdp_open(pts[i0 : i1 + 1])
    s2 = rdp_open(np.vstack([pts[i1:], pts[:1]]))
    return np.vstack([s1[:-1], s2[:-1]])


def compute_fourier_terms(norm_pts: np.ndarray, top_k: int = 72):
    z = norm_pts[:, 0] + 1j * norm_pts[:, 1]
    n = len(z)
    c = np.fft.fft(z) / n
    freqs = np.round(np.fft.fftfreq(n, d=1.0 / n)).astype(int)
    terms = [(int(kf), float(np.abs(coeff)), float(np.angle(coeff))) for kf, coeff in zip(freqs, c)]
    terms.sort(key=lambda t: t[1], reverse=True)
    return terms[:top_k]


def reconstruct_from_terms(terms, n_samples: int = 512) -> np.ndarray:
    theta = np.linspace(0.0, 2.0 * np.pi, n_samples, endpoint=False)
    x = np.zeros_like(theta)
    y = np.zeros_like(theta)
    for freq, amp, phase in terms:
        ang = freq * theta + phase
        x += amp * np.cos(ang)
        y += amp * np.sin(ang)
    return np.column_stack([x, y])


def write_c_header(
    header_path: Path,
    terms,
    n_source_pts: int,
    fill_polys_norm: list[np.ndarray],
) -> None:
    header_path.parent.mkdir(parents=True, exist_ok=True)
    total_fill_verts = sum(len(p) for p in fill_polys_norm)
    max_fill_verts = max((len(p) for p in fill_polys_norm), default=1)
    lines = [
        "/**",
        " * @file cpet_boot_logo_fourier.h",
        " * @brief Ascent Dynamics unified geometric logo (text-stripped, NO Body/Arrow split):",
        f" *        - Complete Logo (Main 'A' + lower-right triangle + Arrow/Trail): {len(terms)}-term Fourier series (N={n_source_pts})",
        f" *        - Unified Fill Polygons: {len(fill_polys_norm)} parts ({total_fill_verts} vertices total)",
        " *",
        " * Auto-generated by 02_firmware/S3/tools/extract_logo_fourier.py.",
        " * Unified coordinates normalized to [-1.0, 1.0] (x right, y down).",
        f" * Flash footprint: {len(terms)}*12 + {total_fill_verts}*8 = {len(terms)*12 + total_fill_verts*8} B.",
        " */",
        "#ifndef CPET_BOOT_LOGO_FOURIER_H",
        "#define CPET_BOOT_LOGO_FOURIER_H",
        "",
        "#include <stdint.h>",
        "",
        "#ifdef __cplusplus",
        'extern "C" {',
        "#endif",
        "",
        f"#define CPET_LOGO_FOURIER_TERMS   {len(terms)}u",
        f"#define CPET_LOGO_SOURCE_POINTS   {n_source_pts}u",
        f"#define CPET_LOGO_FILL_PARTS      {len(fill_polys_norm)}u",
        f"#define CPET_LOGO_FILL_MAX_VERTS  {max_fill_verts}u",
        "",
        "typedef struct {",
        "    int16_t freq;",
        "    float   amp;",
        "    float   phase;",
        "} cpet_fourier_term_t;",
        "",
        "typedef struct {",
        "    float x;",
        "    float y;",
        "} cpet_logo_pt_t;",
        "",
        "static const cpet_fourier_term_t g_cpet_logo_fourier[CPET_LOGO_FOURIER_TERMS] = {",
    ]
    for freq, amp, phase in terms:
        lines.append(f"    {{ {freq:4d}, {amp:.7f}f, {phase:+.7f}f }},")
    lines.append("};")
    lines.append("")

    for idx, poly in enumerate(fill_polys_norm):
        lines.append(f"#define CPET_LOGO_FILL_P{idx}_VERTS {len(poly)}u")
        lines.append(f"static const cpet_logo_pt_t g_cpet_logo_fill_p{idx}[CPET_LOGO_FILL_P{idx}_VERTS] = {{")
        for px, py in poly:
            lines.append(f"    {{ {px:+.6f}f, {py:+.6f}f }},")
        lines.append("};")
        lines.append("")

    lines.append("static const cpet_logo_pt_t *const g_cpet_logo_fill_polys[CPET_LOGO_FILL_PARTS] = {")
    for idx in range(len(fill_polys_norm)):
        lines.append(f"    g_cpet_logo_fill_p{idx},")
    lines.append("};")
    lines.append("")
    lines.append("static const uint16_t g_cpet_logo_fill_counts[CPET_LOGO_FILL_PARTS] = {")
    for idx in range(len(fill_polys_norm)):
        lines.append(f"    CPET_LOGO_FILL_P{idx}_VERTS,")
    lines.append("};")

    lines.extend(
        [
            "",
            "#ifdef __cplusplus",
            "}",
            "#endif",
            "",
            "#endif /* CPET_BOOT_LOGO_FOURIER_H */",
            "",
        ]
    )
    header_path.write_text("\n".join(lines), encoding="utf-8")


def save_check_image(
    check_path: Path,
    full_mask: np.ndarray,
    full_norm: np.ndarray,
    recon_72: np.ndarray,
    fill_polys_norm: list[np.ndarray],
    rmse: float,
    bx: float,
    by: float,
    half_ext: float,
) -> None:
    check_path.parent.mkdir(parents=True, exist_ok=True)
    W, H = 1260, 460
    canvas = Image.new("RGB", (W, H), (8, 11, 18))
    draw = ImageDraw.Draw(canvas)
    try:
        font_t = ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", 18)
        font_s = ImageFont.truetype("C:/Windows/Fonts/consola.ttf", 12)
    except Exception:
        font_t = font_s = ImageFont.load_default()

    cards = [
        (16,  "1. Text Stripped (Unified Logo)"),
        (430, "2. Unified 72-Term Fourier (K=72)"),
        (844, "3. Starry Deep-Blue Fill + Glow"),
    ]
    for x0, title in cards:
        draw.rectangle([x0, 16, x0 + 400, 444], fill=(12, 17, 28), outline=(36, 52, 77), width=2)
        draw.text((x0 + 16, 26), title, fill=(248, 250, 252), font=font_t)

    sc = 148.0
    cy = 242.0

    # Panel 1: Unified full logo mask (no split)
    cx1 = 216.0
    ys, xs = np.where(full_mask)
    xmin, xmax, ymin, ymax = xs.min(), xs.max(), ys.min(), ys.max()
    sub_m = full_mask[ymin : ymax + 1, xmin : xmax + 1]
    mh, mw = sub_m.shape
    scale_m = (2.0 * sc) / (2.0 * half_ext)
    nw, nh = max(1, int(round(mw * scale_m))), max(1, int(round(mh * scale_m)))
    ox = int(round(cx1 + (xmin - bx) / half_ext * sc))
    oy = int(round(cy + (ymin - by) / half_ext * sc))
    m_img = Image.fromarray(sub_m.astype(np.uint8) * 255).resize((nw, nh), Image.NEAREST)
    canvas.paste(Image.new("RGB", (nw, nh), (22, 68, 128)), (ox, oy), m_img)
    draw.text((32, 418), f"Unified Mask: {len(fill_polys_norm)} parts (No Split)", fill=(148, 163, 184), font=font_s)

    # Panel 2: Target Unified Path vs 72-Term Fourier
    cx2 = 630.0
    tpts = [(cx2 + x * sc, cy + y * sc) for x, y in full_norm]
    tpts.append(tpts[0])
    draw.line(tpts, fill=(51, 65, 85), width=2)
    rpts = [(cx2 + x * sc, cy + y * sc) for x, y in recon_72]
    rpts.append(rpts[0])
    draw.line(rpts, fill=(56, 189, 248), width=3)
    draw.text((446, 418), f"K=72 | N=360 | RMSE={rmse:.4f} | 1-Stroke!", fill=(52, 211, 153), font=font_s)

    # Panel 3: Unified Starry Deep-Blue Gradient Fill + Micro-stars + Ice-Cyan Outline
    cx3 = 1044.0
    poly_mask = Image.new("L", (W, H), 0)
    pm_draw = ImageDraw.Draw(poly_mask)
    for poly in fill_polys_norm:
        pts3 = [(cx3 + x * sc, cy + y * sc) for x, y in poly]
        pm_draw.polygon(pts3, fill=255)

    grad_img = Image.new("RGB", (W, H), (8, 11, 18))
    g_arr = np.zeros((H, W, 3), dtype=np.uint8)
    y_top_px = int(cy - sc)
    y_bot_px = int(cy + sc)
    for py_i in range(max(0, y_top_px), min(H, y_bot_px + 1)):
        t = np.clip((y_bot_px - py_i) / max(1.0, float(y_bot_px - y_top_px)), 0.0, 1.0)
        g_arr[py_i, :, 0] = int(round(6 + 16 * t))
        g_arr[py_i, :, 1] = int(round(20 + 52 * t))
        g_arr[py_i, :, 2] = int(round(48 + 92 * t))
    grad_img = Image.fromarray(g_arr)
    canvas.paste(grad_img, (0, 0), poly_mask)

    rng = np.random.default_rng(42)
    pm_arr = np.array(poly_mask)
    for _ in range(40):
        sx = int(rng.integers(int(cx3 - sc), int(cx3 + sc)))
        sy = int(rng.integers(int(cy - sc), int(cy + sc)))
        if 0 <= sx < W and 0 <= sy < H and pm_arr[sy, sx] > 128:
            draw.rectangle([sx, sy, sx + 1, sy + 1], fill=(186, 230, 253))

    for poly in fill_polys_norm:
        pts3 = [(cx3 + x * sc, cy + y * sc) for x, y in poly]
        draw.line(pts3 + [pts3[0]], fill=(56, 189, 248), width=3)
        draw.line(pts3 + [pts3[0]], fill=(186, 230, 253), width=1)
    verts_str = "+".join(str(len(p)) for p in fill_polys_norm)
    draw.text((860, 418), f"Fill polys: {verts_str} verts | Unified [-1,1]", fill=(56, 189, 248), font=font_s)

    canvas.save(check_path)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", default=DEFAULT_INPUT)
    parser.add_argument("--header", default=str(DEFAULT_HEADER))
    parser.add_argument("--check-img", default=DEFAULT_CHECK_IMG)
    parser.add_argument("--points", type=int, default=360)
    parser.add_argument("--terms", type=int, default=72)
    args = parser.parse_args()

    clean_score, clean_bin = load_logo_without_text(args.input)

    # Unified normalization box across entire upper logo (no Body/Arrow split)
    ys, xs = np.where(clean_bin)
    xmin, xmax = float(xs.min()), float(xs.max())
    ymin, ymax = float(ys.min()), float(ys.max())
    bx = 0.5 * (xmin + xmax)
    by = 0.5 * (ymin + ymax)
    half_ext = 0.5 * max(xmax - xmin, ymax - ymin)

    def normalize(arr: np.ndarray) -> np.ndarray:
        return np.column_stack([(arr[:, 0] - bx) / half_ext, (arr[:, 1] - by) / half_ext])

    empty_mask = np.zeros_like(clean_bin, dtype=bool)
    full_loops_px = extract_loops_for_mask(clean_score, clean_bin, empty_mask)
    print(f"Unified logo loops: {len(full_loops_px)}")

    joined_px = join_contours_nearest(full_loops_px)
    resampled_px = resample_closed_arc_length(joined_px, n_pts=args.points)
    full_norm = normalize(resampled_px)

    top_terms = compute_fourier_terms(full_norm, top_k=args.terms)
    recon_src = reconstruct_from_terms(top_terms, n_samples=args.points)
    rmse = float(np.sqrt(np.mean((recon_src[:, 0] - full_norm[:, 0]) ** 2 + (recon_src[:, 1] - full_norm[:, 1]) ** 2)))
    recon_hi = reconstruct_from_terms(top_terms, n_samples=512)

    fill_polys_norm = [rdp_closed(normalize(lp), eps=0.006) for lp in full_loops_px]

    print(f"72-term Unified Logo Fourier RMSE: {rmse:.5f}")
    print(f"Unified fill polys verts: {[len(p) for p in fill_polys_norm]}")

    write_c_header(Path(args.header), top_terms, args.points, fill_polys_norm)
    save_check_image(
        Path(args.check_img),
        clean_bin,
        full_norm,
        recon_hi,
        fill_polys_norm,
        rmse,
        bx,
        by,
        half_ext,
    )
    print(f"Wrote header: {args.header}")
    print(f"Wrote check image: {args.check_img}")


if __name__ == "__main__":
    main()
