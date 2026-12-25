#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Audit Cannon LK offsets against MT6853 md1_6297_noncacheable_fat.
Read only the kernel's sanitized layout. No MMIO or shared memory access.
"""
from pathlib import Path
import re
import sys
import struct
import zlib

# mtk_ccci_common.h enum SMEM_USER_ID, and ccci_modem.c with
# CCCI_USE_DFD_OFFSET_0. Sizes are in bytes. Absent variable rows use zero.
ORDER = [
    (10, "DFD", 0), (27, "UDC_DATA", 0), (31, "WIFI_PROXY", 0),
    (29, "AMMS_POS", 0), (12, "MDCCCI_DBG", 2048), (13, "MDSS_DBG", 14336),
    (18, "RESERVED", 43008), (14, "RUNTIME_DATA", 4096),
    (15, "FORCE_ASSERT", 1024), (33, "LOW_POWER", 512), (0, "DBM", 512),
    (16, "CCISM_SCP", 32768), (4, "CCB_CTRL", 4096), (7, "NETD", 8192),
    (8, "USB", 4096), (9, "AUDIO", 53248), (19, "CCISM_MCU", 721*1024),
    (20, "CCISM_MCU_EXP", 121*1024),
]


def verify_legacy(path):
    # Match only the numeric ID, offset and size fields. Ignore pointers.
    image = Path(path).read_bytes()
    if image[:8] != b"ANDROID!" or len(image) < 2048:
        raise ValueError("expected legacy Android boot image")
    size = struct.unpack_from("<I", image, 8)[0]
    if struct.unpack_from("<I", image, 36)[0] != 2048 or size > len(image)-2048:
        raise ValueError("unexpected boot image layout")
    decoder = zlib.decompressobj(31)
    kernel = decoder.decompress(image[2048:2048+size], 96 << 20)
    if not decoder.eof or b"Linux version 4.14." not in kernel:
        raise ValueError("expected a gzip-compressed Cannon 4.14 kernel")
    rows = ORDER + [(35, "END", 0)]
    anchor = struct.pack("<III", 19, 0, 721*1024)
    if kernel.count(anchor) != 1:
        raise ValueError("ambiguous or missing legacy table")
    start = kernel.index(anchor) - 16*40
    if start < 0 or start + len(rows)*40 > len(kernel):
        raise ValueError("truncated legacy table")
    for i, (ident, name, length) in enumerate(rows):
        if struct.unpack_from("<III", kernel, start + i*40) != (ident, 0, length):
            raise ValueError(f"unexpected legacy entry {name}")
    print("Legacy table matched 18 entries and terminator")


def read_table(lines, name, limit):
    header = re.fullmatch(name + r" count=(\d+) errors=(0x[0-9a-f]+)", next(lines))
    if not header or int(header[2], 16) or not 1 <= int(header[1]) <= 35:
        raise ValueError(f"invalid {name} header or kernel validation error")
    rows = {}
    for _ in range(int(header[1])):
        ident, ap, md, size = next(lines).split()
        ident = int(ident)
        ap, md, size = (int(x, 16) for x in (ap, md, size))
        if not 0 <= ident < 35 or ident in rows or ap != md:
            raise ValueError(f"unsupported {name} ID or asymmetric view: {ident}")
        if min(ap, size) < 0 or ap + size > limit or (ap | size) & 3:
            raise ValueError(f"invalid {name} range: {ident}")
        if any(max(ap, a) < min(ap + size, a + n) for a, n in rows.values()):
            raise ValueError(f"overlap in {name} table")
        rows[ident] = ap, size
    return rows


def audit(text):
    lines = iter(text.splitlines())
    nc = read_table(lines, "nc", 0x300000)
    cache = read_table(lines, "cache", 0x4960000)
    if list(lines) or not {10, 31, 34} <= nc.keys() or 1 not in cache:
        raise ValueError("incomplete or unexpected Cannon layout")
    if not nc[34][1] or not nc[10][1] or not cache[1][1]:
        raise ValueError("missing security, DFD or CCB reservation")
    occupied = [(a, a+n, f"LK[{i}]") for i, (a, n) in nc.items()
                if i not in {r[0] for r in ORDER} and n]
    end = 0
    conflicts = []
    for ident, name, default in ORDER:
        offset, size = nc.get(ident, (0, default))
        start = offset or end
        end = start + size
        if not size:
            continue
        if end > 0x300000:
            raise ValueError(f"{name} exceeds non-cacheable bank")
        print(f"{name:16} [{start:#08x}, {end:#08x})")
        for a, b, other in occupied:
            lo, hi = max(a, start), min(b, end)
            if lo < hi:
                conflicts.append(f"{name} / {other} [{lo:#08x}, {hi:#08x})")
        occupied.append((start, end, name))
    for conflict in conflicts:
        print("CONFLICT", conflict)
    return int(bool(conflicts))


if __name__ == "__main__":
    try:
        if len(sys.argv) == 3:
            verify_legacy(sys.argv[2])
        path = Path(sys.argv[1] if len(sys.argv) > 1 else "/proc/cannon_md_layout")
        sys.exit(audit(path.read_text(encoding="ascii")))
    except (ValueError, OSError, StopIteration, zlib.error) as exc:
        sys.exit(f"Layout unavailable or invalid: {exc or 'truncated input'}")
