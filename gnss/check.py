#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Brief receive-only GNSS check. Never print or persist payloads."""
import os
from pathlib import Path
import re
import select
import time
from functools import reduce
from operator import xor

name = Path("/sys/module/cannon_wmt_gnss/parameters/registered_node").read_text().strip()
if not re.fullmatch(r"gnss[0-9]+", name):
    raise SystemExit("Missing Cannon GNSS node")
data = bytearray()
with open("/dev/" + name, "rb", buffering=0) as stream:
    os.set_blocking(stream.fileno(), False)
    end = time.monotonic() + 8
    while time.monotonic() < end and len(data) < 262144:
        if select.select([stream], [], [], 0.25)[0]:
            chunk = stream.read(4096)
            if chunk is None:
                continue
            if not chunk:
                break
            data.extend(chunk)
valid = sum(reduce(xor, body, 0) == int(check, 16)
            for body, check in re.findall(rb"\$(G[A-Z]{4},[^*\r\n]{0,120})\*([0-9a-fA-F]{2})", data))
print("bytes", len(data), "printable", sum(32 <= c < 127 for c in data),
      "lines", data.count(10), "valid_NMEA", valid,
      "PMTK", data.count(b"$PMTK"), "MTK_sync", data.count(b"\x04\x24"))
