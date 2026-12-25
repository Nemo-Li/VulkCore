#!/usr/bin/env python3
"""Bake an original, tileable linear RGBA cumulus and wisp cloud field texture."""

import math
import struct
import zlib
from pathlib import Path


SIZE = 512
OUTPUT = Path(__file__).resolve().parents[1] / "assets/textures/sky_cloud_fields.png"


def hash32(x, y, seed):
    h = ((x * 374761393) ^ (y * 668265263) ^ seed) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    return (h ^ (h >> 16)) & 0xFFFFFFFF


def hash01(x, y, seed):
    return (hash32(x, y, seed) & 0x00FFFFFF) / 16777216.0


def value_noise(u, v, px, py, seed):
    x, y = u * px, v * py
    x0, y0 = math.floor(x), math.floor(y)
    fx, fy = x - x0, y - y0
    tx = fx * fx * (3.0 - 2.0 * fx)
    ty = fy * fy * (3.0 - 2.0 * fy)
    ix0, ix1 = x0 % px, (x0 + 1) % px
    iy0, iy1 = y0 % py, (y0 + 1) % py
    a = hash01(ix0, iy0, seed)
    b = hash01(ix1, iy0, seed)
    c = hash01(ix0, iy1, seed)
    d = hash01(ix1, iy1, seed)
    r0 = a + (b - a) * tx
    r1 = c + (d - c) * tx
    return r0 + (r1 - r0) * ty


def fbm(u, v, px, py, octaves, seed):
    total, amp, norm = 0.0, 1.0, 0.0
    for o in range(octaves):
        total += amp * value_noise(u, v, px << o, py << o, seed + o * 997)
        norm += amp
        amp *= 0.52
    return total / norm


def worley_inv(u, v, px, py, seed):
    x, y = u * px, v * py
    cx, cy = math.floor(x), math.floor(y)
    min_d2 = 1e9
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            gx, gy = (cx + dx) % px, (cy + dy) % py
            jx = 0.15 + 0.70 * hash01(gx, gy, seed)
            jy = 0.15 + 0.70 * hash01(gx, gy, seed ^ 0x517CC1B7)
            ddx = (cx + dx + jx) - x
            ddy = (cy + dy + jy) - y
            d2 = ddx * ddx + ddy * ddy
            if d2 < min_d2:
                min_d2 = d2
    return max(0.0, min(1.0, 1.0 - math.sqrt(min_d2) * 1.05))


def worley_fbm(u, v, px, py, octaves, seed):
    total, amp, norm = 0.0, 1.0, 0.0
    for o in range(octaves):
        total += amp * worley_inv(u, v, px << o, py << o, seed + o * 1301)
        norm += amp
        amp *= 0.50
    return total / norm


def encode(value):
    return round(255 * min(1.0, max(0.0, value)))


def png_chunk(kind, data):
    contents = kind + data
    return struct.pack(">I", len(data)) + contents + struct.pack(">I", zlib.crc32(contents))


def main():
    raw = bytearray()
    for y in range(SIZE):
        raw.append(0)
        v = (y + 0.5) / SIZE
        for x in range(SIZE):
            u = (x + 0.5) / SIZE
            cumulus = fbm(u, v, 4, 4, 4, 54823) * 0.56 + worley_fbm(u, v, 5, 5, 3, 25933) * 0.44
            detail = worley_fbm(u, v, 10, 10, 3, 72463) * 0.58 + fbm(u, v, 10, 10, 3, 91813) * 0.42
            wx = (fbm(u, v, 4, 4, 2, 13371) - 0.5) * 0.08
            wy = (fbm(u, v, 4, 4, 2, 42917) - 0.5) * 0.06
            wisps = (
                fbm(u + wx, v + wy, 5, 8, 4, 64213) * 0.65
                + worley_fbm(u + wx, v + wy, 7, 10, 2, 81197) * 0.35
            )
            coverage = fbm(u, v, 2, 2, 3, 31415)
            raw.extend((encode(cumulus), encode(detail), encode(wisps), encode(coverage)))
    header = struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0)
    OUTPUT.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + png_chunk(b"IHDR", header)
        + png_chunk(b"IDAT", zlib.compress(raw, 9))
        + png_chunk(b"IEND", b"")
    )


if __name__ == "__main__":
    main()
