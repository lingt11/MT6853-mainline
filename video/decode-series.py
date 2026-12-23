#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run independent trusted AVC fixtures sequentially, emitting hashes or raw NV12."""
import argparse
import fcntl
from fractions import Fraction
import os
from pathlib import Path
import shutil
import subprocess as sp
import sys
import tempfile

p = argparse.ArgumentParser(description=__doc__)
mode = p.add_mutually_exclusive_group()
mode.add_argument("--stream", action="store_true", help="stream NV12 from exported capture buffers")
mode.add_argument("--y4m", action="store_true", help="emit planar YUV4MPEG2 for mpv or FFmpeg")
mode.add_argument("--raw", action="store_true", help="emit NV12 for a constant geometry and rate")
p.add_argument("files", type=Path, nargs="+")
a = p.parse_args()
kit = Path(__file__).resolve().parent
if os.geteuid() or kit.stat().st_uid or kit.stat().st_mode & 0o7777 != 0o700:
    p.error("private root-owned 0700 kit required")
lock = os.open(kit, os.O_RDONLY | os.O_DIRECTORY)
fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
jobs = []
for src in a.files:
    h, n, dt = sp.check_output([sys.executable, "-I", kit / "avc-info.py", src],
                               text=True).split()
    jobs.append((src.resolve(strict=True), h, int(n), Fraction(dt)))
pixels = a.raw or a.y4m or a.stream
if pixels and len({(h, dt) for _, h, _, dt in jobs}) != 1:
    p.error("video output requires uniform size and timing")
files = """codec-job.sh check-idle.py avc-info.py avc-count.py ffmpeg-m2m.sh ffmpeg
test-caps.sh v4l2_decode.py probe logdw.py cannon_vcu_caps.ko cannon_venc.ko v4l2-mem2mem.ko""".split()
env = dict(PATH="/usr/bin:/bin:/usr/sbin:/sbin", LC_ALL="C", CANNON_STREAM=str(int(a.stream)),
           SAVE_NV12=str(int(pixels and not a.stream)))
pts = Fraction(0)
for idx, (src, height, count, step) in enumerate(jobs):
    print(f"part={idx} start={pts} height={height} frames={count} step={step}",
          file=sys.stderr, flush=True)
    work = Path(tempfile.mkdtemp(dir=kit, prefix="job-"))
    try:
        for name in files:
            (work / name).symlink_to(kit / name)
        (work / "input.mp4").symlink_to(src)
        with (work / "status.log").open("wb") as log:
            if a.stream:
                # Keep binary output separate from all job and firmware logs.
                sp.run(["bash", "-c", "exec bash codec-job.sh decode 3>&1 >&2"],
                       cwd=work, env=env, stderr=log, check=True)
            else:
                sp.run(["bash", "codec-job.sh", "decode"], cwd=work, env=env,
                       stdout=log, stderr=sp.STDOUT, check=True)
        if a.stream:
            shutil.rmtree(work)
            pts += count * step
            continue
        with (work / ("decoded.nv12" if pixels else "v4l2.sha")).open("rb") as data:
            out = sys.stdout.buffer
            if a.y4m:
                h = int(height)
                w = {240: 320, 720: 1280, 1080: 1920, 2160: 3840}[h]
                if idx == 0:
                    rate = f"{step.denominator}:{step.numerator}"
                    out.write(f"YUV4MPEG2 W{w} H{h} F{rate} Ip A0:0 C420mpeg2\n".encode())
                for _ in range(count):
                    y, uv = data.read(w*h), data.read(w*h//2)
                    if len(y) != w*h or len(uv) != w*h//2:
                        raise EOFError("short NV12 picture")
                    out.write(b"FRAME\n")
                    out.write(y)
                    out.write(uv[::2])
                    out.write(uv[1::2])
            else:
                shutil.copyfileobj(data, out)
        sys.stdout.buffer.flush()
    except BrokenPipeError:
        # The player closed after the hardware job had already shut down.
        shutil.rmtree(work)
        with open(os.devnull, "wb") as sink:
            os.dup2(sink.fileno(), sys.stdout.fileno())
        sys.exit(1)
    except BaseException:
        print("Session retained:", work, file=sys.stderr)
        raise
    shutil.rmtree(work)
    pts += count * step
print(f"done parts={len(jobs)} duration={pts}", file=sys.stderr)
