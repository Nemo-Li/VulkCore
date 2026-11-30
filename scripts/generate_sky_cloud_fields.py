#!/usr/bin/env python3
"""Bake an original, tileable linear RGBA texture for the layered sky shader."""

import random
import struct
import zlib
from pathlib import Path


SIZE = 512
OUTPUT = Path(__file__).resolve().parents[1] / "assets/textures/sky_cloud_fields.png"


def value_noise(frequency, seed):
    width, height = frequency
    rng = random.Random(seed)
    lattice = [rng.random() for _ in range(width * height)]

    def axis_samples(cells):
        for pixel in range(SIZE):
            cell, fraction = divmod(pixel * cells, SIZE)
            t = fraction / SIZE
            yield cell, (cell + 1) % cells, t * t * (3 - 2 * t)

    columns = list(axis_samples(width))
    pixels = []
    for y0, y1, v in axis_samples(height):
        row0, row1 = y0 * width, y1 * width
        for x0, x1, u in columns:
            a, b = lattice[row0 + x0], lattice[row0 + x1]
            c, d = lattice[row1 + x0], lattice[row1 + x1]
            lower = a + (b - a) * u
            upper = c + (d - c) * u
            pixels.append(lower + (upper - lower) * v)
    return pixels


def fractal_noise(frequency, seed, weights):
    field = [0.0] * (SIZE * SIZE)
    total_weight = sum(weights)
    for octave, weight in enumerate(weights):
        noise = value_noise(tuple(cells << octave for cells in frequency), seed + 97 * octave)
        scale = weight / total_weight
        field = [a + scale * b for a, b in zip(field, noise)]
    return field


def wisp_field(frequency, seed):
    # Vary coverage over large areas, then break the clusters into smaller wisps.
    body = fractal_noise(frequency, seed, (1.0, 0.86, 0.54, 0.28, 0.16))
    coverage = fractal_noise((3, 4), seed + 23, (1.0, 0.35))
    filaments = fractal_noise((13, 35), seed + 51, (1.0, 0.58, 0.32))
    return [b + 0.56 * (c - 0.5) + 0.29 * (f - 0.5)
            for b, c, f in zip(body, coverage, filaments)]


def encode(value):
    return round(255 * min(1.0, max(0.0, value)))


def png_chunk(kind, data):
    contents = kind + data
    return struct.pack(">I", len(data)) + contents + struct.pack(">I", zlib.crc32(contents))


def main():
    # R and G hold independent shape fields. B and A are independent distortions.
    broad = wisp_field((9, 14), 54823)
    streak = wisp_field((10, 18), 25933)
    warp_x = fractal_noise((9, 8), 64213, (1, 0.60, 0.32, 0.14))
    warp_z = fractal_noise((8, 10), 72463, (1, 0.56, 0.36, 0.20))
    raw = bytearray()
    for y in range(SIZE):
        raw.append(0)
        for i in range(y * SIZE, (y + 1) * SIZE):
            raw.extend((encode(broad[i]), encode(streak[i]), encode(warp_x[i]), encode(warp_z[i])))
    header = struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0)
    OUTPUT.write_bytes(b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", header)
                       + png_chunk(b"IDAT", zlib.compress(raw, 9)) + png_chunk(b"IEND", b""))


if __name__ == "__main__":
    main()
