#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Cannon only. Send one stock MNL startup frame. Report no payloads."""
import os
import select
import time

from bootdsp import decode, END

from bootdsp import device, frame
name = device()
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
