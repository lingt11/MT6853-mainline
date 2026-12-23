#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Create a closed-GOP synthetic H264 stream and independent NV12 hashes."""
import argparse
import hashlib
from pathlib import Path
import subprocess

PROFILES = {240: (320, "3.1"), 720: (1280, "3.1"), 1080: (1920, "4.0"),
            2160: (3840, "5.1")}


def generate(height, keyint, frames, qp, profile, bframes, mp4):
    width, level = PROFILES[height]
    command = [
        "ffmpeg", "-v", "error", "-f", "lavfi", "-i",
        f"testsrc2=s={width}x{height}:r=30", "-frames:v", str(frames), "-c:v", "libx264",
        "-pix_fmt", "yuv420p", "-threads", "1", "-profile:v", profile,
        "-level:v", level, "-x264-params",
        f"ref=1:bframes={bframes}:b-adapt=0:b-pyramid=none:weightb=0:direct=spatial:"
        f"scenecut=0:aud=1:keyint={keyint}:qp={qp}:8x8dct={int(profile == 'high')}:"
        "weightp=0:slices=1", "-bsf:v", "filter_units=remove_types=6"]
    if mp4:
        subprocess.run(command + ["-n", "-movflags", "+faststart", "-f", "mp4", str(mp4)],
                       check=True)
        command = ["ffmpeg", "-v", "error", "-i", str(mp4), "-c:v", "copy",
                   "-bsf:v", "h264_mp4toannexb"]
    stream = subprocess.check_output(command + ["-f", "h264", "pipe:1"])
    prefix, *units = stream.split(bytes.fromhex("0000000109"))
    if prefix or len(units) != frames:
        raise ValueError(f"expected {frames} access units")
    for n, unit in enumerate(units):
        if n % keyint == 0:
            if not unit.startswith(bytes.fromhex("100000000167")):
                raise ValueError(f"expected SPS at {n}")
        elif bframes and unit.startswith(bytes.fromhex("5000000101")):
            continue
        elif not unit.startswith(bytes.fromhex("3000000141")):
            raise ValueError(f"expected P at {n}")
    return stream


def hashes(path, height, frames):
    size = PROFILES[height][0] * height * 3 // 2
    with subprocess.Popen([
            "ffmpeg", "-v", "error", "-xerror", "-f", "h264", "-i", str(path),
            "-fps_mode", "passthrough", "-pix_fmt", "nv12", "-f", "rawvideo",
            "pipe:1"], stdout=subprocess.PIPE) as proc:
        for n in range(frames):
            frame = proc.stdout.read(size)
            if len(frame) != size:
                raise ValueError(f"short reference frame {n}")
            yield hashlib.sha256(frame).hexdigest()
        if proc.stdout.read(1) or proc.wait():
            raise ValueError("incorrect reference length or decoder failure")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("height", type=int, choices=PROFILES)
    parser.add_argument("stream", type=Path)
    parser.add_argument("--keyint", type=int, default=15, metavar="N")
    parser.add_argument("--frames", type=int, default=30)
    parser.add_argument("--qp", type=int, default=24)
    parser.add_argument("--profile", choices=("baseline", "main", "high"), default="baseline")
    parser.add_argument("--bframes", type=int, default=0, choices=(0, 1, 2))
    parser.add_argument("--mp4", type=Path, help="also save the timestamped MP4 input")
    args = parser.parse_args()
    if args.profile == "baseline" and args.bframes:
        parser.error("B frames require Main or High")
    if not 1 <= args.frames <= 300 or not 2 <= args.keyint <= 300 or not 18 <= args.qp <= 40:
        parser.error("expected 1–300 frames, keyint 2–300, QP 18–40")
    if args.stream.exists():
        parser.error("output stream already exists")
    data = generate(args.height, args.keyint, args.frames, args.qp, args.profile,
                    args.bframes, args.mp4)
    with args.stream.open("xb") as output:
        output.write(data)
    for digest in hashes(args.stream, args.height, args.frames):
        print(digest)
