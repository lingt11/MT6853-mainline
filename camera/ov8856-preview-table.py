#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Extract the exact Cannon Android OV8856 OFILM 24 MHz standby preview table."""
import argparse
import hashlib
import json
import re
from pathlib import Path


def extract(path):
    source = path.read_bytes()
    body = re.search(r"^static void preview_setting\(void\)\s*\{(.*?)^\}",
                     source.decode(), re.M | re.S)
    if not body or "OV8856OFILM_SENSOR_ID" not in source.decode():
        raise ValueError("expected Cannon vendor OV8856 OFILM preview source")
    lines = [line.strip() for line in body[1].splitlines() if line.strip()]
    table = []
    approved_conditional = ["#ifdef FACTORY_BUILD", "mdelay(10);", "#endif"]
    while lines:
        if lines[:3] == approved_conditional:
            del lines[:3]
            continue
        match = re.fullmatch(r"write_cmos_sensor\((0x[0-9a-fA-F]{4}), (0x[0-9a-fA-F]{2})\);", lines.pop(0))
        if not match:
            raise ValueError("unexpected call or conditional in stock preview")
        table.append(tuple(int(v, 16) for v in match.groups()))
    if table[0] != (0x0100, 0) or table[-1] != (0x0100, 1):
        raise ValueError("invalid standby/stream boundary")
    reg = dict(table[1:-1])
    if len(reg) != len(table) - 2 or 0x0100 in reg:
        raise ValueError("unexpected repeated/stream register")
    geometry = tuple((reg[i] << 8) | reg[i + 1] for i in range(0x3808, 0x3810, 2))
    if geometry != (1632, 1224, 1932, 2482):
        raise ValueError("preview geometry/timing does not match Cannon")
    return {"source_sha256": hashlib.sha256(source).hexdigest(),
            "sensor_id": "885a", "xclk_hz": 24000000,
            "width": geometry[0], "height": geometry[1],
            "hts_register": geometry[2], "vts_register": geometry[3],
            "standby_registers": table[:-1]}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vendor_ov8856_sensor_c", type=Path)
    args = parser.parse_args()
    print(json.dumps(extract(args.vendor_ov8856_sensor_c), indent=2))
