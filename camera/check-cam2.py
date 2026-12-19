#!/usr/bin/env python3
"""Read only the known Cannon vendor build. No load, execution or hardware I/O."""
import hashlib
import struct
import sys
from pathlib import Path

if len(sys.argv) != 2:
    raise SystemExit("usage: check-cam2.py /path/to/vendor/lib64")
root = Path(sys.argv[1])


def checked(name, digest):
    data = (root / name).read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise SystemExit(f"{name}: different build, refusing fixed offsets")
    return data


custom = checked("libcameracustom.so",
                 "72215e5198df0e4d6baa36a9e5f8220db243fc06018e3b129e04cebff9e37334")
sensor = checked("libcam.halsensor.so",
                 "d1ae664d6436e8455178edda5452c461c71302b765b700f403893c7299540eec")
# getCustomConfig: virtual 0x2cee4, 36-byte records.
# getCSIInfo: virtual 0xd8d20, 12-byte records.
# Both writable ELF segments have p_vaddr - p_offset == 0x1000.
rows = [struct.unpack_from("<9I", custom, 0x2bee4 + 36*i) for i in range(6)]
ports = [struct.unpack_from("<3I", sensor, 0xd7d20 + 12*i) for i in range(12)]
if rows[-1][0] != 6 or [r[0] for r in ports] != list(range(12)):
    raise SystemExit("unexpected table structure")
cam2, = [r for r in rows if r[0] == 2]
print("CAM2 record", cam2)
print("CSI candidate from field +8", ports[cam2[2]])
print("No lane order, CAMSV instance, DMA mode or safe-to-stream conclusion.")
