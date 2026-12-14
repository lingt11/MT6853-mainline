"""Verify and extract the v24 boot image. Use the v16 tag for old releases."""
import gzip
import hashlib
from pathlib import Path
import sys

from tools.pack import ROOT, check, join, split

if len(sys.argv) != 2:
    sys.exit('Usage: python3 extract.py cannon-v24.img')
data = Path(sys.argv[1]).read_bytes()
expected = {name: sha for sha, name in
            (line.split() for line in (ROOT/'release.sha256').read_text().splitlines())}
check(hashlib.sha256(data).hexdigest() == expected['cannon-v24.img'], 'wrong v24 SHA256')
parts = split(data)
check(join(data[:2048], parts) == data, 'Android boot digest or padding mismatch')
check(gzip.decompress(parts[0]).count((ROOT/'kernel/cannon-linux.dtb').read_bytes()) == 1,
      'embedded device tree mismatch')
check(gzip.decompress(parts[1]).startswith(b'070701'), 'unexpected initramfs format')
for name, blob in zip(['Image.gz', 'ram24.gz'], parts):
    check(hashlib.sha256(blob).hexdigest() == expected[name], name+' checksum mismatch')
    Path(name).write_bytes(blob)
    print(name, 'OK')
