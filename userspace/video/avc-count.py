#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Count pictures in Cannon's ordered-slice Annex B subset, with optional AUD."""
from mmap import mmap, ACCESS_READ
from pathlib import Path
import re
import sys


def count_pictures(data, expected, units=None):
    start = None
    counts = {0x65: 0, 0x41: 0, 0x01: 0}
    hints = {0x65: 0x10, 0x41: 0x30, 0x01: 0x50}
    state = "start"
    hint = None
    previous = None
    for match in re.finditer(rb"\x00\x00\x00?\x01", data):
        pos = match.end()
        if pos + 2 > len(data):
            raise ValueError("truncated NAL")
        nal, first = data[pos:pos+2]
        if nal == 0x21:
            nal = 0x01
        if start is None:
            start = match.start()
        if nal == 9 and state == "start":
            hint = first
            state = "aud"
        elif nal == 6 and first == 5 and state in ("start", "aud"):
            # The kernel verifies the entire payload before discarding it.
            state = "sei"
        elif nal == 0x67 and state in ("start", "aud", "sei"):
            state = "sps"
        elif nal == 0x68 and state == "sps":
            state = "pps"
        elif nal in counts:
            # first_mb_in_slice == 0 has a one-bit Exp-Golomb encoding.
            if not first & 0x80:
                if previous != nal or state != "start" or slices >= 16:
                    raise ValueError("invalid continuation slice")
                start = None
                slices += 1
                continue
            previous, slices = nal, 1
            if hint is not None and hints[nal] != hint:
                raise ValueError("AUD and slice disagree")
            if nal == 0x65:
                if state != "pps":
                    raise ValueError("IDR missing parameter sets")
            elif not counts[0x65] or state not in ("start", "aud"):
                raise ValueError("unexpected predicted picture")
            if units is not None:
                units.append((start, hints[nal]))
            start = None
            counts[nal] += 1
            hint = None
            state = "start"
        else:
            raise ValueError(f"unsupported NAL {nal:#x} after {state}")
    if state != "start" or not counts[0x65] or sum(counts.values()) != expected:
        raise ValueError("incomplete stream or picture count mismatch")
    return counts[0x41], counts[0x01]


if __name__ == "__main__":
    try:
        with Path(sys.argv[2]).open("rb") as f, mmap(f.fileno(), 0, access=ACCESS_READ) as data:
            print(*count_pictures(data, int(sys.argv[1])))
    except (ValueError, OSError) as exc:
        sys.exit(f"Unsupported AVC stream ({exc})")
