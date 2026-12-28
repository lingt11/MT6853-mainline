#!/usr/bin/env python3
"""Collect only the 32-bit dependency closure from an extracted Cannon ROM."""
import re, shutil, subprocess
from pathlib import Path as P
import argparse
from hashlib import sha256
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


def collect_runtime():
    base = P("stock")
    dest = P("probe")
    lib = dest/"vendor/lib"
    lib.mkdir(parents=True,exist_ok=True)
    paths = [base/p for p in ("lib","apex/lib/bionic","vndk/lib","sys/lib")]
    seen = set()
    def collect(f, out):
        if f.name in seen:
            return
        seen.add(f.name)
        assert f.is_file() and not f.is_symlink(), f
        assert f.read_bytes()[:5] == b"\x7fELF\x01", f
        out.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(f,out)
        out.chmod(0o755)
        dyn = subprocess.check_output(["readelf","-d",f],text=True,env={"LC_ALL":"C"})
        for n in re.findall(r"\(NEEDED\).*?\[(.*?)\]",dyn):
            assert P(n).name == n
            dep = next((p/n for p in paths if (p/n).is_file() and not (p/n).is_symlink()),None)
            if not dep:
                raise RuntimeError(n)
            collect(dep,lib/n)
    collect(base/"apex/bin/linker",dest/"system/bin/linker")
    collect(base/"bin/vpud",dest/"vendor/bin/vpud")
    print("32-bit files",len(seen))
    return dest


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stock_fdt', type=P)
    args = parser.parse_args()
    probe = collect_runtime()
    lib = probe / 'vendor/lib/libvcodecdrv.so'
    if sha256(lib.read_bytes()).hexdigest() != CODEC_SHA:
        raise ValueError('review the field layout for this codec library first')
    result = project(args.stock_fdt.read_bytes())
    chosen = probe / 'sys/firmware/devicetree/base/chosen'
    chosen.mkdir(exist_ok=True, parents=True)
    with (chosen / 'atag,devinfo').open('xb') as output:
        output.write(result)
    (chosen.parent / 'model').write_bytes(b'MT6853\0')
