#!/usr/bin/env python3
"""Generate a private build-time HEVC test set. No input files accepted."""
import subprocess
import zlib


def ffmpeg(*args, data=None):
    return subprocess.run(['ffmpeg', '-loglevel', 'error', *args, 'pipe:1'],
                          input=data, check=True, stdout=subprocess.PIPE).stdout


print('#define CANNON_HEVC_SET 1')
for i, crf in enumerate((28, 23, 33, 30, 20, 35) * 2):
    stream = ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=30',
                    '-vf', f'trim=start_frame={(i % 6) * 6}', '-frames:v', '1',
                    '-colorspace', 'bt470bg', '-pix_fmt', 'yuv420p',
                    '-c:v', 'libx265', '-crf', str(crf), '-x265-params',
                    f'wpp={int(i < 6)}:pools=1:frame-threads=1:log-level=error:info=0:repeat-headers=1',
                    '-f', 'hevc')
    raw = ffmpeg('-f', 'hevc', '-i', 'pipe:0', '-pix_fmt', 'nv12',
                 '-f', 'rawvideo', data=stream)
    if len(raw) != 115200:
        raise ValueError('Expected one 320x240 frame')
    print(f'static const unsigned char hevc_clip_{i}[] = {{')
    for offset in range(0, len(stream), 16):
        print(','.join(map(str, stream[offset:offset + 16])) + ',')
    print('};')
    print(f'#define HEVC_CLIP_{i} {{hevc_clip_{i}, {len(stream)}, '
          f'{zlib.crc32(raw[:76800])}U, {zlib.crc32(raw[76800:])}U}}')
print('#define HEVC_CLIPS ' + ', '.join(f'HEVC_CLIP_{i}' for i in range(12)))
