"""Extract the exact embedded kernel and ramdisk from the v16 boot image."""
import gzip, hashlib, struct, sys
from pathlib import Path
data = Path(sys.argv[1]).read_bytes()
if hashlib.sha256(data).hexdigest() != '5e90d860dbb13d3902d9f665d122e8886bfa076d1b4d7f5d0c579e631a3ff802':
    sys.exit("Expected the original cannon-v16.img")
page, = struct.unpack_from('<I', data, 36)
size, _, rdsize = struct.unpack_from('<III', data, 8)
pos = page + (size + page - 1) // page * page
kernel = data[page:page+size]
ram = data[pos:pos+rdsize]
if not gzip.decompress(ram).startswith(b'070701') or Path(__file__).with_name('kernel').joinpath('cannon-linux.dtb').read_bytes() not in gzip.decompress(kernel):
    sys.exit("Invalid ramdisk or embedded DTB")
Path('Image.gz').write_bytes(kernel)
Path('ram16.gz').write_bytes(ram)
