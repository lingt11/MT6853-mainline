#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Cannon DSP loader, navigation relay and optional NMEA terminal."""
from collections import Counter
import hashlib
import os
from pathlib import Path
import select
import subprocess

import fcntl
import re

START = b'\xaa\xf0'
END = b'\xaa\x0f'


def decode(wire):
    if not wire.startswith(START) or not wire.endswith(END):
        raise ValueError('invalid delimiters')
    raw = bytearray()
    it = iter(wire[2:-2])
    for c in it:
        if c == 0xaa:
            raise ValueError('unescaped delimiter')
        if c == 0xde:
            c = {0xdf: 0xaa, 0xe0: 0xde}.get(next(it, None))
            if c is None:
                raise ValueError('bad escape')
        raw.append(c)
    if len(raw) < 6 or (int.from_bytes(raw[:2], 'little') & 0xfff) != len(raw)-2:
        raise ValueError('invalid length')
    if sum(raw[:-2]) & 0xffff != int.from_bytes(raw[-2:], 'little'):
        raise ValueError('invalid checksum')
    return bytes(raw[2:-2])


def device():
    with open('/dev/stpwmt', 'rb', buffering=0) as wmt:
        ids = tuple(fcntl.ioctl(wmt, 0x8004a00c, n) for n in range(4))
    if ids != (0x6853, 0x8a00, 0x8a00, 0x10090000):
        raise SystemExit('Unexpected WMT hardware')
    name = Path('/sys/module/cannon_wmt_gnss/parameters/registered_node').read_text().strip()
    if not re.fullmatch('gnss[0-9]+', name):
        raise SystemExit('No Cannon GNSS node')
    return name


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


def run(proc, name, seconds, out):
    tx = packets(proc.stdout.fileno())
    wire, _ = next(tx)
    if hashlib.sha256(wire).hexdigest() != '33d7d14d709c1f87ab4af4ef0d5e3828b28e668ea514f35e13b44f963abb5fba':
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
        navigate(dev, proc, seconds, out)


import re
import time
from functools import reduce
from operator import xor


def navigate(dev, proc, seconds, out):
    counts = Counter()
    buffers = {f: bytearray() for f in (dev, proc.stdout, proc.stderr)}
    if out is not None:
        watch = select.poll()
        watch.register(out,select.POLLOUT)
    end = time.monotonic() + seconds if seconds else float('inf')
    report = time.monotonic() + 10
    sats = used = valid = 0
    last_rx=time.monotonic()
    while time.monotonic() < end:
        if time.monotonic()-last_rx>12: raise TimeoutError("DSP stalled")
        ready = select.select(list(buffers), [], [], 3)[0]
        if not ready:
            raise TimeoutError('no GNSS activity')
        for f in ready:
            chunk = os.read(f.fileno(), 8192)
            if not chunk:
                raise EOFError('bridge stopped')
            buf = buffers[f]
            buf.extend(chunk)
            delim = b'\n' if f is proc.stderr else END
            while delim in buf:
                n = buf.index(delim)+len(delim)
                wire = bytes(buf[:n])
                del buf[:n]
                if f is proc.stderr:
                    m = re.fullmatch(rb'\$(G[A-Z]{4},[ -~]{0,120})\*([a-fA-F0-9]{2})\n',wire)
                    if not m:
                        continue
                    if reduce(xor,m[1],0)!=int(m[2],16):
                        counts['invalid']+=1
                        continue
                    fields=m[1].decode().split(',')
                    kind=fields[0][2:]
                    counts[kind]+=1
                    if kind=='GSV' and len(fields)>3 and fields[3].isdigit():
                        sats=max(sats,int(fields[3]))
                    if kind=="GSV":
                        for sn in fields[7::4]:
                            if sn.isdigit():
                                counts['peak_cn0']=max(counts['peak_cn0'],int(sn))
                    if kind=='GGA'  and len(fields)>7 and fields[7].isdigit():
                        used=max(used,int(fields[7]))
                        if fields[6] in ('1','2','4','5') and fields[2] and fields[4]:
                            valid+=1
                    if kind=='RMC' and len(fields)>6 and fields[2]=='A' and fields[3] and fields[5]:
                        counts['active']+=1
                    if out is not None and watch.poll(0)==[(out,select.POLLOUT)]:
                        try:
                            os.write(out,wire[:-1]+b'\r\n')
                        except BlockingIOError:
                            counts['drops']+=1
                    continue
                p=decode(wire)
                if f is dev:
                    last_rx=time.monotonic()
                    proc.stdin.write(wire)
                    proc.stdin.flush()
                else:
                    allowed={0:{6},1:{20},3:{4,104},4:{34},5:{4,7,11},8:{4,6},16:{27},17:{13},28:{2}}
                    if p[1]==254 and len(p) in allowed.get(p[0],set()):
                        if dev.write(wire)!=len(wire): raise IOError('short nav write')
                    else:
                        counts['filtered-'+p[:2].hex()+'-'+str(len(p))]+=1
            if len(buf)>16384: raise ValueError('oversize packet')
        if time.monotonic()>=report:
            print('visible',sats,'used',used,'gga_fix',valid,dict(counts),flush=True)
            report=time.monotonic()+20
    print('visible',sats,'used',used,'gga_fix',valid,dict(counts),flush=True)


if __name__ == '__main__':
    import argparse
    import tty
    import signal
    parser=argparse.ArgumentParser()
    parser.add_argument('lab',type=Path)
    parser.add_argument('--seconds',type=int,default=10)
    parser.add_argument('--tty',type=Path)
    options=parser.parse_args()
    lab=options.lab.resolve(strict=True)
    if options.seconds<0 or (not options.seconds and not options.tty):
        parser.error('use --tty for continuous mode')
    if hashlib.sha256((lab / 'libmnl.so').read_bytes()).hexdigest() != MNL:
        raise SystemExit('unexpected MNL build')
    name = device()
    args = ['systemd-run', '-q', '--wait', '--pipe', '-p', f'RootDirectory={lab}']
    for option in ('PrivateNetwork=yes PrivateDevices=yes NoNewPrivileges=yes User=nobody '
                   'LimitCORE=0 MemoryMax=150M TasksMax=32 CapabilityBoundingSet= '
                   'Environment=LD_LIBRARY_PATH=/ ProtectSystem=strict').split():
        args.extend(['-p', option])
    master = None
    def stop(*_):
        raise SystemExit(0)
    signal.signal(signal.SIGTERM, stop)
    if options.tty:
        master, slave = os.openpty()
        tty.setraw(slave)
        os.fchmod(slave, 0o600)
        os.set_blocking(master,False)
        options.tty.symlink_to(os.ttyname(slave))
        os.close(slave)
    try:
        with subprocess.Popen(args + ['/linker64', '/bridge'], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE) as child:
            try:
                run(child,name,options.seconds,master)
            finally:
                child.stdin.close()
                if child.wait(timeout=5):
                    raise SystemExit('MNL adapter failed')
    finally:
        if master is not None:
            options.tty.unlink(missing_ok=True)
            os.close(master)
