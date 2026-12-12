#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
verify_packs.py -- Independent binary verification for font_pack.bin (CPFN) & dict_pack.bin (CPPY)
Simulates ESP32-S3 mmap zero-copy lookups and tests 10+ 26-key fuzzy pinyin queries.
"""

import struct
import zlib
from pathlib import Path

ASSETS_DIR = Path(__file__).resolve().parent
FONT_BIN = ASSETS_DIR / "font_pack.bin"
DICT_BIN = ASSETS_DIR / "dict_pack.bin"
CPFT_ORIG = ASSETS_DIR.parent / "assets" / "font16.cpft"

KW_ADJ = {
    "a": "qwszx", "b": "ghvn", "c": "dfxv", "d": "ersfxcv", "e": "wrsdf",
    "f": "rtdgcvb", "g": "tyfhvbn", "h": "yugjbnm", "i": "uojkl", "j": "uihknm",
    "k": "iojlm", "l": "opk", "m": "jkn", "n": "hjbm", "o": "ipkl", "p": "ol",
    "q": "was", "r": "etdfg", "s": "weadzxc", "t": "ryfgh", "u": "yihjk",
    "v": "fgcb", "w": "qeasd", "x": "sdzc", "y": "tughj", "z": "asx",
}


def kb_char_dist(c1: str, c2: str) -> int:
    if c1 == c2:
        return 0
    if c2 in KW_ADJ.get(c1, ""):
        return 1
    return 3


def kb_fuzzy_distance(a: str, b: str) -> int:
    m, n = len(a), len(b)
    dp = [[0] * (n + 1) for _ in range(m + 1)]
    for i in range(m + 1):
        dp[i][0] = i * 2
    for j in range(n + 1):
        dp[0][j] = j * 2
    for i in range(1, m + 1):
        for j in range(1, n + 1):
            cost = kb_char_dist(a[i - 1], b[j - 1])
            dp[i][j] = min(dp[i - 1][j] + 2, dp[i][j - 1] + 2, dp[i - 1][j - 1] + cost)
    return dp[m][n]


def read_cstr(buf: bytes, off: int) -> str:
    assert off % 4 == 0, f"Unaligned string offset {off}"
    end = buf.index(0, off)
    return buf[off:end].decode("utf-8")


def verify_font_pack() -> set[str]:
    data = FONT_BIN.read_bytes()
    assert len(data) <= 0x2C0000
    magic, ver, cnt, total_bytes, cpft_off, cpft_sz, crc, r1, r2 = struct.unpack_from("<IHHIIIIII", data, 0)
    assert magic == 0x4E465043
    assert ver == 1 and cnt == 3
    assert total_bytes == len(data)
    assert (zlib.crc32(data[32:]) & 0xFFFFFFFF) == crc
    assert cpft_off % 4 == 0
    assert data[cpft_off:cpft_off + cpft_sz] == CPFT_ORIG.read_bytes(), "CPFT mismatch!"

    print(f"[CPFN] OK: {len(data):,} B, cpft={cpft_sz:,} B @0x{cpft_off:X}, CRC32=0x{crc:08X}")
    charset_16 = set()

    for idx in range(cnt):
        px, bpp, lh, bl, gcnt, cmcnt, bm_off, bm_sz, dsc_off, cm_off = struct.unpack_from("<10I", data, 32 + idx * 40)
        assert bm_off % 4 == 0 and dsc_off % 4 == 0 and cm_off % 4 == 0
        assert bm_sz <= 1048575

        # Decode cmaps & verify glyph_dsc bitmap bounds
        cps_found = []
        for j in range(cmcnt):
            rstart, rlen, gid0, llen, ctype, _, uoff = struct.unpack_from("<IHHHBB I", data, cm_off + j * 16)
            if ctype == 2:  # FORMAT0_TINY
                for k in range(rlen):
                    cps_found.append((rstart + k, gid0 + k))
            elif ctype == 3:  # SPARSE_TINY
                assert uoff % 4 == 0
                ulist = struct.unpack_from(f"<{llen}H", data, uoff)
                for k, rc in enumerate(ulist):
                    cps_found.append((rstart + rc, gid0 + k))

        assert len(cps_found) == gcnt, f"px={px} count mismatch {len(cps_found)} != {gcnt}"
        for cp, gid in cps_found:
            word0, bw, bh, ox, oy = struct.unpack_from("<I2B2b", data, dsc_off + gid * 8)
            bidx = word0 & 0xFFFFF
            assert bidx <= bm_sz
            if idx == 0:
                charset_16.add(chr(cp))

        # Spot check critical chars
        cp_map = dict(cps_found)
        for ch in ("A", "·", "℃", "～", "•", "￥", "★", "—", "…", "「", "」", "猫", "你", "好"):
            if idx < 2 or ch in ("A", "·", "猫", "你", "好"):
                assert ord(ch) in cp_map, f"px={px} missing {ch} (U+{ord(ch):04X})"

        print(f"  Slot {px}px/{bpp}bpp: {gcnt} glyphs verified, bitmap={bm_sz:,} B")
    return charset_16


def verify_dict_pack(font_chars: set[str]):
    data = DICT_BIN.read_bytes()
    assert len(data) <= 0x40000
    magic, ver, flags, ecnt, scnt, pcnt, eoff, soff, total_bytes, crc = struct.unpack_from("<IHHIIIIIII", data, 0)
    assert magic == 0x59505043 and ver == 1
    assert total_bytes == len(data)
    assert (zlib.crc32(data[eoff:]) & 0xFFFFFFFF) == crc
    assert eoff % 4 == 0 and soff % 4 == 0

    buckets = [struct.unpack_from("<HH", data, 36 + i * 4) for i in range(26)]
    assert sum(c for _, c in buckets) == ecnt

    entries = []
    missing = 0
    for i in range(ecnt):
        py_off, w_off, freq, py_len, split_pos = struct.unpack_from("<IIHBB", data, eoff + i * 12)
        py = read_cstr(data, py_off)
        w = read_cstr(data, w_off)
        assert len(py) == py_len
        for ch in w:
            if ch not in font_chars:
                missing += 1
        entries.append((py, w, freq, split_pos))
    assert missing == 0, f"{missing} chars in dict missing from font_pack.bin!"
    print(f"[CPPY] OK: {len(data):,} B, entries={ecnt} (single={scnt}, phrase={pcnt}), font missing=0, CRC32=0x{crc:08X}")

    def query_alpha(raw: str):
        clean = raw.lower()
        # Bucket pruning: first char + QWERTY neighbors
        b_chars = {clean[0]} | set(KW_ADJ.get(clean[0], ""))
        cands = []
        n = len(clean)
        for bc in sorted(b_chars):
            st, cnt = buckets[ord(bc) - ord("a")]
            for idx in range(st, st + cnt):
                ep, w, freq, _ = entries[idx]
                m = len(ep)
                if m == n and ep == clean:
                    sc = freq + 8000 + n * 150
                    cands.append((sc, w, ep, n))
                elif m > n and ep.startswith(clean):
                    sc = freq + 4500 - (m - n) * 35
                    cands.append((sc, w, ep, n))
                elif n > m and clean.startswith(ep):
                    sc = freq + 2600 + m * 120
                    cands.append((sc, w, ep, m))
                else:
                    dist = kb_fuzzy_distance(clean, ep)
                    max_dist = 1 if n <= 3 else (2 if n <= 7 else 3)
                    if 0 < dist <= max_dist and (dist * 2) <= (n * 3):
                        sc = freq + 6500 - dist * 1500 - abs(n - m) * 300
                        cands.append((sc, w, ep, n))
        cands.sort(key=lambda x: -x[0])
        seen_w = set()
        top = []
        for sc, w, ep, mc in cands:
            if w in seen_w:
                continue
            seen_w.add(w)
            top.append((w, ep, sc))
            if len(top) >= 6:
                break
        return top

    test_cases = [
        "nihao", "nihso", "diannao", "xiexie", "tianqi",
        "pengyou", "shijian", "kaixin", "womrn", "mingtian",
    ]
    print("[Query Bench]")
    for q in test_cases:
        res = query_alpha(q)
        fmt = ", ".join(f"{w}({ep}:{sc})" for w, ep, sc in res)
        print(f"  {q:10s} -> {fmt}")


if __name__ == "__main__":
    fc = verify_font_pack()
    verify_dict_pack(fc)
