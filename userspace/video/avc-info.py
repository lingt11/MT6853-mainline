#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Read the nonfragmented fixed-rate AVC presets used by Cannon video sessions."""
from fractions import Fraction
from mmap import mmap, ACCESS_READ
from pathlib import Path
from struct import unpack_from, error
import sys


def children(data, wanted):
    pos = 0
    while pos < len(data):
        size, tag = unpack_from(">I4s", data, pos)
        if size < 8 or size > len(data) - pos:
            raise ValueError("invalid or unsupported box size")
        if tag == wanted:
            yield data[pos + 8:pos + size]
        pos += size


def one(data, tag):
    box, = children(data, tag)
    return box


def inspect(data, limit=300):
    moov = one(data, b"moov")
    if any(True for _ in children(moov, b"mvex")):
        raise ValueError("fragmented MP4")
    tracks = [one(t, b"mdia") for t in children(moov, b"trak")]
    mdia, = [m for m in tracks if one(m, b"hdlr")[8:12] == b"vide"]
    header = one(mdia, b"mdhd")
    if header[:1] not in (b"\0", b"\1"):
        raise ValueError("invalid media header")
    scale, = unpack_from(">I", header, 20 if header[0] else 12)
    table = one(one(mdia, b"minf"), b"stbl")
    desc = one(table, b"stsd")
    if unpack_from(">I", desc, 4)[0] != 1:
        raise ValueError("expected one sample description")
    video = one(desc[8:], b"avc1")
    width, height = unpack_from(">HH", video, 24)
    if (width, height) not in ((320,240), (1280,720), (1920,1080), (3840,2160)):
        raise ValueError("unsupported geometry")
    count, = unpack_from(">I", one(table, b"stsz"), 8)
    times = one(table, b"stts")
    entries, samples, delta = unpack_from(">III", times, 4)
    if not (1 <= count <= limit and len(times) == 16 and entries == 1
            and samples == count and delta and scale):
        raise ValueError(f"expected 1-{limit} samples at a fixed rate")
    fps = Fraction(scale, delta)
    if fps not in (24, 25, 30, 50, 60, Fraction(24000,1001),
                   Fraction(30000,1001), Fraction(60000,1001)):
        raise ValueError("unsupported frame rate")
    return height, count, f"{fps.denominator}/{fps.numerator}"


if __name__ == "__main__":
    try:
        with Path(sys.argv[1]).open("rb") as f, mmap(f.fileno(), 0, access=ACCESS_READ) as data:
            print(*inspect(data, 432000 if sys.argv[2:] == ["--play"] else 300))
    except (ValueError, OSError, error) as exc:
        sys.exit(f"Unsupported Cannon sample ({exc})")
