#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
dict_gen.py — CyberPet T9 模糊拼音与高频词库打包工具 (`dict` 分区 @ 0xD20000, 2MB)

输出格式 (`CPDC` v1):
  [0..3]  magic    "CPDC"
  [4]     version  1
  [5..7]  reserved 0
  [8..11] count    uint32 词条数
  随后为按 T9 数字串字典序排列的紧凑词条表。
"""
import argparse
import struct

def build_minimal_cpdc() -> bytes:
    return struct.pack("<4sB3sI", b"CPDC", 1, b"\x00\x00\x00", 0)

def main():
    ap = argparse.ArgumentParser(description="Generate CyberPet CPDC T9 dictionary image")
    ap.add_argument("-o", "--output", required=True, help="Output .bin path")
    args = ap.parse_args()
    data = build_minimal_cpdc()
    with open(args.output, "wb") as f:
        f.write(data)
    print(f"[dict_gen] Wrote {len(data)} bytes to {args.output}")

if __name__ == "__main__":
    main()
