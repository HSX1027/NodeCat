#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_font_pack.py -- Build & verify CyberPet S3 `font_pack.bin` (CPFN v1)
Source font: SourceHanSansSC-Regular.otf (SIL OFL-1.1)
Embeds verbatim: 02_firmware/S3/assets/font16.cpft
Strictly read-only toward main repo; writes only to p0_p1_assets/.
"""

import re
import struct
import zlib
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ASSETS_DIR = Path(__file__).resolve().parent
REPO_ROOT = ASSETS_DIR.parents[2]
S3_ROOT = REPO_ROOT / "02_firmware" / "S3"

OTF_PATH = ASSETS_DIR / "SourceHanSansSC-Regular.otf"
CPFT_PATH = S3_ROOT / "assets" / "font16.cpft"
JIEBA_PATH = ASSETS_DIR / "jieba_dict.txt"
PINYIN_PATH = ASSETS_DIR / "pinyin.txt"
OUT_BIN = ASSETS_DIR / "font_pack.bin"
OUT_CHARSET = ASSETS_DIR / "font_charset_16_20.txt"

CPFN_MAGIC = 0x4E465043  # "CPFN"
CPFN_VERSION = 1
CPFN_MAX_PART_SZ = 0x2C0000  # 2.75 MB = 2,883,584 B
CPFN_BITMAP_MAX = 1048575    # 20-bit LVGL bitmap_index limit

COMMON_SYMBOLS = (
    "°%±µ·×Ω—…！？，。：；“”‘’（）【】《》、+-/「」『』"
    "←→√≤≥①②③④⑤═｜℃～•￥★~●○◆◇■□▲▼△▽※§№☆★"
)

IGNORED_LOG_SYMBOLS = {
    0x21D2,  # ⇒
    0x23F8,  # ⏸
    0x23F9,  # ⏹
    0x25B6,  # ▶
    0x26A0,  # ⚠
    0x2705,  # ✅
    0x274C,  # ❌
}


def align4(n: int) -> int:
    return (n + 3) & ~3


def is_cjk(oc: int) -> bool:
    return (0x4E00 <= oc <= 0x9FFF) or (0x3400 <= oc <= 0x4DBF) or (0xF900 <= oc <= 0xFAFF)


def load_gb2312_chars() -> list[str]:
    chars = []
    for b1 in range(0xB0, 0xF8):
        for b2 in range(0xA1, 0xFF):
            try:
                chars.append(bytes([b1, b2]).decode("gb2312"))
            except UnicodeDecodeError:
                pass
    return chars


def load_pinyin_chars() -> set[str]:
    res = set()
    with open(PINYIN_PATH, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            m = re.match(r"U\+([0-9A-Fa-f]+):", line)
            if m:
                res.add(chr(int(m.group(1), 16)))
    return res


def load_jieba_top_singles(limit: int, valid_py_chars: set[str]) -> list[str]:
    items = []
    with open(JIEBA_PATH, encoding="utf-8") as f:
        for line in f:
            p = line.strip().split()
            if len(p) >= 2 and len(p[0]) == 1 and "\u4e00" <= p[0] <= "\u9fff":
                if p[0] in valid_py_chars:
                    items.append((p[0], int(p[1])))
    items.sort(key=lambda x: -x[1])
    return [w for w, _ in items[:limit]]


def scan_project_codepoints() -> set[int]:
    scan_files = []
    for base_dir in (S3_ROOT / "main", S3_ROOT / "components" / "cpet_app"):
        if base_dir.exists():
            for p in base_dir.rglob("*"):
                if p.is_file() and p.suffix in (".c", ".cpp", ".h") and "fonts" not in p.parts:
                    scan_files.append(p)
    sim_file = S3_ROOT / "tools" / "lvgl_sim" / "sim_main.c"
    if sim_file.exists():
        scan_files.append(sim_file)

    scanned = set()
    for fpath in scan_files:
        text = fpath.read_text(encoding="utf-8", errors="ignore")
        for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', text):
            for ch in m.group(1):
                oc = ord(ch)
                if oc < 0x20:
                    continue
                if 0xE000 <= oc <= 0xF8FF:
                    continue
                if 0xFE00 <= oc <= 0xFE0F:
                    continue
                if oc >= 0x10000:
                    continue
                if oc in IGNORED_LOG_SYMBOLS:
                    continue
                scanned.add(oc)
    return scanned


def render_glyph(font: ImageFont.FreeTypeFont, ch: str, bpp: int, missing_sig: bytes):
    adv_px = font.getlength(ch)
    adv_fp4 = max(0, min(4095, int(round(adv_px * 16.0))))
    if ch == " ":
        return (0, 0, 0, 0, adv_fp4, b"")

    if ord(ch) > 0x7E:
        m = font.getmask(ch, mode="L")
        if len(m) == 0 or bytes(m) == missing_sig:
            return None

    bbox = font.getbbox(ch, anchor="ls")
    if not bbox:
        return (0, 0, 0, 0, adv_fp4, b"")

    left, top, right, bottom = bbox
    box_w = min(255, max(0, right - left))
    box_h = min(255, max(0, bottom - top))
    if box_w == 0 or box_h == 0:
        return (0, 0, 0, 0, adv_fp4, b"")

    ofs_x = max(-128, min(127, left))
    ofs_y = max(-128, min(127, -bottom))

    pad = 4
    img = Image.new("L", (box_w + pad * 2, box_h + pad * 2), 0)
    draw = ImageDraw.Draw(img)
    draw.text((pad - left, pad - top), ch, fill=255, font=font, anchor="ls")
    raw = list(img.crop((pad, pad, pad + box_w, pad + box_h)).getdata())

    packed = bytearray()
    n = len(raw)
    if bpp == 4:
        for i in range(0, n, 2):
            p0 = (raw[i] * 15 + 127) // 255
            p1 = (raw[i + 1] * 15 + 127) // 255 if i + 1 < n else 0
            packed.append(((p0 & 0x0F) << 4) | (p1 & 0x0F))
    elif bpp == 2:
        for i in range(0, n, 4):
            p0 = (raw[i] * 3 + 127) // 255
            p1 = (raw[i + 1] * 3 + 127) // 255 if i + 1 < n else 0
            p2 = (raw[i + 2] * 3 + 127) // 255 if i + 2 < n else 0
            p3 = (raw[i + 3] * 3 + 127) // 255 if i + 3 < n else 0
            packed.append(((p0 & 3) << 6) | ((p1 & 3) << 4) | ((p2 & 3) << 2) | (p3 & 3))
    else:
        raise ValueError(f"Unsupported bpp={bpp}")

    return (box_w, box_h, ofs_x, ofs_y, adv_fp4, bytes(packed))


def build_cmaps(valid_cps: list[int]):
    ascii_cps = [cp for cp in valid_cps if 0x20 <= cp <= 0x7E]
    other_cps = [cp for cp in valid_cps if cp > 0x7E]
    cmaps = []
    if len(ascii_cps) == 95 and ascii_cps[0] == 0x20 and ascii_cps[-1] == 0x7E:
        cmaps.append({
            "type": 2,  # LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY
            "range_start": 32,
            "range_length": 95,
            "glyph_id_start": 1,
            "unicode_list": None,
        })
        next_gid = 1 + len(ascii_cps)
    else:
        other_cps = ascii_cps + other_cps
        next_gid = 1

    if other_cps:
        groups = []
        cur = [other_cps[0]]
        for cp in other_cps[1:]:
            if cp - cur[0] > 60000:
                groups.append(cur)
                cur = [cp]
            else:
                cur.append(cp)
        groups.append(cur)

        for grp in groups:
            r_start = grp[0]
            r_len = grp[-1] - r_start + 1
            u_list = [cp - r_start for cp in grp]
            cmaps.append({
                "type": 3,  # LV_FONT_FMT_TXT_CMAP_SPARSE_TINY
                "range_start": r_start,
                "range_length": r_len,
                "glyph_id_start": next_gid,
                "unicode_list": u_list,
            })
            next_gid += len(grp)
    return cmaps


def pack_font_slot(px_size: int, bpp: int, cps: list[int]):
    font = ImageFont.truetype(str(OTF_PATH), px_size)
    ascent, descent = font.getmetrics()
    line_height = ascent + descent
    base_line = descent
    missing_sig = bytes(font.getmask("\uFFFF", mode="L"))

    valid_cps = []
    bitmap_bytes = bytearray()
    glyph_dsc_bytes = bytearray(struct.pack("<I2B2b", 0, 0, 0, 0, 0))  # gid=0 reserved

    skipped = []
    for cp in cps:
        res = render_glyph(font, chr(cp), bpp, missing_sig)
        if res is None:
            skipped.append(cp)
            continue
        bw, bh, ox, oy, adv_fp4, packed = res
        bidx = len(bitmap_bytes)
        if bidx > CPFN_BITMAP_MAX:
            raise RuntimeError(f"px={px_size} bpp={bpp} bitmap_index overflow ({bidx} > {CPFN_BITMAP_MAX})")
        bitmap_bytes.extend(packed)
        word0 = (bidx & 0xFFFFF) | ((adv_fp4 & 0xFFF) << 20)
        glyph_dsc_bytes.extend(struct.pack("<I2B2b", word0, bw, bh, ox, oy))
        valid_cps.append(cp)

    if len(bitmap_bytes) > CPFN_BITMAP_MAX:
        raise RuntimeError(f"px={px_size} bpp={bpp} total bitmap {len(bitmap_bytes)} > {CPFN_BITMAP_MAX}")

    if skipped:
        print(f"[px={px_size}] skipped {len(skipped)} missing glyphs: {[hex(x) for x in skipped[:10]]}")

    cmaps = build_cmaps(valid_cps)
    return {
        "px_size": px_size,
        "bpp": bpp,
        "line_height": line_height,
        "base_line": base_line,
        "glyph_count": len(valid_cps),
        "bitmap_bytes": bytes(bitmap_bytes),
        "glyph_dsc_bytes": bytes(glyph_dsc_bytes),
        "cmaps": cmaps,
        "valid_cps": valid_cps,
    }


def main():
    assert OTF_PATH.exists(), f"Missing {OTF_PATH}"
    assert CPFT_PATH.exists(), f"Missing {CPFT_PATH}"

    gb_chars = load_gb2312_chars()
    py_chars = load_pinyin_chars()
    top3500 = load_jieba_top_singles(3500, py_chars)
    top2000 = load_jieba_top_singles(2000, py_chars)
    scanned_all = scan_project_codepoints()

    # Check if any scanned char is missing in OTF
    f_chk = ImageFont.truetype(str(OTF_PATH), 16)
    sig = bytes(f_chk.getmask("\uFFFF", mode="L"))
    scanned_valid = set()
    for oc in scanned_all:
        ch = chr(oc)
        if oc <= 0x7E or (len(f_chk.getmask(ch, mode="L")) > 0 and bytes(f_chk.getmask(ch, mode="L")) != sig):
            scanned_valid.add(oc)
        else:
            print(f"[WARN] project scanned char missing in OTF: U+{oc:04X} ({ch})")

    base_syms = set(range(0x20, 0x7F)) | {ord(c) for c in COMMON_SYMBOLS} | scanned_valid
    cps_full = sorted(base_syms | {ord(c) for c in gb_chars} | {ord(c) for c in top3500})
    cps_26_set = set(base_syms)
    for ch in top2000:
        if len(cps_26_set) >= 2000:
            break
        cps_26_set.add(ord(ch))
    cps_26 = sorted(cps_26_set)

    # Save exact full charset for dict_pack cross-verification
    OUT_CHARSET.write_text("".join(chr(c) for c in cps_full), encoding="utf-8")

    print(f"Charset 16/20px: {len(cps_full)} glyphs | 26px: {len(cps_26)} glyphs | scanned={len(scanned_valid)}")

    slots = [
        pack_font_slot(16, 4, cps_full),
        pack_font_slot(20, 2, cps_full),
        pack_font_slot(26, 4, cps_26),
    ]

    cpft_data = CPFT_PATH.read_bytes()
    header_sz = 32 + 3 * 40  # 152 bytes
    blob = bytearray(header_sz)

    def append_aligned(data: bytes) -> int:
        while len(blob) % 4 != 0:
            blob.append(0)
        off = len(blob)
        blob.extend(data)
        while len(blob) % 4 != 0:
            blob.append(0)
        return off

    cpft_off = append_aligned(cpft_data)

    font_entries_bytes = bytearray()
    for s in slots:
        bm_off = append_aligned(s["bitmap_bytes"])
        dsc_off = append_aligned(s["glyph_dsc_bytes"])

        # Write unicode_lists first so cmap_meta_t can reference offsets
        ulist_offs = []
        for cm in s["cmaps"]:
            if cm["unicode_list"] is None:
                ulist_offs.append(0)
            else:
                ub = struct.pack(f"<{len(cm['unicode_list'])}H", *cm["unicode_list"])
                ulist_offs.append(append_aligned(ub))

        cmap_meta_buf = bytearray()
        for cm, uoff in zip(s["cmaps"], ulist_offs):
            cmap_meta_buf.extend(struct.pack(
                "<IHHHBB I",
                cm["range_start"],
                cm["range_length"],
                cm["glyph_id_start"],
                len(cm["unicode_list"]) if cm["unicode_list"] else 0,
                cm["type"],
                0,
                uoff,
            ))
        cmap_meta_off = append_aligned(bytes(cmap_meta_buf))

        font_entries_bytes.extend(struct.pack(
            "<10I",
            s["px_size"],
            s["bpp"],
            s["line_height"],
            s["base_line"],
            s["glyph_count"],
            len(s["cmaps"]),
            bm_off,
            len(s["bitmap_bytes"]),
            dsc_off,
            cmap_meta_off,
        ))
        print(
            f"  Slot {s['px_size']}px/{s['bpp']}bpp: glyphs={s['glyph_count']}, "
            f"cmaps={len(s['cmaps'])}, bitmap={len(s['bitmap_bytes']):,} B (<1MB ok), "
            f"dsc={len(s['glyph_dsc_bytes']):,} B"
        )

    # Patch font entries at offset 32, compute CRC32 from offset 32..end
    blob[32:152] = font_entries_bytes
    total_bytes = len(blob)
    crc32_val = zlib.crc32(blob[32:]) & 0xFFFFFFFF

    hdr_top = struct.pack(
        "<IHHIIIIII",
        CPFN_MAGIC,
        CPFN_VERSION,
        len(slots),
        total_bytes,
        cpft_off,
        len(cpft_data),
        crc32_val,
        0,
        0,
    )
    assert len(hdr_top) == 32
    blob[0:32] = hdr_top

    OUT_BIN.write_bytes(blob)
    print(f"Wrote {OUT_BIN}: {total_bytes:,} B ({total_bytes / 1024:.1f} KB, {total_bytes / (1024*1024):.3f} MB)")
    assert total_bytes <= CPFN_MAX_PART_SZ, f"Overflow! {total_bytes} > {CPFN_MAX_PART_SZ}"
    print(f"Partition check PASS: {CPFN_MAX_PART_SZ - total_bytes:,} B free in 2.75 MB (0x2C0000)")


if __name__ == "__main__":
    main()
