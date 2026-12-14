#!/usr/bin/env python3
"""Generate the Udon Wubi86 (乌冬五笔86) multi-resolution ICO and PNG logo."""

from __future__ import annotations

import math
import os
import struct
import zlib


def make_png(width: int, height: int, rgba: bytes) -> bytes:
    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)
        raw.extend(rgba[y * stride : (y + 1) * stride])

    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), 9)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")


def blend(dst: list[float], r: float, g: float, b: float, a: float) -> None:
    if a <= 0.0:
        return
    inv = 1.0 - a
    dst[0] = dst[0] * inv + r * a
    dst[1] = dst[1] * inv + g * a
    dst[2] = dst[2] * inv + b * a
    dst[3] = dst[3] + a * (1.0 - dst[3])


def smoothstep(edge0: float, edge1: float, x: float) -> float:
    t = max(0.0, min(1.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


def sd_rounded_rect(px: float, py: float, cx: float, cy: float, hw: float, hh: float, rad: float) -> float:
    qx = abs(px - cx) - hw + rad
    qy = abs(py - cy) - hh + rad
    dx = max(qx, 0.0)
    dy = max(qy, 0.0)
    return math.hypot(dx, dy) + min(max(qx, qy), 0.0) - rad


def dist_to_segment(px: float, py: float, x1: float, y1: float, x2: float, y2: float) -> float:
    vx, vy = x2 - x1, y2 - y1
    wx, wy = px - x1, py - y1
    c1 = vx * wx + vy * wy
    if c1 <= 0.0:
        return math.hypot(px - x1, py - y1)
    c2 = vx * vx + vy * vy
    if c2 <= c1:
        return math.hypot(px - x2, py - y2)
    b = c1 / c2
    return math.hypot(px - (x1 + b * vx), py - (y1 + b * vy))


def sample_pixel(nx: float, ny: float) -> tuple[int, int, int, int]:
    """Sample normalized [0, 1] x [0, 1] logo with smooth analytical SDF edges."""
    col = [0.0, 0.0, 0.0, 0.0]

    # 1. Rounded squircle tile with Win11 Fluent Cobalt gradient
    d_tile = sd_rounded_rect(nx, ny, 0.5, 0.5, 0.45, 0.45, 0.21)
    a_tile = 1.0 - smoothstep(-0.008, 0.008, d_tile)
    if a_tile <= 0.001:
        return (0, 0, 0, 0)

    t = max(0.0, min(1.0, 0.35 * nx + 0.65 * ny))
    r_bg = (58.0 + (24.0 - 58.0) * t) / 255.0
    g_bg = (132.0 + (78.0 - 132.0) * t) / 255.0
    b_bg = (250.0 + (216.0 - 250.0) * t) / 255.0
    # Subtle top specular glow
    glow = max(0.0, 1.0 - math.hypot(nx - 0.35, ny - 0.20) * 1.45) * 0.16
    blend(col, min(1.0, r_bg + glow), min(1.0, g_bg + glow), min(1.0, b_bg + glow * 0.5), a_tile)

    # Subtle inner border ring
    d_ring = abs(d_tile + 0.012) - 0.006
    a_ring = (1.0 - smoothstep(-0.005, 0.005, d_ring)) * 0.28 * a_tile
    blend(col, 1.0, 1.0, 1.0, a_ring)

    # 2. Warm amber/cream udon noodle waves rising out of the bowl
    # Wave 1 & Wave 2 (sinusoidal noodle strands above rim y=0.52)
    for idx, (y_base, amp, phase, width) in enumerate([
        (0.39, 0.032, 0.0, 0.026),
        (0.455, 0.028, 1.8, 0.024),
    ]):
        if 0.26 <= nx <= 0.74:
            wy = y_base + amp * math.sin((nx - 0.26) / 0.48 * math.pi * 2.2 + phase)
            d_wave = abs(ny - wy) - width
            # Fade ends smoothly inside the rim
            end_mask = smoothstep(0.25, 0.31, nx) * (1.0 - smoothstep(0.69, 0.75, nx))
            a_wave = (1.0 - smoothstep(-0.007, 0.007, d_wave)) * end_mask
            if idx == 0:
                blend(col, 1.0, 0.84, 0.45, a_wave)
            else:
                blend(col, 1.0, 0.93, 0.74, a_wave)

    # Subtle rising steam curls (left & right)
    for sx, sy0, sy1 in [(0.38, 0.21, 0.30), (0.51, 0.17, 0.28), (0.63, 0.22, 0.31)]:
        d_s = dist_to_segment(nx, ny, sx, sy0, sx + 0.015 * math.sin(ny * 20.0), sy1) - 0.012
        a_s = (1.0 - smoothstep(-0.008, 0.008, d_s)) * 0.65
        blend(col, 1.0, 1.0, 1.0, a_s)

    # 3. Crisp white Udon bowl (semi-circle / rounded bottom cup + foot)
    # Bowl body: inside circle centered at (0.50, 0.49) radius 0.28, clamped to ny >= 0.51
    d_circle = math.hypot(nx - 0.50, ny - 0.49) - 0.275
    d_top_cut = 0.515 - ny
    d_bowl = max(d_circle, d_top_cut)
    # Rim pill at top of bowl
    d_rim = sd_rounded_rect(nx, ny, 0.50, 0.515, 0.29, 0.022, 0.020)
    # Bowl foot base
    d_foot = sd_rounded_rect(nx, ny, 0.50, 0.768, 0.115, 0.024, 0.016)
    d_final_bowl = min(d_bowl, d_rim, d_foot)
    a_bowl = 1.0 - smoothstep(-0.007, 0.007, d_final_bowl)
    # Subtle soft shading toward lower-right of the bowl
    shade = 1.0 - smoothstep(0.52, 0.78, ny) * 0.08
    blend(col, 0.98 * shade, 0.99 * shade, 1.0, a_bowl)

    # 4. Accent cobalt band on bowl front for visual contrast
    if a_bowl > 0.01:
        d_band = abs(ny - 0.585) - 0.015
        a_band = (1.0 - smoothstep(-0.005, 0.005, d_band)) * a_bowl * 0.85
        blend(col, 0.18, 0.43, 0.92, a_band)

    return (
        int(max(0, min(255, round(col[0] * 255.0)))),
        int(max(0, min(255, round(col[1] * 255.0)))),
        int(max(0, min(255, round(col[2] * 255.0)))),
        int(max(0, min(255, round(col[3] * 255.0)))),
    )


def render_png(size: int) -> bytes:
    rgba = bytearray(size * size * 4)
    # 2x2 supersampling for crisp anti-aliased edges at small sizes (16/24/32)
    offsets = (0.25, 0.75)
    idx = 0
    for y in range(size):
        for x in range(size):
            sr = sg = sb = sa = 0
            for oy in offsets:
                for ox in offsets:
                    r, g, b, a = sample_pixel((x + ox) / size, (y + oy) / size)
                    sr += r
                    sg += g
                    sb += b
                    sa += a
            rgba[idx] = sr // 4
            rgba[idx + 1] = sg // 4
            rgba[idx + 2] = sb // 4
            rgba[idx + 3] = sa // 4
            idx += 4
    return make_png(size, size, bytes(rgba))


def write_ico(out_path: str, sizes: list[int]) -> None:
    images = [(sz, render_png(sz)) for sz in sizes]
    header = struct.pack("<HHH", 0, 1, len(images))
    offset = 6 + 16 * len(images)
    entries = bytearray()
    payload = bytearray()
    for sz, png_bytes in images:
        w = 0 if sz >= 256 else sz
        h = 0 if sz >= 256 else sz
        entries.extend(struct.pack("<BBBBHHII", w, h, 0, 0, 1, 32, len(png_bytes), offset))
        payload.extend(png_bytes)
        offset += len(png_bytes)

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(header)
        f.write(entries)
        f.write(payload)


def main() -> None:
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    assets_dir = os.path.join(root, "assets")
    os.makedirs(assets_dir, exist_ok=True)

    ico_path = os.path.join(assets_dir, "udon.ico")
    png_path = os.path.join(assets_dir, "udon_256.png")

    write_ico(ico_path, [16, 24, 32, 48, 64, 128, 256])
    with open(png_path, "wb") as f:
        f.write(render_png(256))

    print(f"Generated {ico_path} ({os.path.getsize(ico_path)} bytes) & {png_path} ({os.path.getsize(png_path)} bytes)")


if __name__ == "__main__":
    main()
