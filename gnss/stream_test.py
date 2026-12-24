#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""One bounded Cannon firmware transfer and receive-only stream test."""
from collections import Counter
import hashlib
import os
from pathlib import Path
import select
import subprocess
import sys

from bootdsp import END, decode, device, frame

MNL = 'a0cfb5c2d0920aadce11d43d91832d9143575a0d4b682ac44a302ad5d7986ffa'


def packets(fd):
    buf = bytearray()
    while True:
        while END not in buf:
            if len(buf) > 8192 or not select.select([fd], [], [], 2)[0]:
                raise TimeoutError('BootDSP packet timeout or overflow')
            chunk = os.read(fd, 4096)
            if not chunk:
                raise EOFError('transport closed')
            buf.extend(chunk)
        end = buf.index(END) + 2
        wire = bytes(buf[:end])
        del buf[:end]
        yield wire, decode(wire)


def run(proc, name):
    tx = packets(proc.stdout.fileno())
    wire, _ = next(tx)
    if wire != frame:
        raise ValueError('unexpected MNL initialization')
    with open('/dev/' + name, 'r+b', buffering=0) as dev:
        rx = packets(dev.fileno())
        for seq in range(53):
            index = seq.to_bytes(2, 'little')
            if seq:
                wire, payload = next(tx)
                size = 704 if seq in (6, 7, 8, 9, 16, 17) else 1404
                if len(payload) != (1130 if seq == 52 else size) or payload[:4] != b'\x0c\xfe' + index:
                    raise ValueError('unexpected fragment', seq)
            if dev.write(wire) != len(wire):
                raise IOError('short write', seq)
            reply, ack = next(rx)
            tag = b'\x32\xfe' if seq else b'\x31\xfe'
            if ack[:4] != tag + index or len(ack) != (4 if seq else 12):
                raise ValueError('unexpected acknowledgement', seq)
            proc.stdin.write(reply)
            proc.stdin.flush()
        print('52 firmware fragments acknowledged')
        wire, command = next(tx)
        if command != bytes.fromhex('05fe3200000100'):
            raise ValueError('unexpected post-load command')
        if dev.write(wire) != len(wire):
            raise IOError('short command write')
        counts = Counter()
        for _ in range(36):
            wire, payload = next(rx)
            counts[payload[:2].hex()] += 1
            proc.stdin.write(wire)
            proc.stdin.flush()
        print('DSP frame counts', dict(counts))


if __name__ == '__main__':
    lab = Path(sys.argv[1]).resolve(strict=True)
    if hashlib.sha256((lab / 'libmnl.so').read_bytes()).hexdigest() != MNL:
        raise SystemExit('unexpected MNL build')
    name = device()
    args = ['systemd-run', '-q', '--wait', '--pipe', '-p', f'RootDirectory={lab}']
    for option in ('PrivateNetwork=yes PrivateDevices=yes NoNewPrivileges=yes User=nobody '
                   'LimitCORE=0 RuntimeMaxSec=25 MemoryMax=150M TasksMax=32 CapabilityBoundingSet= '
                   'Environment=LD_LIBRARY_PATH=/ ProtectSystem=strict').split():
        args.extend(['-p', option])
    with subprocess.Popen(args + ['/linker64', '/bridge'], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE) as child:
        run(child, name)
        child.stdin.close()
        if child.wait(timeout=4):
            raise SystemExit('MNL adapter failed')
