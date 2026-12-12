#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_and_render.py -- Compile LVGL 8.4 + CyberPet UI on host (MinGW GCC),
render 10 screens at 410x502 RGB565, apply physical R=112px AMOLED corner bezel
with 16px showcase border (#2A303C) and 2px silver-slate rim (#526075),
and export PNGs to the preview directory.
"""

import os
import shutil
import subprocess
import sys
import zlib
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path
from PIL import Image, ImageDraw

REPO_ROOT = Path(__file__).resolve().parents[4]  # repo root
S3_DIR = REPO_ROOT / "02_firmware" / "S3"
UI_DIR = S3_DIR / "main" / "ui_lvgl"
SIM_DIR = S3_DIR / "tools" / "lvgl_sim"
LVGL_DIR = Path(
    os.environ.get(
        "CPET_LVGL_DIR",
        str(S3_DIR / "managed_components" / "lvgl__lvgl"),
    )
)

GCC = os.environ.get("CPET_MINGW_GCC") or shutil.which("gcc") or "gcc"
SIZE_BIN = os.environ.get("CPET_MINGW_SIZE") or shutil.which("size") or str(Path(GCC).parent / "size.exe")

BUILD_DIR = REPO_ROOT / "build_host" / "lvgl_sim"
OBJ_DIR = BUILD_DIR / "obj"
RAW_DIR = BUILD_DIR / "raw"
EXE_PATH = BUILD_DIR / "lvgl_sim.exe"

PNG_OUT_DIR = Path(os.environ.get("CPET_LVGL_PNG_OUT", str(BUILD_DIR / "out")))

W, H, CORNER_R = 410, 502, 112
FRAME_PAD = 16
BG_COLOR = (0x2A, 0x30, 0x3C)
RIM_COLOR = (0x52, 0x60, 0x75, 255)

PAGES = [
    "01_companion_chat",
    "02_companion_typing",
    "03_desktop",
    "04_desktop_longpress",
    "05_ide_sessions",
    "06_ide_debug",
    "07_wallpaper_picker",
    "08_music",
    "09_settings",
    "10_lock_wallpaper",
    "11_lock_pin",
    "12_pet_space",
]


def collect_sources():
    lvgl_srcs = sorted((LVGL_DIR / "src").rglob("*.c"))
    ui_rel = [
        "ui_theme_ds.c",
        "ui_lvgl_app.c",
        "cpet_wallpapers.c",
        "page_welcome.c",
        "page_companion.c",
        "page_desktop.c",
        "page_wallpaper.c",
        "page_home.c",
        "page_music.c",
        "page_ai_lab.c",
        "page_settings.c",
        "page_status.c",
        "overlay_lock.c",
        "fonts/cpet_font_cn_16.c",
        "fonts/cpet_font_cn_20.c",
        "fonts/cpet_font_cn_26.c",
        "fonts/cpet_font_icons_20.c",
    ]
    ui_srcs = [UI_DIR / rel for rel in ui_rel]
    sim_srcs = [SIM_DIR / "sim_main.c"]
    return lvgl_srcs, ui_srcs, sim_srcs


def needs_rebuild(src: Path, obj: Path, dep_mtime: float = 0.0) -> bool:
    if not obj.exists():
        return True
    obj_mtime = obj.stat().st_mtime
    return src.stat().st_mtime > obj_mtime or dep_mtime > obj_mtime


def compile_one(src: Path, obj: Path, includes: list[str], is_ui: bool) -> tuple[bool, str]:
    obj.parent.mkdir(parents=True, exist_ok=True)
    cmd = [
        GCC, "-std=c99", "-O2", "-c",
        "-DLV_CONF_INCLUDE_SIMPLE",
        "-DLV_LVGL_H_INCLUDE_SIMPLE",
    ]
    if is_ui:
        cmd += ["-Wall", "-Wextra", "-Werror"]
    else:
        cmd += ["-w"]
    for inc in includes:
        cmd += ["-I", inc]
    cmd += [str(src), "-o", str(obj)]
    res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if res.returncode != 0:
        return False, f"{src}:\n{res.stderr}\n{res.stdout}"
    return True, ""


def build_sim():
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    OBJ_DIR.mkdir(parents=True, exist_ok=True)

    includes = [
        str(SIM_DIR),
        str(LVGL_DIR),
        str(UI_DIR),
        str(UI_DIR / "fonts"),
    ]

    lvgl_srcs, ui_srcs, sim_srcs = collect_sources()
    ui_headers = list(UI_DIR.rglob("*.h")) + list(SIM_DIR.glob("*.h"))
    ui_dep_mtime = max((h.stat().st_mtime for h in ui_headers), default=0.0)

    all_jobs = []
    ui_objs = []
    font_objs = []
    all_objs = []

    for tag, group, is_ui in [
        ("lvgl", lvgl_srcs, False),
        ("ui", ui_srcs, True),
        ("sim", sim_srcs, True),
    ]:
        dep_mt = ui_dep_mtime if is_ui else 0.0
        for src in group:
            hval = zlib.crc32(str(src).encode("utf-8")) % 100000
            rel_tag = f"{tag}_{src.stem}_{hval:05d}.o"
            obj = OBJ_DIR / rel_tag
            all_objs.append(obj)
            if "fonts" in src.parts:
                font_objs.append(obj)
            elif tag == "ui":
                ui_objs.append(obj)
            if needs_rebuild(src, obj, dep_mt):
                all_jobs.append((src, obj, is_ui))

    if all_jobs:
        print(f"Compiling {len(all_jobs)} C files (total {len(all_objs)})...", flush=True)
        errors = []
        workers = min(os.cpu_count() or 4, 8)
        with ThreadPoolExecutor(max_workers=workers) as ex:
            futs = [ex.submit(compile_one, s, o, includes, u) for s, o, u in all_jobs]
            for fut in as_completed(futs):
                ok, msg = fut.result()
                if not ok:
                    errors.append(msg)
        if errors:
            print("BUILD FAILED:\n" + "\n".join(errors[:5]), file=sys.stderr, flush=True)
            sys.exit(1)
    else:
        print("All objects up to date.", flush=True)

    # Link via response file to avoid Windows command-line length limit
    rsp = BUILD_DIR / "objs.rsp"
    rsp.write_text("\n".join(str(o).replace("\\", "/") for o in all_objs), encoding="ascii")

    link_cmd = [GCC, f"@{rsp}", "-o", str(EXE_PATH), "-lm"]
    res = subprocess.run(link_cmd, capture_output=True, text=True)
    if res.returncode != 0:
        print("LINK FAILED:\n" + res.stderr + res.stdout, file=sys.stderr)
        sys.exit(1)
    print(f"Linked {EXE_PATH} successfully.")

    if Path(SIZE_BIN).exists():
        for label, objs in [("UI modules (no fonts)", ui_objs), ("3x CJK + Icon 4bpp fonts", font_objs)]:
            if objs:
                sr = subprocess.run([SIZE_BIN, "--total"] + [str(o) for o in objs],
                                    capture_output=True, text=True)
                last_line = [ln for ln in sr.stdout.strip().splitlines() if ln.strip()][-1]
                print(f"SIZE [{label}]: {last_line}")


def rgb565_to_rgb_image(raw_path: Path) -> Image.Image:
    data = raw_path.read_bytes()
    expected = W * H * 2
    if len(data) != expected:
        raise ValueError(f"{raw_path} size {len(data)} != {expected}")
    rgb = bytearray(W * H * 3)
    j = 0
    for i in range(0, expected, 2):
        px = data[i] | (data[i + 1] << 8)
        r = ((px >> 11) & 0x1F) * 255 // 31
        g = ((px >> 5) & 0x3F) * 255 // 63
        b = (px & 0x1F) * 255 // 31
        rgb[j] = r
        rgb[j + 1] = g
        rgb[j + 2] = b
        j += 3
    return Image.frombytes("RGB", (W, H), bytes(rgb))


def apply_physical_corner_bezel(img: Image.Image) -> Image.Image:
    """Apply 4x supersampled R=112px physical rounded corner mask inside a 442x534 frame."""
    scale = 4
    cw, ch = W + FRAME_PAD * 2, H + FRAME_PAD * 2
    x0, y0 = FRAME_PAD * scale, FRAME_PAD * scale
    x1, y1 = (FRAME_PAD + W) * scale - 1, (FRAME_PAD + H) * scale - 1

    mask_hi = Image.new("L", (cw * scale, ch * scale), 0)
    draw_hi = ImageDraw.Draw(mask_hi)
    draw_hi.rounded_rectangle(
        [x0, y0, x1, y1],
        radius=CORNER_R * scale,
        fill=255,
    )
    mask = mask_hi.resize((cw, ch), Image.Resampling.LANCZOS)

    canvas = Image.new("RGB", (cw, ch), BG_COLOR)
    screen_layer = Image.new("RGB", (cw, ch), (0, 0, 0))
    screen_layer.paste(img, (FRAME_PAD, FRAME_PAD))
    framed = Image.composite(screen_layer, canvas, mask)

    # 2px silver-gray bezel highlight line (#526075) tightly outside R=112px screen boundary
    rim_hi = Image.new("RGBA", (cw * scale, ch * scale), (0, 0, 0, 0))
    rdraw = ImageDraw.Draw(rim_hi)
    rim_out = 2 * scale
    rdraw.rounded_rectangle(
        [x0 - rim_out, y0 - rim_out, x1 + rim_out, y1 + rim_out],
        radius=(CORNER_R + 2) * scale,
        outline=RIM_COLOR,
        width=2 * scale,
    )
    rim = rim_hi.resize((cw, ch), Image.Resampling.LANCZOS)
    framed_rgba = framed.convert("RGBA")
    framed_rgba.alpha_composite(rim)
    return framed_rgba.convert("RGB")


def main():
    build_sim()
    RAW_DIR.mkdir(parents=True, exist_ok=True)
    PNG_OUT_DIR.mkdir(parents=True, exist_ok=True)

    run_res = subprocess.run([str(EXE_PATH), str(RAW_DIR)], capture_output=True, text=True)
    if run_res.returncode != 0:
        print("SIM RUN FAILED:\n" + run_res.stderr + run_res.stdout, file=sys.stderr)
        sys.exit(1)
    print(run_res.stdout.strip())

    for name in PAGES:
        raw_p = RAW_DIR / f"{name}.rgb565"
        img = rgb565_to_rgb_image(raw_p)
        framed = apply_physical_corner_bezel(img)
        out_png = PNG_OUT_DIR / f"{name}.png"
        framed.save(out_png, "PNG")
        print(f"Exported {out_png} ({framed.size[0]}x{framed.size[1]})")


if __name__ == "__main__":
    main()
