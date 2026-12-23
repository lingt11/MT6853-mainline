#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""One blocking V4L2 read on arm64. Output tightly packed RAW10 to stdout."""
import argparse
import fcntl
import os
from pathlib import Path
import struct
import sys

def write_frame(output, frame):
    pending = memoryview(frame)
    while pending:
        n = output.write(pending)
        if n is None or n <= 0:
            raise OSError("Could not write complete RAW10 frame")
        pending = pending[n:]


parser = argparse.ArgumentParser()
parser.add_argument("sensor", choices=("main", "front"))
parser.add_argument("--live", action="store_true", help="allow a real image from a live node")
args = parser.parse_args()
name, w, h = ("GM1ST", 4000, 3000) if args.sensor == "main" else ("3L6", 4208, 3120)
card = "Cannon " + name + (" live" if args.live else " bars")
if sys.stdout.isatty():
    raise SystemExit("Redirect stdout to a private .raw file")
paths = []
for p in Path("/sys/class/video4linux").glob("video*/name"):
    try:
        node_name = p.read_text().strip()
    except FileNotFoundError:
        # An unrelated V4L2 device can disappear after glob's scan.
        continue
    if node_name == card:
        paths.append(p.parent.name)
if len(paths) != 1:
    raise SystemExit("Expected one node named " + card)
with open("/dev/" + paths[0], "rb", buffering=0) as camera:
    cap = bytearray(104)
    fcntl.ioctl(camera, 0x80685600, cap)  # VIDIOC_QUERYCAP
    if cap[16:48].split(b"\0")[0] != card.encode():
        raise SystemExit("Camera changed")
    fmt = bytearray(208)
    fmt[0] = 1
    fcntl.ioctl(camera, 0xc0d05604, fmt)  # VIDIOC_G_FMT
    code = b"pGAA" if args.live and name == "3L6" else b"pgAA"
    pitch = w * 5 // 4
    if struct.unpack_from("<II4sIII", fmt, 8) != (w, h, code, 1, pitch, pitch*h):
        raise SystemExit("Unexpected V4L2 format")
    frame = os.read(camera.fileno(), pitch*h)
    if len(frame) != pitch*h:
        raise SystemExit("Short read")

write_frame(sys.stdout.buffer, frame)
