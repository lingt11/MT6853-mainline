#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the two idle Cannon M2M nodes. Do not open other video devices."""
from contextlib import ExitStack
import errno
import fcntl
from pathlib import Path
import struct

base = Path("/sys/class/video4linux")
names = {"Cannon H264 Encoder": ("cannon-venc", b"NV12", b"H264"),
         "Cannon H264 Decoder": ("cannon-vdec", b"H264", b"NV12")}


def reject(dev, op, arg):
    try:
        fcntl.ioctl(dev, op, arg)
    except OSError as e:
        if e.errno == errno.EAGAIN:
            return
        raise
    raise RuntimeError("idle node accepted a stream operation")


def main():
    if Path("/sys/module/cannon_vcu_caps").exists():
        raise RuntimeError("backend still present")
    with ExitStack() as stack:
        for card, (driver, source, dest) in names.items():
            node, = [p.parent for p in base.glob("video*/name") if p.read_text().strip() == card]
            path = Path("/dev") / node.name
            dev = stack.enter_context(path.open("r+b", buffering=0))
            cap = bytearray(104)
            fcntl.ioctl(dev, 0x80685600, cap)
            if cap[:16].split(b"\0")[0].decode() != driver:
                raise RuntimeError("wrong V4L2 driver")
            for kind, fourcc in ((2, source), (1, dest)):
                fmt = bytearray(struct.pack("=II56x", 0, kind))
                fcntl.ioctl(dev, 0xc0405602, fmt)
                if fmt[44:48] != fourcc:
                    raise RuntimeError("wrong direction")
                for i, size in enumerate(((320, 240), (1280, 720), (1920, 1080), (3840, 2160))):
                    frame = bytearray(struct.pack("=I4s36x", i, fourcc))
                    fcntl.ioctl(dev, 0xc02c564a, frame)
                    if driver == "cannon-vdec":
                        if struct.unpack_from("=7I", frame, 8) != (3, 320, 3840, 2, 240, 2160, 2):
                            raise RuntimeError("wrong decoder dimensions")
                        break
                    if struct.unpack_from("=III", frame, 8) != (1, *size):
                        raise RuntimeError("wrong preset")
                reject(dev, 0xc0d05605, struct.pack("=I4xII4sI184x", kind, 320, 240, fourcc, 1))
                reject(dev, 0xc0145608, struct.pack("=III8x", 2, kind, 1))
            print(f"{path} {driver} {source.decode()} -> {dest.decode()} idle OK")


if __name__ == "__main__":
    main()
