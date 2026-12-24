# SPDX-License-Identifier: GPL-2.0-only
"""MT6853 MNL BootDSP wire framing, without device access."""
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
    if len(raw) < 6 or int.from_bytes(raw[:2], 'little') != len(raw)-2:
        raise ValueError('invalid length')
    if sum(raw[:-2]) & 0xffff != int.from_bytes(raw[-2:], 'little'):
        raise ValueError('invalid checksum')
    return bytes(raw[2:-2])
