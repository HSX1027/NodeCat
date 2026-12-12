#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_dict_pack.py -- Build CyberPet S3 `dict_pack.bin` (CPPY v1)
Sources:
  - mozillazg/pinyin-data (pinyin.txt, MIT)
  - fxsjy/jieba (dict.txt -> jieba_dict.txt, MIT)
  - Project kBuiltinDict from pinyin_engine.cpp (read-only merge so colloquial/pet words never drop out)
Strictly <= 262,144 B (256 KB = 0x40000), 4-byte aligned, NUL-terminated.
"""

import math
import re
import struct
import zlib
from pathlib import Path

ASSETS_DIR = Path(__file__).resolve().parent
PINYIN_PATH = ASSETS_DIR / "pinyin.txt"
JIEBA_PATH = ASSETS_DIR / "jieba_dict.txt"
CHARSET_PATH = ASSETS_DIR / "font_charset_16_20.txt"
BUILTIN_CPP = ASSETS_DIR.parent / "components" / "cpet_app" / "src" / "pinyin_engine.cpp"
OUT_BIN = ASSETS_DIR / "dict_pack.bin"

CPPY_MAGIC = 0x59505043  # "CPPY"
CPPY_VERSION = 1
CPPY_MAX_PART_SZ = 0x40000  # 256 KB = 262,144 B

TONE_MAP = str.maketrans(
    "āáǎàēéěèīíǐìōóǒòūúǔùǖǘǚǜńňǹ",
    "aaaaeeeeiiiioooouuuuvvvvnnn",
)

# Common polyphone overrides for 2-char phrases where pinyin.txt first reading differs
PHRASE_READINGS_OVERRIDE = {
    "什么": ("shen", "me"),
    "怎么": ("zen", "me"),
    "我们": ("wo", "men"),
    "你们": ("ni", "men"),
    "他们": ("ta", "men"),
    "银行": ("yin", "hang"),
    "长大": ("zhang", "da"),
    "重要": ("zhong", "yao"),
    "音乐": ("yin", "yue"),
    "快乐": ("kuai", "le"),
    "睡觉": ("shui", "jiao"),
    "觉得": ("jue", "de"),
    "便宜": ("pian", "yi"),
    "干净": ("gan", "jing"),
    "发现": ("fa", "xian"),
    "头发": ("tou", "fa"),
    "答应": ("da", "ying"),
    "应该": ("ying", "gai"),
    "明白": ("ming", "bai"),
    "时候": ("shi", "hou"),
    "地方": ("di", "fang"),
    "天气": ("tian", "qi"),
    "电脑": ("dian", "nao"),
    "谢谢": ("xie", "xie"),
    "你好": ("ni", "hao"),
    "喜欢": ("xi", "huan"),
    "开心": ("kai", "xin"),
    "朋友": ("peng", "you"),
    "知道": ("zhi", "dao"),
    "可以": ("ke", "yi"),
    "没有": ("mei", "you"),
    "还是": ("hai", "shi"),
    "因为": ("yin", "wei"),
    "所以": ("suo", "yi"),
    "如果": ("ru", "guo"),
    "虽然": ("sui", "ran"),
    "但是": ("dan", "shi"),
    "已经": ("yi", "jing"),
    "可能": ("ke", "neng"),
    "需要": ("xu", "yao"),
    "问题": ("wen", "ti"),
    "工作": ("gong", "zuo"),
    "生活": ("sheng", "huo"),
    "时间": ("shi", "jian"),
    "看着": ("kan", "zhe"),
    "好玩": ("hao", "wan"),
    "好看": ("hao", "kan"),
    "好吃": ("hao", "chi"),
}


def load_pinyin_map() -> dict[str, list[str]]:
    mp: dict[str, list[str]] = {}
    with open(PINYIN_PATH, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            m = re.match(r"U\+([0-9A-Fa-f]+):\s*([^\s#]+)", line)
            if not m:
                continue
            ch = chr(int(m.group(1), 16))
            pys = []
            for p in m.group(2).split(","):
                p_ascii = p.translate(TONE_MAP).replace("ü", "v")
                p_ascii = re.sub(r"[^a-z]", "", p_ascii)
                if p_ascii and p_ascii not in pys:
                    pys.append(p_ascii)
            if pys:
                mp[ch] = pys
    return mp


def load_builtin_entries(font_chars: set[str]):
    """Read-only parse of kBuiltinDict[] from pinyin_engine.cpp."""
    res = []
    if not BUILTIN_CPP.exists():
        return res
    txt = BUILTIN_CPP.read_text(encoding="utf-8")
    m = re.search(r"kBuiltinDict\[\]\s*=\s*\{(.*?)\n\};", txt, re.S)
    if not m:
        return res
    for row in re.finditer(r'\{\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,\s*"[^"]+"\s*,\s*(\d+)\s*\}', m.group(1)):
        word, py_raw, freq_s = row.group(1), row.group(2), int(row.group(3))
        if not all(c in font_chars for c in word):
            continue
        parts = py_raw.strip().split()
        py_c = "".join(parts)
        split_pos = len(parts[0]) if len(parts) >= 2 else 0
        if py_c and len(py_c) <= 30:
            res.append((py_c, word, min(1300, max(700, freq_s)), split_pos))
    return res


def scale_freq(raw_freq: int, min_raw: int, max_raw: int, lo: int, hi: int) -> int:
    if max_raw <= min_raw:
        return (lo + hi) // 2
    a = math.log10(max(1, raw_freq))
    l0 = math.log10(max(1, min_raw))
    l1 = math.log10(max(2, max_raw))
    t = max(0.0, min(1.0, (a - l0) / (l1 - l0)))
    return int(round(lo + t * (hi - lo)))


def main():
    assert CHARSET_PATH.exists(), f"Run build_font_pack.py first to create {CHARSET_PATH}"
    font_chars = set(CHARSET_PATH.read_text(encoding="utf-8"))
    char_py = load_pinyin_map()

    singles = []
    phrases = []
    with open(JIEBA_PATH, encoding="utf-8") as f:
        for line in f:
            p = line.strip().split()
            if len(p) < 2:
                continue
            w = p[0]
            try:
                freq = int(p[1])
            except ValueError:
                continue
            if not all("\u4e00" <= c <= "\u9fff" for c in w):
                continue
            if not all(c in font_chars and c in char_py for c in w):
                continue
            if len(w) == 1:
                singles.append((w, freq))
            elif len(w) == 2:
                phrases.append((w, freq))

    singles.sort(key=lambda x: -x[1])
    phrases.sort(key=lambda x: -x[1])

    top_singles = singles[:3500]
    top_phrases = phrases[:5000]
    assert len(top_singles) == 3500
    assert len(top_phrases) == 5000

    s_min, s_max = top_singles[-1][1], top_singles[0][1]
    p_min, p_max = top_phrases[-1][1], top_phrases[0][1]

    records = []  # (py_compact, word, freq_u16, split_pos)
    seen = set()

    # 1. Pinned project builtin words + colloquial high-priority phrases first
    for py_c, w, freq, split_pos in load_builtin_entries(font_chars):
        key = (py_c, w)
        if key not in seen:
            seen.add(key)
            records.append((py_c, w, freq, split_pos))

    extra_colloquial = [
        ("zaoan", "早安", 1050, 3),
        ("wuan", "午安", 1010, 2),
        ("meishi", "没事", 1020, 3),
        ("meiguanxi", "没关系", 1030, 3),
        ("duibuqi", "对不起", 1030, 3),
        ("zhenbang", "真棒", 1010, 4),
        ("henhao", "很好", 1030, 3),
        ("haode", "好的", 1060, 3),
        ("jiayou", "加油", 1020, 3),
        ("kafei", "咖啡", 1010, 2),
        ("fanqie", "番茄", 1020, 3),
    ]
    for py_c, w, freq, split_pos in extra_colloquial:
        if all(c in font_chars for c in w) and (py_c, w) not in seen:
            seen.add((py_c, w))
            records.append((py_c, w, freq, split_pos))

    builtin_cnt = len(records)

    # 2. Top 3500 single Hanzi (with strong penalty on secondary rare readings)
    single_added = 0
    for w, raw_f in top_singles:
        f_scaled = scale_freq(raw_f, s_min, s_max, 750, 1250)
        for idx, py in enumerate(char_py[w][:2]):
            if len(py) > 30:
                continue
            key = (py, w)
            if key in seen:
                continue
            seen.add(key)
            f_adj = f_scaled if idx == 0 else max(680, f_scaled - 340)
            records.append((py, w, f_adj, 0))
            single_added += 1

    # 3. Top 5000 2-char phrases
    phrase_added = 0
    for w, raw_f in top_phrases:
        f_scaled = scale_freq(raw_f, p_min, p_max, 820, 1280)
        if w in PHRASE_READINGS_OVERRIDE:
            py1, py2 = PHRASE_READINGS_OVERRIDE[w]
        else:
            py1 = char_py[w[0]][0]
            py2 = char_py[w[1]][0]
        py_c = py1 + py2
        if len(py_c) > 30:
            continue
        key = (py_c, w)
        if key in seen:
            continue
        seen.add(key)
        records.append((py_c, w, f_scaled, len(py1)))
        phrase_added += 1

    # Verify 100% characters in font_chars
    for _, w, _, _ in records:
        for ch in w:
            assert ch in font_chars, f"Char {ch} missing from font charset!"

    # Sort by (first letter bucket 'a'..'z', py_compact, -freq, word)
    records.sort(key=lambda r: (r[0][0], r[0], -r[2], r[1]))

    buckets = [[0, 0] for _ in range(26)]
    for i, r in enumerate(records):
        b = ord(r[0][0]) - ord("a")
        assert 0 <= b < 26, f"Unexpected start char in {r[0]}"
        if buckets[b][1] == 0:
            buckets[b][0] = i
        buckets[b][1] += 1

    header_sz = 140
    entries_off = header_sz
    entries_sz = len(records) * 12
    str_pool_off = entries_off + entries_sz
    assert str_pool_off % 4 == 0

    str_pool = bytearray()
    str_cache: dict[bytes, int] = {}

    def intern_str_4b(s: str) -> int:
        raw = s.encode("utf-8") + b"\x00"
        if raw in str_cache:
            return str_cache[raw]
        while len(str_pool) % 4 != 0:
            str_pool.append(0)
        off = str_pool_off + len(str_pool)
        str_pool.extend(raw)
        while len(str_pool) % 4 != 0:
            str_pool.append(0)
        str_cache[raw] = off
        return off

    entries_buf = bytearray()
    single_total = sum(1 for r in records if r[3] == 0)
    phrase_total = sum(1 for r in records if r[3] > 0)

    for py_c, w, freq, split_pos in records:
        py_off = intern_str_4b(py_c)
        w_off = intern_str_4b(w)
        entries_buf.extend(struct.pack("<IIHBB", py_off, w_off, freq, len(py_c), split_pos))

    total_bytes = str_pool_off + len(str_pool)
    payload = entries_buf + str_pool
    crc32_val = zlib.crc32(payload) & 0xFFFFFFFF

    hdr_buf = bytearray(struct.pack(
        "<IHHIIIIIII",
        CPPY_MAGIC,
        CPPY_VERSION,
        1,
        len(records),
        single_total,
        phrase_total,
        entries_off,
        str_pool_off,
        total_bytes,
        crc32_val,
    ))
    for st, cnt in buckets:
        hdr_buf.extend(struct.pack("<HH", st, cnt))
    assert len(hdr_buf) == header_sz

    out_bytes = bytes(hdr_buf) + bytes(payload)
    assert len(out_bytes) == total_bytes
    OUT_BIN.write_bytes(out_bytes)

    print(f"Wrote {OUT_BIN}: {total_bytes:,} B ({total_bytes / 1024:.1f} KB)")
    print(f"  Builtin+colloquial={builtin_cnt}, Single entries={single_total}, Phrase entries={phrase_total}, Total={len(records)}")
    print(f"  Deduped 4B-aligned str_pool: {len(str_pool):,} B")
    assert total_bytes <= CPPY_MAX_PART_SZ, f"Overflow! {total_bytes} > {CPPY_MAX_PART_SZ}"
    print(f"Partition check PASS: {CPPY_MAX_PART_SZ - total_bytes:,} B free in 256 KB (0x40000)")


if __name__ == "__main__":
    main()
