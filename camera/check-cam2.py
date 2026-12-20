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
# ImgSensorDrv::sendCommand(0x5006) dispatches through a halfword
# jump table. HalSensor::configure passes that result to vtable slot
# 0x98 (ELF relocation 0xd70b0, SeninfDrvImp::getCSIInfo).
def require(condition, reason):
    if not condition:
        raise SystemExit(reason)


branch = 0x40dd8 + 4 * struct.unpack_from("<H", sensor, 0x229ba + 6 * 2)[0]
require(branch == 0x41dc8, "unexpected command handler")
load = struct.unpack_from("<I", sensor, branch + 12)[0]
require(load & 0xffc003ff == 0xb9400108, "expected ldr w8,[x8,#offset]")
field = (load >> 10) & 0xfff
port = cam2[field]
require(port == 4 and ports[port] == (4, 0, 8), "unexpected CAM2 port")
print("getCSIInfo", ports[port])
# D-PHY group and CSI2 instance are selected by separate switches.
# The first half-port uses the same digital receiver as full port 0.
require(sensor[0xfe0b + port] == 0, "unexpected SENINF_TOP group")
require(sensor[0xfe17 + port] == 15, "unexpected MIPI group")
require(0x2e554 + sensor[0xfdf0 + port - 1] * 4 == 0x2e588,
        "unexpected CSI2 instance")
require(not ((0xc2 | 0x304 | 0xc08) & (1 << port)), "unexpected DPHY group")
# SeninfDrvImp::init populates pointer vectors relative to the two
# mmap windows specified by MT6853 seninf_cfg.h.
ana = 0x11c80000
digital = 0x1a004000
for label, base, table in (("MIPI", ana, 0xfb40), ("DPHY", ana, 0xfb90),
                           ("CSI2", digital, 0xfd80)):
    off, = struct.unpack_from("<Q", sensor, table)
    print(label, hex(base + off))
print("SENINF_TOP group control", hex(digital + 0x60))
print("No assertion about physical lane order, CAMSV selection or DMA safety.")
