"""Check the order and reconstruction quality of the moving NV12 test sequence."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("encoded", type=Path)
    parser.add_argument("--write-hashes", type=Path,
                        help="write one reference NV12 SHA-256 per decoded frame")
    args = parser.parse_args()
    hashes = []
    info = json.loads(subprocess.check_output([
        "ffprobe", "-v", "error", "-select_streams", "v:0", "-count_frames",
        "-show_entries", "stream=width,height,nb_read_frames", "-of", "json",
        args.encoded]))["streams"][0]
    w, h = info["width"], info["height"]
    size = w*h*3//2
    n = int(info["nb_read_frames"])
    if n < 1 or args.source.stat().st_size != n*size:
        raise ValueError("incomplete frames or frame count mismatch")

    # Limit working memory to a pair of frames even for UHD inputs.
    step = max(19, (size // 16384) | 1)
    with args.source.open("rb") as source:
        samples = [source.read(size)[::step] for _ in range(n)]
    with subprocess.Popen([
        "ffmpeg", "-v", "error", "-xerror", "-i", args.encoded, "-fps_mode",
        "passthrough", "-pix_fmt", "nv12", "-f", "rawvideo", "-"],
        stdout=subprocess.PIPE) as decoder:
        bad = []
        for i in range(n):
            raw = decoder.stdout.read(size)
            if len(raw) != size:
                raise ValueError("truncated output")
            if args.write_hashes:
                hashes.append(hashlib.sha256(raw).hexdigest())
            actual = raw[::step]
            scores = [sum(abs(x-y) for x, y in zip(actual, s)) for s in samples]
            if scores.index(min(scores)) != i:
                bad.append(i)
        if decoder.stdout.read(1) or decoder.wait() or bad:
            raise ValueError(f"decode error or out-of-order frames: {bad}")

    # The HD test generator already converted NV12 to BT.709. Leaving
    # the raw source untagged makes the filter negotiate an extra matrix
    # conversion on one side and measures that conversion as codec loss.
    matrix = "bt470bg" if h == 240 else "bt709"
    result = subprocess.run([
        "ffmpeg", "-hide_banner", "-nostats", "-xerror", "-f", "rawvideo",
        "-pix_fmt", "nv12", "-s", f"{w}x{h}", "-framerate", "30",
        "-colorspace", matrix, "-color_range", "tv", "-i", args.source,
        "-i", args.encoded, "-filter_complex",
        "[0:v]format=yuv420p,settb=1/30,setpts=N[a];"
        "[1:v]format=yuv420p,settb=1/30,setpts=N[b];[a][b]psnr=shortest=1",
        "-f", "null", "-"], check=True, stderr=subprocess.PIPE, text=True)
    psnr = re.search(r"average:([\d.]+|inf) min:([\d.]+|inf)", result.stderr)
    if not psnr:
        raise ValueError("missing PSNR report")
    if args.write_hashes:
        with args.write_hashes.open("x", encoding="ascii") as digest:
            digest.writelines(value + "\n" for value in hashes)
    print(f"{w}x{h}: {n} ordered frames, PSNR {psnr[1]} dB, worst {psnr[2]} dB")


if __name__ == "__main__":
    main()
