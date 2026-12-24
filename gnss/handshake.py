#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Cannon only. Send one stock MNL startup frame. Report no payloads."""
import fcntl
import os
from pathlib import Path
import re
import select
import time

from bootdsp import decode, END

with open('/dev/stpwmt', 'rb', buffering=0) as wmt:
    ids = tuple(fcntl.ioctl(wmt, 0x8004a00c, n) for n in range(4))
if ids != (0x6853, 0x8a00, 0x8a00, 0x10090000):
    raise SystemExit('Unexpected WMT hardware')
name = Path('/sys/module/cannon_wmt_gnss/parameters/registered_node').read_text().strip()
if not re.fullmatch('gnss[0-9]+', name):
    raise SystemExit('No Cannon GNSS node')
# First BootDSP_UART_V2 request from the isolated MT6853 MNL run.
# Never send retry commands, DSP code or arbitrary user input.
body = bytearray(108)
for offset, hex_data in (
    (0, '08 fe 1a'), (16, '8c 4c 00 80 04 80 00 00 1c'),
    (30, '05 00 00 00 ff 00 ff ff'), (42, '0f 00 0f 00'),
    (46, 'ff ' * 14 + '03'), (98, '53 68 00 0a 00 00 01 00 4e 4f'),
):
    part = bytes.fromhex(hex_data)
    body[offset:offset + len(part)] = part
packet = (len(body) + 2).to_bytes(2, 'little') + body
if sum(packet) != 0x15fe:
    raise SystemExit(f'Frame mismatch {sum(packet):x}')
frame = b'\xaa\xf0' + packet + b'\xfe\x15\xaa\x0f'
with open('/dev/' + name, 'r+b', buffering=0) as dev:
    os.set_blocking(dev.fileno(), False)
    time.sleep(.2)
    if select.select([dev], [], [], 0)[0]:
        raise SystemExit('Unexpected pending data')
    if dev.write(frame) != len(frame):
        raise SystemExit('Short write')
    data = bytearray()
    end = time.monotonic() + 3
    while time.monotonic() < end and len(data) < 65536:
        if select.select([dev], [], [], .15)[0]:
            part = dev.read(4096)
            if part is None:
                continue
            if not part:
                break
            data.extend(part)
            if END in data:
                break
if not data:
    raise SystemExit('No response')
reply = decode(data)
if len(reply) != 12 or reply[:4] != bytes.fromhex('31 fe 00 00'):
    raise SystemExit('Unexpected BootDSP reply')
print('BootDSP handshake OK, response type 0xfe31, wire bytes', len(data))
