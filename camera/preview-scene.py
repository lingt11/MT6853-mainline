#!/usr/bin/env python3
"""Diagnostic 2x2 BGGR preview, fixed black level and approximate gray world."""
from pathlib import Path
from PIL import Image, ImageFilter
import sys

raw = Path(sys.argv[1]).read_bytes()
if len(raw) != 2048 * 1224:
    raise SystemExit("Expected 1224 rows of 2048 bytes")


def row(y):
    data = raw[y*2048:y*2048+2040]
    pixels = []
    for x in range(0, len(data), 5):
        v = int.from_bytes(data[x:x+5], 'little')
        pixels.extend((v >> shift) & 1023 for shift in (0, 10, 20, 30))
    return pixels


sums = [0, 0, 0]
for y in range(0, 1224, 2):
    a, b = row(y), row(y+1)
    sums[0] += sum(b[1::2])
    sums[1] += (sum(a[1::2]) + sum(b[::2])) / 2
    sums[2] += sum(a[::2])
means = [s / (816 * 612) for s in sums]
print("RAW10 channel means:", means)
gains = [0.28 / max(1, m - 64) for m in means]
tables = [bytes(round(255 * min(1, max(0, v-64)*g)**(1/2.2))
                for v in range(1024)) for g in gains]
rgb = bytearray()
for y in range(0, 1224, 2):
    a, b = row(y), row(y+1)
    for x in range(0, 1632, 2):
        rgb.extend((tables[0][b[x+1]], tables[1][(a[x+1]+b[x])//2], tables[2][a[x]]))
Image.frombytes("RGB", (816, 612), bytes(rgb)).filter(ImageFilter.GaussianBlur(1.3)).save(sys.argv[2])
