"""Extract the exact embedded kernel and ramdisk from the v15 boot image."""
import gzip, hashlib, struct, sys
from pathlib import Path
data = Path(sys.argv[1]).read_bytes()
if hashlib.sha256(data).hexdigest() != '0d6dc822cd6a07669e89670411a0552298b0bec78852e9992397b772e2241e1a':
    sys.exit("Expected the original cannon-v15.img")
page, = struct.unpack_from('<I', data, 36)
size, _, rdsize = struct.unpack_from('<III', data, 8)
pos = page + (size + page - 1) // page * page
kernel = data[page:page+size]
ram = data[pos:pos+rdsize]
if not gzip.decompress(ram).startswith(b'070701') or Path(__file__).with_name('kernel').joinpath('cannon-linux.dtb').read_bytes() not in gzip.decompress(kernel):
    sys.exit("Invalid ramdisk or embedded DTB")
Path('Image.gz').write_bytes(kernel)
Path('ram15.gz').write_bytes(ram)
