#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check Cannon legacy boot ramdisk against the intended charge and camera builds."""
import argparse
import gzip
import re
import struct
from pathlib import Path


def entries(image):
    if image[:8] != b"ANDROID!" or len(image) < 2048:
        raise ValueError("expected legacy Android boot image")
    kernel, _, size, _, _, _, _, page = struct.unpack_from("<8I", image, 8)
    if page != 2048 or not kernel or not size:
        raise ValueError("unexpected Cannon boot layout")
    start = page + (kernel + page - 1) // page * page
    if start + size > len(image):
        raise ValueError("truncated ramdisk")
    data = gzip.decompress(image[start:start + size])
    pos = 0
    while True:
        header = data[pos:pos + 110]
        if len(header) != 110 or header[:6] != b"070701":
            raise ValueError("expected newc archive")
        length = int(header[54:62], 16)
        namesize = int(header[94:102], 16)
        pos += 110
        name = data[pos:pos + namesize]
        if not name.endswith(b"\0") or b"\0" in name[:-1]:
            raise ValueError("invalid archive name")
        pos = (pos + namesize + 3) & ~3
        if pos + length > len(data):
            raise ValueError("truncated archive")
        if name == b"TRAILER!!!\0":
            if length or any(data[pos:]):
                raise ValueError("unexpected data after trailer")
            return
        yield name[:-1].decode(), data[pos:pos + length]
        pos = (pos + length + 3) & ~3


def check(image, charge, camera):
    expected = {"wifi13/cannon_charge.ko": charge,
                "camera/cannon-dual-id.ko": camera}
    tree = None
    for path, body in entries(image):
        if path.split("/")[-1] not in ("cannon_charge.ko", "cannon-dual-id.ko"):
            continue
        if re.fullmatch(r"modules/lib/modules/[^/]+/extra/cannon_charge[.]ko", path) and tree is None:
            tree = path
            expected[path] = charge
        if not body or expected.pop(path, None) != body:
            raise ValueError("unexpected, duplicate or stale module: " + path)
    if expected or not tree:
        raise ValueError("missing required charge or camera module")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("boot", "charge", "camera"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    try:
        check(args.boot.read_bytes(), args.charge.read_bytes(), args.camera.read_bytes())
    except (ValueError, OSError, EOFError) as error:
        parser.error(str(error))
    print("Both charger copies and dual camera module match.")
