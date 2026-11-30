#!/usr/bin/env python3
"""Bake an original, tileable linear RGBA texture for the layered sky shader."""

import random
import struct
import zlib
from pathlib import Path


SIZE = 512
OUTPUT = Path(__file__).resolve().parents[1] / "assets/textures/sky_cloud_fields.png"


def value_noise(frequency, seed):
    rng = random.Random(seed)
    lattice = [rng.random() for _ in range(frequency * frequency)]
    samples = []
    for pixel in range(SIZE):
        cell, fraction = divmod(pixel * frequency, SIZE)
        t = fraction / SIZE
        samples.append((cell, (cell + 1) % frequency, t * t * (3 - 2 * t)))
    pixels = []
    for y0, y1, v in samples:
        row0, row1 = y0 * frequency, y1 * frequency
        for x0, x1, u in samples:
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
        noise = value_noise(frequency << octave, seed + 97 * octave)
        scale = weight / total_weight
        field = [a + scale * b for a, b in zip(field, noise)]
    return field


def cumulus_field(seed):
    rng = random.Random(seed)
    frequency = 8
    field = [0.34] * (SIZE * SIZE)
    for z in range(frequency):
        for x in range(frequency):
            if rng.random() < 0.37:
                continue
            anchor_x = (x + rng.uniform(0.25, 0.75)) * SIZE / frequency
            anchor_y = (z + rng.uniform(0.25, 0.75)) * SIZE / frequency
            size = rng.uniform(0.68, 1.30)
            for lobe in range(7):
                spread = 1.0 if lobe else 0.0
                center_x = anchor_x + rng.uniform(-22.0, 22.0) * size * spread
                center_y = anchor_y + rng.uniform(-15.0, 15.0) * size * spread
                radius = size * (rng.uniform(11.0, 22.0) if lobe else 24.0)
                radius_y = radius * rng.uniform(0.76, 1.05)
                for py in range(int(center_y - radius_y), int(center_y + radius_y) + 1):
                    row = (py % SIZE) * SIZE
                    dy2 = ((py - center_y) / radius_y) ** 2
                    for px in range(int(center_x - radius), int(center_x + radius) + 1):
                        distance2 = ((px - center_x) / radius) ** 2 + dy2
                        if distance2 < 1.0:
                            index = row + px % SIZE
                            density = 0.34 + 0.40 * (1.0 - distance2) ** 0.77
                            field[index] = max(field[index], density)
    breakup = fractal_noise(24, seed + 17, (1, 0.58, 0.27, 0.11))
    return [density + (noise - 0.5) * 0.34 for density, noise in zip(field, breakup)]


def encode(value):
    return round(255 * min(1.0, max(0.0, value)))


def png_chunk(kind, data):
    contents = kind + data
    return struct.pack(">I", len(data)) + contents + struct.pack(">I", zlib.crc32(contents))


def main():
    # R and G hold independent shape fields. B and A are independent distortions.
    broad = cumulus_field(54823)
    streak = fractal_noise(7, 25933, (1, 0.56, 0.34, 0.18))
    warp_x = fractal_noise(12, 64213, (1, 0.60, 0.32, 0.14))
    warp_z = fractal_noise(13, 72463, (1, 0.56, 0.36, 0.20))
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
