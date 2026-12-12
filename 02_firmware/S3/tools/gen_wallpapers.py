#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_wallpapers.py -- Generate 4 compact RGB565 (138x168) CyberPet OS 2.0 wallpapers
into 02_firmware/S3/main/ui_lvgl/cpet_wallpapers.h and cpet_wallpapers.c.

138x168 zoomed 3x (zoom=768 in LVGL, pivot=(0,0)) covers 414x504 >= 410x502
with silky smooth anti-aliased nebula/aurora gradients and ridges.
"""

import math
from pathlib import Path

OUT_DIR = Path(__file__).resolve().parents[1] / "main" / "ui_lvgl"
W, H = 138, 168


def clamp_u8(v: float) -> int:
    if v < 0.0:
        return 0
    if v > 255.0:
        return 255
    return int(round(v))


def to_rgb565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def hash2d(ix: int, iy: int, seed: int) -> float:
    n = (ix * 374761393 + iy * 668265263 + seed * 1442695041) & 0xFFFFFFFF
    n = (n ^ (n >> 13)) * 1274126177 & 0xFFFFFFFF
    n = n ^ (n >> 16)
    return (n & 0xFFFF) / 65535.0


def smooth_noise(x: float, y: float, seed: int) -> float:
    ix = math.floor(x)
    iy = math.floor(y)
    fx = x - ix
    fy = y - iy
    ux = fx * fx * (3.0 - 2.0 * fx)
    uy = fy * fy * (3.0 - 2.0 * fy)
    a = hash2d(ix, iy, seed)
    b = hash2d(ix + 1, iy, seed)
    c = hash2d(ix, iy + 1, seed)
    d = hash2d(ix + 1, iy + 1, seed)
    return a + (b - a) * ux + (c - a) * uy + (a - b - c + d) * ux * uy


def fbm(x: float, y: float, seed: int, octaves: int = 4) -> float:
    val = 0.0
    amp = 0.5
    freq = 1.0
    for i in range(octaves):
        val += amp * smooth_noise(x * freq, y * freq, seed + i * 31)
        freq *= 2.05
        amp *= 0.5
    return val


def wp_starry_night(u: float, v: float) -> tuple[int, int, int]:
    """星夜.jpg: Deep Van-Gogh-inspired cyber starry night + swirling cyan/gold nebula + dark peaks."""
    # Base deep indigo-navy sky
    r = 6.0 + 14.0 * (1.0 - v)
    g = 12.0 + 22.0 * (1.0 - v)
    b = 28.0 + 46.0 * (1.0 - v * 0.7)

    # Swirling nebula ribbon
    swirl = math.sin(u * 5.2 + math.cos(v * 6.0) * 1.3) * 0.14
    n1 = fbm(u * 3.6 + swirl, v * 4.2, seed=11)
    n2 = fbm(u * 6.5 - swirl, v * 5.8, seed=29)

    # Cyan-blue cosmic river across middle-upper sky
    band = math.exp(-((v - 0.36 + 0.11 * math.sin(u * 4.6)) ** 2) / 0.032)
    r += band * (16.0 + 38.0 * n1)
    g += band * (68.0 + 82.0 * n1)
    b += band * (120.0 + 96.0 * n2)

    # Warm golden moon glow at upper-right (u=0.76, v=0.23)
    d_moon = math.hypot((u - 0.76) * 0.85, v - 0.23)
    moon_halo = math.exp(-(d_moon ** 2) / 0.018)
    moon_core = math.exp(-(d_moon ** 2) / 0.0018)
    r += moon_halo * 115.0 + moon_core * 140.0
    g += moon_halo * 82.0 + moon_core * 125.0
    b += moon_halo * 24.0 + moon_core * 60.0

    # Violet-magenta secondary nebula lower-left
    d_neb = math.hypot(u - 0.26, v - 0.56)
    neb2 = math.exp(-(d_neb ** 2) / 0.065) * (0.5 + 0.7 * n2)
    r += neb2 * 64.0
    g += neb2 * 26.0
    b += neb2 * 96.0

    # Crisp stars in sky
    st = hash2d(int(u * W), int(v * H), 77)
    if st > 0.986 and v < 0.72:
        bright = (st - 0.986) / 0.014
        r += 160.0 * bright
        g += 195.0 * bright
        b += 225.0 * bright

    # Smooth mountain ridge silhouette at bottom
    ridge1 = 0.76 - 0.08 * math.sin(u * 7.5 + 0.4) - 0.04 * fbm(u * 8.0, 0.5, 91, 2)
    ridge2 = 0.84 - 0.06 * math.cos(u * 9.0 - 0.8) - 0.03 * fbm(u * 10.0, 1.2, 95, 2)
    m1 = 1.0 / (1.0 + math.exp(-(v - ridge1) * 140.0))
    m2 = 1.0 / (1.0 + math.exp(-(v - ridge2) * 140.0))
    r = r * (1.0 - 0.66 * m1) * (1.0 - 0.55 * m2) + 4.0 * m2
    g = g * (1.0 - 0.62 * m1) * (1.0 - 0.55 * m2) + 7.0 * m2
    b = b * (1.0 - 0.55 * m1) * (1.0 - 0.50 * m2) + 14.0 * m2

    return clamp_u8(r), clamp_u8(g), clamp_u8(b)


def wp_aurora_peaks(u: float, v: float) -> tuple[int, int, int]:
    """极光山脉.jpg: Emerald & violet aurora ribbons over arctic peaks + lake reflection."""
    r = 4.0 + 10.0 * (1.0 - v)
    g = 10.0 + 18.0 * (1.0 - v)
    b = 20.0 + 34.0 * (1.0 - v)

    # Vertical aurora curtain waves
    wave = 0.28 + 0.09 * math.sin(u * 5.5 + 0.5) + 0.05 * math.cos(u * 11.0)
    curtain = math.exp(-((v - wave) ** 2) / 0.028)
    streaks = 0.55 + 0.45 * math.sin(u * 26.0 + fbm(u * 4.0, v * 3.0, 41) * 6.0)
    aurora_i = curtain * streaks

    # Green-cyan core + purple upper fringe
    r += aurora_i * (22.0 + 48.0 * max(0.0, 0.32 - v) * 4.0)
    g += aurora_i * 156.0
    b += aurora_i * (120.0 + 60.0 * math.sin(u * 4.0 + 1.0))

    # Secondary violet ribbon
    wave2 = 0.42 + 0.07 * math.cos(u * 4.8 - 0.6)
    curtain2 = math.exp(-((v - wave2) ** 2) / 0.022) * (0.5 + 0.5 * fbm(u * 5.0, v * 4.0, 53))
    r += curtain2 * 92.0
    g += curtain2 * 44.0
    b += curtain2 * 145.0

    # Smooth anti-aliased mountain silhouette & lake reflection
    peak = 0.72 - 0.14 * abs(math.sin(u * 4.4 + 0.3)) - 0.05 * fbm(u * 9.0, 0.2, 67, 3)
    m_blend = 1.0 / (1.0 + math.exp(-(v - peak) * 140.0))
    edge = math.exp(-((v - peak) ** 2) / 0.00035)
    mr = 8.0 + edge * 48.0
    mg = 14.0 + edge * 92.0
    mb = 26.0 + edge * 110.0
    r = r * (1.0 - m_blend) + mr * m_blend
    g = g * (1.0 - m_blend) + mg * m_blend
    b = b * (1.0 - m_blend) + mb * m_blend

    lake_blend = 1.0 / (1.0 + math.exp(-(v - 0.78) * 180.0))
    refl = math.exp(-((v - 0.86) ** 2) / 0.015) * (0.6 + 0.4 * math.sin(v * 90.0))
    lr = 5.0 + refl * 18.0
    lg = 12.0 + refl * 76.0
    lb = 24.0 + refl * 68.0
    r = r * (1.0 - lake_blend) + lr * lake_blend
    g = g * (1.0 - lake_blend) + lg * lake_blend
    b = b * (1.0 - lake_blend) + lb * lake_blend

    return clamp_u8(r), clamp_u8(g), clamp_u8(b)


def wp_deep_space(u: float, v: float) -> tuple[int, int, int]:
    """深空星海: Deep obsidian OLED space with cyan/indigo nebula clouds."""
    n = fbm(u * 3.8, v * 4.5, seed=103)
    d1 = math.hypot(u - 0.72, v - 0.25)
    d2 = math.hypot(u - 0.22, v - 0.72)
    g1 = math.exp(-(d1 ** 2) / 0.11)
    g2 = math.exp(-(d2 ** 2) / 0.13)

    r = 6.0 + n * 16.0 + g1 * 18.0 + g2 * 58.0
    g = 10.0 + n * 24.0 + g1 * 92.0 + g2 * 24.0
    b = 18.0 + n * 42.0 + g1 * 148.0 + g2 * 112.0

    st = hash2d(int(u * W), int(v * H), 121)
    if st > 0.985:
        bright = (st - 0.985) / 0.015
        r += 140.0 * bright
        g += 180.0 * bright
        b += 210.0 * bright
    return clamp_u8(r), clamp_u8(g), clamp_u8(b)


def wp_breathing_aurora(u: float, v: float) -> tuple[int, int, int]:
    """呼吸极光: Warm violet-cyan-amber abstract OLED silk waves."""
    w1 = math.sin(u * 3.8 + v * 3.2) * 0.5 + 0.5
    w2 = math.cos(u * 2.9 - v * 4.4) * 0.5 + 0.5
    n = fbm(u * 3.2, v * 3.2, seed=211)

    r = 10.0 + 78.0 * (w1 ** 2.2) * (0.6 + 0.4 * n) + 32.0 * (1.0 - v) * w2
    g = 14.0 + 88.0 * (w2 ** 2.0) * (0.5 + 0.5 * n) + 28.0 * w1
    b = 26.0 + 132.0 * (0.45 * w1 + 0.55 * w2) * (0.6 + 0.4 * n)
    return clamp_u8(r), clamp_u8(g), clamp_u8(b)


SPECS = [
    ("cpet_wp_starry_night", "星夜.jpg", wp_starry_night),
    ("cpet_wp_aurora_peaks", "极光山脉.jpg", wp_aurora_peaks),
    ("cpet_wp_deep_space", "深空星海", wp_deep_space),
    ("cpet_wp_breathing_aurora", "呼吸极光", wp_breathing_aurora),
]


def main():
    h_path = OUT_DIR / "cpet_wallpapers.h"
    c_path = OUT_DIR / "cpet_wallpapers.c"

    h_src = """/**
 * @file cpet_wallpapers.h
 * @brief CyberPet OS 2.0 内置壁纸与示例 JPG 壁纸 RGB565 资源 (138x168, 3x缩放铺满 410x502)
 */
