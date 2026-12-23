#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host-side lossless segmentation of trusted closed-GOP AVC fixtures."""
import argparse
from pathlib import Path
import subprocess as sp
import sys
import tempfile

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("source", type=Path)
p.add_argument("out", type=Path)
p.add_argument("--limit", type=int, default=300)
a = p.parse_args()
if not 1 <= a.limit <= 300 or a.out.exists():
    p.error("choose a new output directory and a limit between 1 and 300")
src = a.source.resolve(strict=True)
cuts = [0]
last = None
count = 0
with sp.Popen(["ffprobe", "-v", "error", "-select_streams", "v:0",
               "-show_entries", "packet=flags", "-of", "default=nw=1", src],
              stdout=sp.PIPE, text=True) as probe:
    for line in probe.stdout:
        if not line.startswith("flags="):
            continue
        if "K" in line:
            last = count
        if last is None:
            sys.exit("First packet must be a key frame")
        if count - cuts[-1] >= a.limit:
            if last <= cuts[-1]:
                sys.exit("GOP exceeds session limit")
            cuts.append(last)
        count += 1
    if probe.wait() or not count:
        sys.exit("Cannot enumerate video packets")
with tempfile.TemporaryDirectory(dir=a.out.parent) as temp:
    folder = Path(temp) / "parts"
    folder.mkdir()
    args = ["ffmpeg", "-nostdin", "-v", "error", "-i", src, "-map", "0:v:0", "-c", "copy"]
    if len(cuts) > 1:
        args += ["-f", "segment", "-segment_frames", ",".join(map(str, cuts[1:])),
                 "-reset_timestamps", "1"]
    sp.run(args + [folder / ("part%06d.mp4" if len(cuts)>1 else "part000000.mp4")], check=True)
    parts = sorted(folder.glob("*.mp4"))
    if len(parts) != len(cuts):
        sys.exit("Unexpected number of segments")
    for part, start, end in zip(parts, cuts, cuts[1:] + [count]):
        info = sp.check_output([sys.executable, "-I", Path(__file__).with_name("avc-info.py"),
                                part], text=True)
        if int(info.split()[1]) != end - start:
            sys.exit("Incorrect split at " + part.name)
    folder.rename(a.out)
print(len(parts), "parts,", count, "frames")
