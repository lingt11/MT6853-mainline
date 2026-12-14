#!/usr/bin/env python3
"""Repack the exact Cannon #28 v21 or the published v24 image."""
import argparse
import gzip
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
V21 = '3f79cd4ec83db146dbafcc25ae6bcafa1674f3935a06b0de7829191da3e86202'
MODULES = ['cannon_bl', 'cannon_rtc', 'cannon_soc', 'cannon_gpu_temp']
OFFSETS = [8, 16, 24, 1632, 1648]


def check(ok, message):
    if not ok:
        raise ValueError(message)


def split(image):
    check(image[:8] == b'ANDROID!' and struct.unpack_from('<I', image, 36)[0] == 2048,
          'expected 2048-byte Android boot pages')
    pos, parts = 2048, []
    for off in OFFSETS:
        n = struct.unpack_from('<I', image, off)[0]
        parts.append(image[pos:pos+n])
        check(len(parts[-1]) == n, 'truncated boot image')
        pos += (n + 2047) // 2048 * 2048
    check(pos == len(image), 'unexpected boot trailer')
    return parts


def join(header, parts):
    head = bytearray(header)
    digest, body = hashlib.sha1(), bytearray()
    for offset, blob in zip(OFFSETS, parts):
        struct.pack_into('<I', head, offset, len(blob))
        digest.update(blob)
        digest.update(head[offset:offset+4])
        body.extend(blob)
        body.extend(bytes(-len(blob) % 2048))
    head[576:596] = digest.digest()
    return bytes(head + body)


def ramdisk(old, modules):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        subprocess.run(['cpio', '--quiet', '-idm', '--no-absolute-filenames'],
                       input=gzip.decompress(old), cwd=root, check=True)
        (root/'v24').mkdir(exist_ok=True)
        files = {'init': 'ramdisk/init', 'usb-init': 'ramdisk/usb-init',
                 'cannon-stage2': 'ramdisk/cannon-stage2', 'wifi13/mac': 'wifi/mac',
                 'wifi13/clock': 'rtc/clock', 'wifi13/wifi-start': 'ramdisk/wifi-start'}
        for name, src in files.items():
            dest = root/name
            shutil.copyfile(ROOT/src, dest)
            dest.chmod(0o755)
        for name in MODULES:
            dest = root/'v24'/(name+'.ko')
            if modules:
                shutil.copyfile(modules/dest.name, dest)
            check(b'vermagic=7.4.0-rc6 ' in dest.read_bytes(), 'wrong ABI: '+name)
            dest.chmod(0o644)
        names = ['.'] + sorted(str(p.relative_to(root)) for p in root.rglob('*'))
        for n in names:
            path = root/n
            if path.is_dir():
                path.chmod(0o755)
            os.utime(path, (0, 0), follow_symlinks=False)
        raw = subprocess.run(['cpio', '--quiet', '--reproducible', '-o', '-H', 'newc',
                              '--owner=0:0'], input=('\n'.join(names)+'\n').encode(),
                             cwd=root, stdout=subprocess.PIPE, check=True).stdout
        return gzip.compress(raw, compresslevel=9, mtime=0)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('image', type=Path)
    ap.add_argument('out', type=Path)
    ap.add_argument('--modules', type=Path, help='four #28 .ko files, required with v21')
    args = ap.parse_args()
    image = args.image.read_bytes()
    sha = hashlib.sha256(image).hexdigest()
    manifest = ROOT/'release.sha256'
    allowed = [V21]
    if manifest.exists():
        allowed.extend(line.split()[0] for line in manifest.read_text().splitlines()
                       if line.endswith('  cannon-v24.img'))
    check(sha in allowed, 'unrecognized input SHA256')
    check(sha != V21 or args.modules, 'v21 requires --modules')
    parts = split(image)
    start = struct.unpack_from('<I', image, 20)[0]
    check(start == 0x47c80000, 'unexpected ramdisk address')
    kernel = gzip.decompress(parts[0])
    old = parts[1]
    rd = ramdisk(old, args.modules)
    check(start + len(rd) < 0x4bc80000, 'initrd too large')
    template = (ROOT/'kernel/cannon-linux-v21.dts').read_text()
    check(template.count('0x47ee39ce') == 1, 'initrd marker missing')
    def dt(size):
        src = template.replace('0x47ee39ce', hex(start + size))
        blob = subprocess.run([os.getenv('DTC', 'dtc'), '-q', '-I', 'dts', '-O', 'dtb'],
                              input=src.encode(), stdout=subprocess.PIPE, check=True).stdout
        return src, blob
    _, before = dt(len(old))
    src, after = dt(len(rd))
    check(kernel.count(before) == 1 and len(before) == len(after), 'DTB mismatch')
    parts[0] = gzip.compress(kernel.replace(before, after), compresslevel=9, mtime=0)
    parts[1] = rd
    result = join(image[:2048], parts)
    check(len(result) < 64*1024*1024 and split(result) == parts, 'boot image invalid')
    out = args.out
    out.mkdir(parents=True, exist_ok=True)
    check(args.image.resolve() != (out/'cannon-v24.img').resolve(), 'choose a new output directory')
    files = {'cannon-v24.img': result, 'Image.gz': parts[0], 'ram24.gz': rd,
             'cannon-linux.dtb': after, 'cannon-linux-v24.dts': src.encode()}
    lines = []
    for name, data in files.items():
        (out/name).write_bytes(data)
        lines.append(hashlib.sha256(data).hexdigest()+'  '+name)
    (out/'SHA256SUMS').write_text('\n'.join(lines)+'\n')
    print(lines[0])


if __name__ == '__main__':
    main()