#ifndef CPET_WALLPAPERS_H
#define CPET_WALLPAPERS_H

#ifdef __cplusplus
extern "C" {
#endif

#include "lvgl.h"

#define CPET_WALLPAPER_ASSET_COUNT 4

extern const lv_img_dsc_t cpet_wp_starry_night;
extern const lv_img_dsc_t cpet_wp_aurora_peaks;
extern const lv_img_dsc_t cpet_wp_deep_space;
extern const lv_img_dsc_t cpet_wp_breathing_aurora;

const lv_img_dsc_t *cpet_wallpaper_get_dsc(uint8_t idx);
const char *cpet_wallpaper_get_title(uint8_t idx);
const char *cpet_wallpaper_get_sub(uint8_t idx);

#ifdef __cplusplus
}
#endif

#endif /* CPET_WALLPAPERS_H */
"""
    h_path.write_text(h_src, encoding="utf-8")

    c_blocks = [
        '/**',
        ' * @file cpet_wallpapers.c',
        ' * @brief Auto-generated by gen_wallpapers.py (138x168 RGB565 true-color)',
        ' */',
        '#include "cpet_wallpapers.h"',
        '',
    ]

    for sym, title, fn in SPECS:
        data = bytearray()
        for y in range(H):
            v = y / float(H - 1)
            for x in range(W):
                u = x / float(W - 1)
                r, g, b = fn(u, v)
                px = to_rgb565(r, g, b)
                data.append(px & 0xFF)
                data.append((px >> 8) & 0xFF)

        c_blocks.append(f"static LV_ATTRIBUTE_LARGE_CONST const uint8_t {sym}_map[] = {{")
        for i in range(0, len(data), 16):
            chunk = ", ".join(f"0x{b:02x}" for b in data[i : i + 16])
            c_blocks.append(f"    {chunk},")
        c_blocks.append("};")
        c_blocks.append("")
        c_blocks.append(f"const lv_img_dsc_t {sym} = {{")
        c_blocks.append("    .header.cf = LV_IMG_CF_TRUE_COLOR,")
        c_blocks.append("    .header.always_zero = 0,")
        c_blocks.append("    .header.reserved = 0,")
        c_blocks.append(f"    .header.w = {W},")
        c_blocks.append(f"    .header.h = {H},")
        c_blocks.append(f"    .data_size = {len(data)},")
        c_blocks.append(f"    .data = {sym}_map,")
        c_blocks.append("};")
        c_blocks.append("")

    c_blocks.append(
        """static const lv_img_dsc_t *const s_wp_dscs[CPET_WALLPAPER_ASSET_COUNT] = {
    &cpet_wp_starry_night,
    &cpet_wp_aurora_peaks,
    &cpet_wp_deep_space,
    &cpet_wp_breathing_aurora,
};

