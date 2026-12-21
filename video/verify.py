#!/usr/bin/env python3
"""Validate a raw Cannon H.264 test IDR using the matching vpud parameter sets."""
from pathlib import Path
import subprocess
import sys

sps_pps = bytes.fromhex("000000016742001f8d8d40a0fd35050605078442350000000168ca43c8")
frame = Path(sys.argv[1]).read_bytes()
if not frame.startswith(b"\0\0\0\x01\x65"):
    raise ValueError("expected Annex B IDR")
stream = sps_pps + frame
raw = subprocess.run(["ffmpeg","-v","error","-xerror","-f","h264","-i","pipe:0",
                      "-pix_fmt","yuv420p","-f","rawvideo","pipe:1"],
                     input=stream, stdout=subprocess.PIPE, check=True).stdout
if len(raw) != 320*240*3//2:
    raise ValueError("unexpected decoded image size")
planes = [
    (0,320, [235,210,170,145,106,81,41,16]),
    (76800,160, [128,16,166,54,202,90,240,128]),
    (96000,160, [128,146,16,34,222,240,110,128]),
]
for base,width,expected in planes:
    start=base+width*(width*3//8)
    values=list(raw[start+width//16:start+width:width//8])
    if max(abs(a-b) for a,b in zip(values,expected)) > 3:
        raise ValueError(f"unexpected colors at {base}: {values}")
Path(sys.argv[2]).write_bytes(stream)
print("PASS: IDR and 24 YUV samples")
if len(sys.argv) > 3:
    tiled = Path(sys.argv[3]).read_bytes()
    if len(tiled) != 320*256*3//2:
        raise ValueError("expected padded MT21 frame")
    def unpack(base, height, tile_h):
        result = bytearray()
        for row in range(height):
            for x in range(0,320,16):
                offset=base+(row//tile_h)*320*tile_h+x*tile_h+(row%tile_h)*16
                result.extend(tiled[offset:offset+16])
        return result
    y=unpack(0,240,32)
    uv=unpack(320*256,120,16)
    actual=y+uv[::2]+uv[1::2]
    delta=[abs(a-b) for a,b in zip(actual,raw)]
    print("YUV samples",len(delta),"different",sum(bool(n) for n in delta),"max error",max(delta))
    if actual != raw:
        raise ValueError("decoder mismatch")
    if len(sys.argv)>4:
        Path(sys.argv[4]).write_bytes(actual)
