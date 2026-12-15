#!/usr/bin/env python3
"""Build a v27 boot image from a v26 base image and a new Image.gz."""
import argparse, hashlib
from pathlib import Path
import pack

ROOT = Path(__file__).resolve().parents[1]

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('base', type=Path)
    ap.add_argument('image_gz', type=Path)
    ap.add_argument('out', type=Path)
    args = ap.parse_args()
    data = args.base.read_bytes()
    parts = pack.split(data)
    parts[0] = args.image_gz.read_bytes()
    result = pack.join(data[:2048], parts)
    assert pack.split(result) == parts
    args.out.mkdir(parents=True, exist_ok=True)
    out = args.out / 'cannon-v27.img'
    out.write_bytes(result)
    (args.out / 'SHA256SUMS').write_text(hashlib.sha256(result).hexdigest() + '  cannon-v27.img\n')
    print(out)

if __name__ == '__main__':
    main()