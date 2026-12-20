#!/usr/bin/env python3
"""Decode little-endian packed CAMSV RAW10, one RGB sample per 2x2 BGGR cell."""
from pathlib import Path
import sys
from PIL import Image

raw = Path(sys.argv[1]).read_bytes()
if len(raw) != 2048 * 1224:
    raise SystemExit("Expected 1224 lines, pitch 2048")

def line(y):
    row = raw[y * 2048:y * 2048 + 2040]
    n = int.from_bytes(row, 'little')
    return [(n >> (10*x)) & 1023 for x in range(1632)]

rgb = bytearray()
zero = 0
for y in range(0, 1224, 2):
    a, b = line(y), line(y+1)
    zero += int(not any(a)) + int(not any(b))
    for x in range(0, 1632, 2):
        rgb.extend((b[x+1] >> 2, (b[x]+a[x+1]) >> 3, a[x] >> 2))
print("zero rows:", zero)
Image.frombytes("RGB", (816, 612), bytes(rgb)).save(sys.argv[2])
