#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
font_gen.py — 生成 CyberPet `font` 分区字库（CPFT v1，16x16 单色点阵）。

字形来源：GNU Unifont 17.0.05（https://unifoundry.com/unifont/）。
许可：Unifont 为双许可（GPLv2+ 附 Font Embedding Exception，或 SIL OFL 1.1）。
本工具按 SIL OFL 1.1 使用，生成的字库是 Unifont 的派生作品，分发时须附带
03_tools/font_gen/LICENSE_UNIFONT.txt。

字符集：ASCII、Latin-1、GB2312 全部 7445 个字符、常用标点/符号/方框/几何图形/杂项符号。

输出格式（与 font_cjk.cpp 的读取逻辑一致，小端）：
  [0..3]   magic      "CPFT"
  [4]      version    1
  [5]      bpp        1（单色；font_cjk 在 16->24 缩放时自行做边缘柔化）
  [6]      size_px    16
  [7]      reserved   0
  [8..11]  glyph_cnt  uint32，按码点升序
  [12..]   index      glyph_cnt * 8B: { uint32 codepoint; uint32 data_offset; }
  [...]    glyph      uint8 width(8|16), uint8 height(16), int8 xoff(0), int8 yoff(0),
                      随后 16 行 * 2 字节（大端，bit15 = 最左像素；半角字只用高 8 位）

用法：
  python 03_tools/font_gen/font_gen.py -o 02_firmware/S3/assets/font16.cpft
  （首次运行会把 Unifont 下载到 03_tools/font_gen/cache/）
"""
import argparse
import gzip
import os
import struct
import sys
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
UNIFONT_VER = "17.0.05"
UNIFONT_URL = (f"https://unifoundry.com/pub/unifont/unifont-{UNIFONT_VER}/"
               f"font-builds/unifont-{UNIFONT_VER}.hex.gz")
DEFAULT_HEX = os.path.join(HERE, "cache", f"unifont-{UNIFONT_VER}.hex.gz")

EXTRA_RANGES = [
    (0x0020, 0x007E),   # ASCII
    (0x00A0, 0x00FF),   # Latin-1
    (0x2010, 0x205E),   # 常用标点
    (0x2100, 0x214F),   # 字母式符号（℃ ℉ № ™）
    (0x2190, 0x21FF),   # 箭头
    (0x2460, 0x24FF),   # 带圈数字
    (0x2500, 0x259F),   # 方框与块
    (0x25A0, 0x25FF),   # 几何图形
    (0x2600, 0x26FF),   # 杂项符号（♥ ★ ☀ ☁）
    (0x3000, 0x303F),   # CJK 标点
    (0xFF00, 0xFFEF),   # 全角
]


def gb2312_codepoints():
    out = set()
    for hi in range(0xA1, 0xF8):
        for lo in range(0xA1, 0xFF):
            try:
                ch = bytes([hi, lo]).decode("gb2312")
            except UnicodeDecodeError:
                continue
            out.add(ord(ch))
    return out


def ensure_hex(path):
    if os.path.exists(path):
        return path
    os.makedirs(os.path.dirname(path), exist_ok=True)
    print(f"[font_gen] downloading {UNIFONT_URL}")
    tmp = path + ".part"
    urllib.request.urlretrieve(UNIFONT_URL, tmp)
    os.replace(tmp, path)
    return path


def load_hex(path):
    opener = gzip.open if path.endswith(".gz") else open
    glyphs = {}
    with opener(path, "rt", encoding="ascii") as f:
        for line in f:
            line = line.strip()
            if not line or ":" not in line:
                continue
            cp_s, data = line.split(":", 1)
            glyphs[int(cp_s, 16)] = data
    return glyphs


def hex_to_rows(data):
    """返回 (width, [16 个 16 位行])；不认识的宽度返回 None。"""
    if len(data) == 32:      # 8x16
        return 8, [int(data[i * 2:i * 2 + 2], 16) << 8 for i in range(16)]
    if len(data) == 64:      # 16x16
        return 16, [int(data[i * 4:i * 4 + 4], 16) for i in range(16)]
    return None


def build(glyphs, cps):
    entries = []
    for cp in sorted(cps):
        data = glyphs.get(cp)
        if data is None:
            continue
        parsed = hex_to_rows(data)
        if parsed is None:
            continue
        entries.append((cp,) + parsed)

    header = struct.pack("<4sBBBBI", b"CPFT", 1, 1, 16, 0, len(entries))
    index = bytearray()
    blob = bytearray()
    base = len(header) + 8 * len(entries)
    for cp, w, rows in entries:
        index += struct.pack("<II", cp, base + len(blob))
        blob += struct.pack("<BBbb", w, 16, 0, 0)
        for r in rows:
            blob += struct.pack(">H", r)
    return header + bytes(index) + bytes(blob), len(entries)


def main():
    ap = argparse.ArgumentParser(description="Generate CyberPet CPFT 16x16 font from GNU Unifont")
    ap.add_argument("-o", "--output", required=True, help="输出 .cpft 路径")
    ap.add_argument("--hex", default=DEFAULT_HEX, help="Unifont .hex 或 .hex.gz（默认自动下载到 cache/）")
    ap.add_argument("--max-bytes", type=int, default=0x100000, help="font 分区大小（默认 1 MB）")
    args = ap.parse_args()

    glyphs = load_hex(ensure_hex(args.hex))
    cps = gb2312_codepoints()
    for lo, hi in EXTRA_RANGES:
        cps.update(range(lo, hi + 1))

    data, n = build(glyphs, cps)
    missing = len([c for c in cps if c not in glyphs])
    if len(data) > args.max_bytes:
        print(f"[font_gen] ERROR: {len(data)} B 超出分区 {args.max_bytes} B", file=sys.stderr)
        return 1
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "wb") as f:
        f.write(data)
    print(f"[font_gen] {n} glyphs ({missing} requested codepoints not in Unifont), "
          f"{len(data)} B -> {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
