#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Test the single-plane H264 -> NV12 node with trusted progressive AVC samples (LP64)."""
from contextlib import ExitStack
from fcntl import ioctl
from hashlib import sha256
from mmap import mmap, ACCESS_READ
from struct import pack, pack_into, unpack_from
from fractions import Fraction
import os
import runpy
import socket
import subprocess
import pwd
import re
from pathlib import Path
import sys
import time

CAPTURE, OUTPUT, MMAP = 1, 2, 1
S_FMT, REQBUFS, QUERYBUF = 0xc0d05605, 0xc0145608, 0xc0585609
QBUF, DQBUF, STREAMON, STREAMOFF = 0xc058560f, 0xc0585611, 0x40045612, 0x40045613
ERROR = 0x40
AUD = bytes.fromhex("0000000109")


def packets(data, count):
    start = 0
    for _ in range(count):
        if data[start:start + len(AUD)] != AUD:
            raise ValueError("missing Cannon access unit")
        end = data.find(AUD, start + len(AUD))
        if end == -1:
            end = len(data)
        yield start, end
        start = end


def buffer(kind, index=0):
    b = bytearray(88)
    pack_into("=II", b, 0, index, kind)
    pack_into("=I", b, 60, MMAP)
    return b


def allocate(stack, dev, kind, fourcc, w, h, depth):
    fmt = bytearray(208)
    pack_into("=I4xII4sI", fmt, 0, kind, w, h, fourcc, 1)
    ioctl(dev, S_FMT, fmt)
    if unpack_from("=II4s", fmt, 8) != (w, h, fourcc):
        raise ValueError("wrong format")
    stride, size = unpack_from("=II", fmt, 24)
    if kind == CAPTURE and (stride != w or size != w * h * 3 // 2):
        raise ValueError("expected tightly packed NV12")
    req = bytearray(pack("=III8x", depth, kind, MMAP))
    ioctl(dev, REQBUFS, req)
    if unpack_from("=I", req)[0] < depth:
        raise ValueError("insufficient queue depth")
    buffers = []
    for i in range(depth):
        b = buffer(kind, i)
        ioctl(dev, QUERYBUF, b)
        offset, length = unpack_from("=I4xI", b, 64)
        if length < size:
            raise ValueError("short mmap buffer")
        if kind == CAPTURE and live:
            # VIDIOC_EXPBUF, single-plane NV12. Keep fd until STREAMOFF.
            export = bytearray(pack("=IIIIi44x", kind, i, 0, os.O_CLOEXEC, -1))
            ioctl(dev, 0xc0405610, export)
            fd = unpack_from("=i", export, 16)[0]
            stack.callback(os.close, fd)
            view = None if direct and not verify else stack.enter_context(
                mmap(fd, length, access=ACCESS_READ))
            buffers.append((fd, view))
        else:
            buffers.append(stack.enter_context(mmap(dev.fileno(), length, offset=offset)))
    return buffers


def start_display(stack, w, h, count):
    uid = int(os.environ["CANNON_UID"])
    name = os.environ["CANNON_WAYLAND"]
    runtime = f"/run/user/{uid}"
    endpoint = Path(runtime) / name
    if (uid <= 0 or not re.fullmatch(r"wayland-[0-9]+", name) or
            not endpoint.is_socket() or endpoint.stat().st_uid != uid):
        raise ValueError("invalid display")
    step = Fraction(os.environ["TIMEBASE"])
    local, peer = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    stack.enter_context(local)
    local.settimeout(8)
    with peer, open("cannon-display", "rb") as binary:
        fd = binary.fileno()
        args = [f"/proc/self/fd/{fd}", *map(str, (w, h, count, step.numerator, step.denominator))]
        child = subprocess.Popen(args, pass_fds=(fd,), stdin=peer, stdout=subprocess.DEVNULL,
                                 cwd="/", user=uid, group=pwd.getpwuid(uid).pw_gid,
                                 extra_groups=[], env={"WAYLAND_DISPLAY": name, "XDG_RUNTIME_DIR": runtime})
    def finish():
        local.close()
        try:
            child.wait(timeout=2)
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait()
    stack.callback(finish)
    return local, child


def write_all(data):
    with memoryview(data) as buf:
        sent = 0
        while sent < len(buf):
            sent += os.write(3, buf[sent:])


def decode(stack, dev, data, w, h, count):
    if live:
        starts = []
        parser = runpy.run_path(str(Path(__file__).with_name("avc-count.py")))
        parser["count_pictures"](data, count, starts)
        offsets = [a for a, _ in starts] + [len(data)]
        units = list(zip(offsets, offsets[1:]))
        types = [t for _, t in starts]
    else:
        units = list(packets(data, count))
        types = [data[a+5] for a, _ in units]
    # Each B run precedes its future anchor in display order.
    display = []
    for n, kind in enumerate(types):
        if kind == 0x50:
            continue
        k = n + 1
        while k < count and types[k] == 0x50:
            display.append(k)
            k += 1
        display.append(n)
    if len(display) != count:
        raise ValueError("orphan B frame")
    pts = [0] * count
    for position, coded in enumerate(display):
        pts[coded] = position
    interval = Fraction(os.environ["TIMEBASE"]) * 1000000 if live else 33333

    def timestamp(n):
        return divmod(1000000 + int(interval * n), 1000000)

    depth = min(count, 4 if 0x50 in types else 3)
    src = allocate(stack, dev, OUTPUT, b"H264", w, h, depth)
    dst = allocate(stack, dev, CAPTURE, b"NV12", w, h, depth + int(direct))
    if direct:
        display_socket, child = start_display(stack, w, h, count)
        spare = depth

    def queue(n, si, di):
        start, end = units[n]
        length = end - start
        if length > len(src[si]):
            raise ValueError("oversize input")
        src[si][:length] = memoryview(data)[start:end]
        b = buffer(OUTPUT, si)
        pack_into("=I", b, 8, length)
        pack_into("=qq", b, 24, *timestamp(pts[n]))
        ioctl(dev, QBUF, buffer(CAPTURE, di))
        ioctl(dev, QBUF, b)

    def dequeue(kind, n):
        b = buffer(kind)
        ioctl(dev, DQBUF, b)
        index, _, used, flags = unpack_from("=IIII", b)
        if flags & ERROR or unpack_from("=I", b, 56)[0] != n:
            raise ValueError(f"queue {kind} frame {n} flags {flags:#x}")
        if kind == CAPTURE:
            expected = {0x10: 0x08, 0x30: 0x10, 0x50: 0x20}[types[display[n]]]
            if flags & 0x38 != expected:
                raise ValueError(f"wrong picture type at {n}: {flags:#x}")
            if unpack_from("=qq", b, 24) != timestamp(n):
                raise ValueError(f"timestamp mismatch at {n}")
            if used != w * h * 3 // 2:
                raise ValueError(f"short NV12 frame {n}: {used}")
        return index, used

    for i in range(depth):
        queue(i, i, i)
    start = time.monotonic()
    for kind in (CAPTURE, OUTPUT):
        ioctl(dev, STREAMON, pack("=I", kind))
        stack.callback(ioctl, dev, STREAMOFF, pack("=I", kind))
    for i in range(count):
        di, size = dequeue(CAPTURE, i)
        if i == 0:
            first = time.monotonic()
        last = time.monotonic()
        si, _ = dequeue(OUTPUT, i)
        if live:
            fd, view = dst[di]
            if view is not None:
                # No CPU access or cache maintenance in direct playback mode.
                ioctl(fd, 0x40086200, pack("=Q", 1))
                try:
                    with memoryview(view)[:size] as frame:
                        if verify:
                            print(sha256(frame).hexdigest())
                        if y4m:
                            if i == 0:
                                dt = Fraction(os.environ["TIMEBASE"])
                                hdr = f"YUV4MPEG2 W{w} H{h} F{dt.denominator}:{dt.numerator} Ip A0:0 C420mpeg2\n"
                                write_all(hdr.encode())
                            write_all(b"FRAME\n")
                            write_all(frame[:w*h])
                            uv = bytes(frame[w*h:])
                            write_all(uv[::2])
                            write_all(uv[1::2])
                        elif not direct:
                            write_all(frame)
                finally:
                    ioctl(fd, 0x40086200, pack("=Q", 5))
            if direct:
                socket.send_fds(display_socket, [b"F"], [fd])
                if display_socket.recv(1) != b"K":
                    raise RuntimeError("Wayland import or release failed")
                di, spare = spare, di
        else:
            print(sha256(memoryview(dst[di])[:size]).hexdigest())
        if i + depth < count:
            queue(i + depth, si, di)
    if direct and (display_socket.recv(1) != b"K" or child.wait(timeout=3)):
        raise RuntimeError("Wayland final release failed")
    elapsed = time.monotonic() - start
    if count > 1:
        print(f"First NV12 after {(first-start)*1000:.2f} ms, "
              f"{count-1} intervals at {(count-1)/(last-first):.2f} fps", file=sys.stderr)
    if not verify:
        print(f"delivered={count}")
    mode = "SHA256" if verify else "playback"
    print(f"V4L2 {count} frames ({mode}): {elapsed:.3f}s {count/elapsed:.2f} fps",
          file=sys.stderr)


direct = os.environ.get("CANNON_STREAM") == "2"
y4m = os.environ.get("CANNON_STREAM") == "3"
avpipe = os.environ.get("CANNON_STREAM") == "4"
live = direct or y4m or avpipe or os.environ.get("CANNON_STREAM") == "1"
verify = not (direct or y4m or avpipe) or os.environ.get("CANNON_VERIFY", "1") != "0"


if __name__ == "__main__":
    _, node, path, width, height, frames = sys.argv
    with ExitStack() as stack:
        device = stack.enter_context(open(node, "r+b", buffering=0))
        stream = stack.enter_context(open(path, "rb"))
        payload = stack.enter_context(mmap(stream.fileno(), 0, access=ACCESS_READ))
        decode(stack, device, payload, int(width), int(height), int(frames))
