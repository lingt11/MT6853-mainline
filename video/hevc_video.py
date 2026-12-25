#!/usr/bin/env python3
"""Generate short single-reference HEVC sequences and decoded NV12 checksums."""
import subprocess
import zlib


def run(*args, data=None):
    return subprocess.run(['ffmpeg', '-loglevel', 'error', *args, 'pipe:1'],
                          input=data, check=True, stdout=subprocess.PIPE).stdout


def sequence(w, h, count):
    stream = run('-f', 'lavfi', '-i', f'testsrc2=size={w}x{h}:rate=30',
                 '-frames:v', str(count), '-colorspace', 'bt470bg',
                 '-pix_fmt', 'yuv420p', '-c:v', 'libx265', '-crf', '30',
                 '-x265-params', 'pools=1:frame-threads=1:log-level=error:info=0:'
                 'repeat-headers=1:wpp=0:bframes=0:ref=1:weightp=0:scenecut=0',
                 '-f', 'hevc')
    raw = run('-f', 'hevc', '-i', 'pipe:0', '-pix_fmt', 'nv12',
              '-f', 'rawvideo', data=stream)
    marker = bytes.fromhex('000000010201')
    units = stream.split(marker)
    n = w * h
    if len(units) != count or len(raw) != count * n * 3 // 2:
        raise ValueError('Unsupported packet layout')
    for i, unit in enumerate(units):
        frame = raw[i*n*3//2:(i+1)*n*3//2]
        yield (marker if i else b'') + unit, zlib.crc32(frame[:n]), zlib.crc32(frame[n:])


print('#define CANNON_HEVC_SET 1')
names = []
for w, h in [(320, 240), (1280, 720), (640, 384)]:
    for packet, y, uv in sequence(w, h, 10 if w == 1280 else 3):
        name = f'video_{len(names)}'
        print(f'static const unsigned char {name}[] = {{')
        for offset in range(0, len(packet), 16):
            print(','.join(map(str, packet[offset:offset + 16])) + ',')
        print('};')
        names.append(f'{{{name}, sizeof({name}), {y}U, {uv}U}}')
print('#define HEVC_CLIPS ' + ', '.join(names))
