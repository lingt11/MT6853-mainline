#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the live serial stream without printing or retaining coordinates."""
import argparse
from collections import Counter
from functools import reduce
from operator import xor
import os
import re
import select
import time


def coordinate(value, hemi, latitude):
    width = 2 if latitude else 3
    if hemi not in (('N','S') if latitude else ('E','W')):
        return False
    if not re.fullmatch(r'[0-9]{%d}\.[0-9]+' % (width+2), value):
        return False
    degrees, minutes = int(value[:width]), float(value[width:])
    return minutes < 60 and degrees + minutes/60 <= (90 if latitude else 180)


def check(path, seconds):
    counts = Counter()
    seen = {}
    quality = active = used = peak = 0
    epochs = {}
    end = time.monotonic() + seconds
    start = time.monotonic()
    with open(path, 'rb', buffering=0) as stream:
        buf = b''
        while time.monotonic() < end:
            if not select.select([stream], [], [], min(1, max(0, end-time.monotonic())))[0]:
                continue
            data = os.read(stream.fileno(), 4096)
            if not data:
                break
            parts = (buf+data).split(b'\r\n')
            buf = parts.pop()[-160:]
            for line in parts:
                match = re.fullmatch(rb'\$(G[A-Z]{4},[ -~]+)\*([a-fA-F0-9]{2})', line)
                if not match or reduce(xor,match[1],0) != int(match[2],16):
                    counts['bad'] += 1
                    continue
                a = match[1].decode('ascii').split(',')
                kind = a[0][2:]
                counts[kind] += 1
                if kind == 'GSV' and len(a) > 3 and a[3].isdigit():
                    seen[a[0][:2]] = max(seen.get(a[0][:2],0),int(a[3]))
                    for cn in a[7::4]:
                        if cn.isdigit():
                            peak = max(peak,int(cn))
                elif kind in ('GGA','RMC') and len(a)>7:
                    if kind == 'GGA':
                        if a[7].isdigit():
                            used = max(used,int(a[7]))
                        ok = a[6] in ('1','2','4','5') and a[7].isdigit() and int(a[7])>0
                        quality += int(ok)
                        i = 2
                    else:
                        ok = a[2]=='A'
                        active += int(ok)
                        i = 3
                    if (ok and a[1] and coordinate(a[i],a[i+1],True)
                            and coordinate(a[i+2],a[i+3],False)):
                        epochs.setdefault(a[1].split('.')[0],set()).add(kind)
            if any(len(kinds)==2 for kinds in epochs.values()):
                break
    fix = any(len(kinds)==2 for kinds in epochs.values())
    print('seconds',round(time.monotonic()-start,1),'valid_fix',fix,'GGA_valid',quality,
          'RMC_active',active,'max_used',used,'peak_cn0',peak,'max_visible',seen,dict(counts))
    return 0 if fix else 1


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--seconds',type=int,default=15)
    parser.add_argument('--device',default='/run/cannon-gnss/nmea')
    args = parser.parse_args()
    raise SystemExit(check(args.device,args.seconds))
