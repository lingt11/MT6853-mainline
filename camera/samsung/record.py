#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Record one bounded camera session as a silent indexed MJPEG AVI."""
import ctypes as C
import fcntl
import os
from pathlib import Path
from struct import pack, unpack_from
import sys
import time

W,H=1280,720
P=C.c_void_p
I=C.c_int
U=C.c_ulong
C.CDLL("libm.so.6",mode=C.RTLD_GLOBAL)
isp=C.CDLL(str(Path(__file__).resolve().with_name("develop.so")))
isp.develop.argtypes=[P,P,I]
isp.develop.restype=None
tj=C.CDLL("libturbojpeg.so.0")
tj.tjInitCompress.restype=P
tj.tjCompress2.argtypes=[P,P,I,I,I,I,C.POINTER(P),C.POINTER(U),I,I,I]
tj.tjDestroy.argtypes=[P]
tj.tjFree.argtypes=[P]
tj.tjFree.restype=None

def chunk(tag, data):
    return tag+pack("<I",len(data))+data+b"\0"*(len(data)%2)

def header(n, size):
    avih=pack("<14I",33333,0,0,16,n,0,1,W*H*3,W,H,0,0,0,0)
    stream=pack("<4s4sIHH8I4h",b"vids",b"MJPG",0,0,0,0,1,30,0,n,W*H*3,0xffffffff,0,0,0,W,H)
    bitmap=pack("<IiiHH4sIiiII",40,W,H,1,24,b"MJPG",W*H*3,0,0,0,0)
    tracks=chunk(b"LIST",b"strl"+chunk(b"strh",stream)+chunk(b"strf",bitmap))
    return chunk(b"LIST",b"hdrl"+chunk(b"avih",avih)+tracks)+b"LIST"+pack("<I",size+4)+b"movi"

def record(path, live):
    rear=Path("/sys/module/cannon_dual_id/parameters/hd_main").read_text().strip()=="Y"
    card=("Cannon GM1ST " if rear else "Cannon 3L6 ")+("live" if live else "bars")
    names=[p.parent.name for p in Path("/sys/class/video4linux").glob("video*/name")
           if p.read_text().strip()==card]
    if len(names)!=1:
        raise SystemExit("No matching camera")
    count=int(Path("/sys/module/cannon_dual_id/parameters/hd_frames").read_text())
    if not 1<=count<=18000:
        raise SystemExit("Load the 720p recording mode first")
    rgb=C.create_string_buffer(W*H*3)
    jpg=P()
    size=U()
    idx=bytearray()
    t=[]
    enc=tj.tjInitCompress()
    if not enc:
        raise RuntimeError("TurboJPEG init failed")
    try:
        with open("/dev/"+names[0],"rb",buffering=0) as cam,open(path,"xb") as f:
            cap=bytearray(104)
            fcntl.ioctl(cam,0x80685600,cap)
            fmt=bytearray(208)
            fmt[0]=1
            fcntl.ioctl(cam,0xc0d05604,fmt)
            if cap[16:48].split(b"\0")[0]!=card.encode() or unpack_from("<II4sIII",fmt,8)!=(
                    W,H,b"pGAA" if live and not rear else b"pgAA",1,1600,1152000):
                raise RuntimeError("Camera or format mismatch")
            f.write(b"RIFF\0\0\0\0AVI "+header(0,0))
            start=f.tell()
            for i in range(count):
                raw=os.read(cam.fileno(),1152000)
                if len(raw)!=1152000:
                    raise RuntimeError(f"Short frame {i}")
                t.append(time.monotonic())
                isp.develop(raw,rgb,1 if not live else (2 if rear else 0))
                if tj.tjCompress2(enc,rgb,W,0,H,0,C.byref(jpg),C.byref(size),2,86,0):
                    raise RuntimeError("JPEG compression failed")
                idx.extend(pack("<4sIII",b"00dc",16,f.tell()-start+4,size.value))
                f.write(chunk(b"00dc",C.string_at(jpg,size.value)))
            if os.read(cam.fileno(),1152000):
                raise RuntimeError("Unexpected extra frame")
            payload=f.tell()-start
            f.write(chunk(b"idx1",idx))
            total=f.tell()
            f.seek(0)
            f.write(b"RIFF"+pack("<I",total-8)+b"AVI "+header(len(t),payload))
            print("frames",len(t),"read fps",round((len(t)-1)/(t[-1]-t[0]),3) if len(t)>1 else 0,"bytes",total)
    finally:
        tj.tjFree(jpg)
        tj.tjDestroy(enc)

if __name__=="__main__":
    os.umask(0o077)
    if len(sys.argv)!=3 or sys.argv[1] not in ("bars","live"):
        raise SystemExit("record.py bars|live output.avi")
    record(sys.argv[2],sys.argv[1]=="live")
