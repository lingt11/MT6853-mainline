"""Pack only trusted Cannon IDRs, or compare tiled hardware output with FFmpeg."""
from pathlib import Path
import argparse
import hashlib
import struct
import subprocess

AUD = bytes.fromhex("000000010910")
IDR = bytes.fromhex("0000000165")
HEADERS = {
    (320, 240): "000000016742001f8d8d40a0fd35050605078442350000000168ca43c8",
    (1280, 720): "000000016742001f8d8d402802dd35010101078442350000000168ca43c8",
    (1920, 1080): "00000001674200288d8d403c0113f2cd40404041e1108d400000000168ca43c8",
    (3840, 2160): "00000001674200338d8d401e0021f4d40404041e1108d40000000168ca43c8",
}


def packets(stream):
    first, *units = stream.split(AUD)
    if first or not 1 <= len(units) <= 30:
        raise ValueError("expected 1-30 AUD-delimited Cannon IDRs")
    for (width, height), header in HEADERS.items():
        prefix = bytes.fromhex(header) + IDR
        if units[0].startswith(prefix):
            break
        if height == 2160:
            # Legacy UHD preset signaled BT.2020 colour primaries.
            prefix = prefix[:16] + b"\x24" + prefix[17:]
            if units[0].startswith(prefix):
                break
    else:
        raise ValueError("unknown SPS/PPS")
    block = 65536 if height == 240 else 1048576
    for unit in units:
        if (not unit.startswith(prefix) or not len(prefix) < len(unit) <= block - 256
                or b'\0\0\1' in unit[len(prefix):]):
            raise ValueError("unexpected NAL or frame size")
    return width, height, block, units


def untile(data, width, height):
    out = bytearray()
    stride = width * ((height + 31) // 32 * 32)
    for base, rows, tile_h in ((0, height, 32), (stride, height//2, 16)):
        for y in range(rows):
            i = base + (y//tile_h)*width*tile_h + (y%tile_h)*16
            for x in range(i, i + width*tile_h, 16*tile_h):
                out.extend(data[x:x+16])
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stream", type=Path)
    parser.add_argument("--limit", type=int)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--pack", type=Path)
    group.add_argument("--compare", type=Path)
    group.add_argument("--hashes", type=Path, help="compare hashes of untiled NV12 frames")
    group.add_argument("--hash-tiled", type=Path, help="hash a local MT21 file without FFmpeg")
    args = parser.parse_args()
    w, h, block, units = packets(args.stream.read_bytes())
    if args.limit is not None:
        if not 1 <= args.limit <= len(units):
            parser.error("invalid limit")
        units = units[:args.limit]
    size = w*h*3//2
    padded = w*((h+31)//32*32)*3//2
    if args.compare or args.hash_tiled:
        data = (args.compare or args.hash_tiled).open("rb")
        if (args.compare or args.hash_tiled).stat().st_size != padded*len(units):
            raise ValueError("wrong MT21 length")
        if args.hash_tiled:
            for _ in units:
                print(hashlib.sha256(untile(data.read(padded), w, h)).hexdigest())
            return
    if args.hashes:
        hashes = args.hashes.read_text().splitlines()
        if len(hashes) != len(units):
            raise ValueError("wrong hash count")
    # Stream output to avoid holding a 4K batch of decoded frames in memory.
    with args.stream.open("rb") as source, subprocess.Popen([
        "ffmpeg", "-v", "error", "-xerror", "-f", "h264", "-i", "pipe:0",
        "-frames:v", str(len(units)), "-fps_mode", "passthrough", "-pix_fmt",
        "nv12", "-f", "rawvideo", "-"], stdin=source, stdout=subprocess.PIPE) as proc:
        bad = []
        for i in range(len(units)):
            expected = proc.stdout.read(size)
            if len(expected) != size:
                raise ValueError("incomplete FFmpeg output")
            if args.hashes and hashlib.sha256(expected).hexdigest() != hashes[i]:
                bad.append(i)
            if args.compare and untile(data.read(padded), w, h) != expected:
                bad.append(i)
        if proc.stdout.read(1) or proc.wait() or bad:
            raise ValueError(f"decode failure or different frames: {bad}")
    if args.pack:
        with args.pack.open("wb") as output:
            for unit in units:
                output.write((struct.pack("<I", len(unit))+unit).ljust(block, b"\0"))
        print(f"Prepared {len(units)} IDRs, HEIGHT={h}")
    else:
        print(f"PASS: {len(units)} frames, {len(units)*size} identical NV12 samples")


if __name__ == "__main__":
    main()
