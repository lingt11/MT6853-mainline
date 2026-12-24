# SPDX-License-Identifier: GPL-2.0-only
"""MT6853 MNL BootDSP wire framing, without device access."""
import fcntl
import re
from pathlib import Path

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

# First BootDSP_UART_V2 request from the isolated MT6853 MNL run.
body = bytearray(108)
for offset, hex_data in (
    (0, '08 fe 1a'), (16, '73 85 00 74 04 74 7b 00 34'),
    (30, '05 00 00 00 ff 00 ff ff'), (42, '0f 00 0f 00'),
    (46, 'ff ' * 14 + '03'), (98, '53 68 00 0a 00 00 01 00 4e 4f'),
):
    part = bytes.fromhex(hex_data)
    body[offset:offset + len(part)] = part
packet = (len(body) + 2).to_bytes(2, 'little') + body
if sum(packet) != 0x1699:
    raise SystemExit(f'Frame mismatch {sum(packet):x}')
frame = b'\xaa\xf0' + packet + b'\x99\x16\xaa\x0f'