static const char *const s_wp_titles[CPET_WALLPAPER_ASSET_COUNT] = {
    "星夜.jpg",
    "极光山脉.jpg",
    "深空星海",
    "呼吸极光",
};

static const char *const s_wp_subs[CPET_WALLPAPER_ASSET_COUNT] = {
    "TF 卡 · JPG 410x502",
    "TF 卡 · JPG 410x502",
    "内置 · OLED 矢量",
    "内置 · 呼吸光效",
};

const lv_img_dsc_t *cpet_wallpaper_get_dsc(uint8_t idx)
{
    return s_wp_dscs[idx % CPET_WALLPAPER_ASSET_COUNT];
}

const char *cpet_wallpaper_get_title(uint8_t idx)
{
    return s_wp_titles[idx % CPET_WALLPAPER_ASSET_COUNT];
}

const char *cpet_wallpaper_get_sub(uint8_t idx)
{
    return s_wp_subs[idx % CPET_WALLPAPER_ASSET_COUNT];
}
"""
    )

    c_path.write_text("\n".join(c_blocks), encoding="utf-8")
    print(f"Generated {h_path} and {c_path} ({W}x{H} x {len(SPECS)} = {W*H*2*len(SPECS)/1024:.1f} KB)")


if __name__ == "__main__":
    main()
