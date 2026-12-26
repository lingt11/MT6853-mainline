"""Project the device's video capability bits for the Cannon ARM32 codec library."""
import argparse
from hashlib import sha256
from pathlib import Path
import struct

CODEC_SHA = '2720688b2584a4320e225187f198c53c5f8f7af57f0cfb07ce389eeb2957ca81'
MASK = sum(1 << bit for bit in (6, 7, 8, 10, 12, 13))


def properties(blob):
    magic, size, pos, strings = struct.unpack_from('>4I', blob)
    if magic != 0xd00dfeed or not pos < strings < size <= len(blob):
        raise ValueError('expected an original MT6853 flattened device tree')
    nodes = []
    while pos < strings:
        token, = struct.unpack_from('>I', blob, pos)
        pos += 4
        if token == 1:
            end = blob.index(0, pos, strings)
            nodes.append(blob[pos:end])
            pos = (end + 4) & ~3
        elif token == 2:
            nodes.pop()
        elif token == 3:
            length, key = struct.unpack_from('>II', blob, pos)
            pos += 8
            if pos + length > strings:
                raise ValueError('truncated property')
            name = blob[strings + key:blob.index(0, strings + key, size)]
            yield (b'/'.join(nodes), name), blob[pos:pos + length]
            pos = (pos + length + 3) & ~3
        elif token == 9 and not nodes:
            return
        elif token != 4:
            raise ValueError('unexpected FDT token')
    raise ValueError('missing FDT end')


def project(blob):
    props = dict(properties(blob))
    if b'mediatek,MT6853' not in props[b'', b'compatible'].split(b'\0'):
        raise ValueError('unexpected SoC')
    info = props[b'/chosen', b'atag,devinfo']
    if len(info) != 884 or struct.unpack_from('<I', info)[0] != 220:
        raise ValueError('unexpected MT6853 devinfo layout')
    # Both query functions read 404 bytes and inspect only word 4.
    video = struct.unpack_from('<I', info, 16)[0] & MASK
    result = bytearray(404)
    struct.pack_into('<I', result, 16, video)
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stock_fdt', type=Path)
    parser.add_argument('probe', type=Path)
    args = parser.parse_args()
    lib = args.probe / 'vendor/lib/libvcodecdrv.so'
    if sha256(lib.read_bytes()).hexdigest() != CODEC_SHA:
        raise ValueError('review the field layout for this codec library first')
    result = project(args.stock_fdt.read_bytes())
    chosen = args.probe / 'sys/firmware/devicetree/base/chosen'
    chosen.mkdir(exist_ok=True, parents=True)
    with (chosen / 'atag,devinfo').open('xb') as output:
        output.write(result)
    (chosen.parent / 'model').write_bytes(b'MT6853\0')
