#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise both desktop software paths without opening a camera or display.
set -euo pipefail
[[ $EUID != 0 ]] || { echo "Run as the desktop user" >&2; exit 2; }
for tool in ffmpeg ffprobe mpv gst-launch-1.0 gst-inspect-1.0; do
 command -v "$tool" >/dev/null
done
for element in av1enc av1parse dav1ddec qtdemux decodebin; do
 gst-inspect-1.0 "$element" >/dev/null
done

dir=$(mktemp -d)
trap 'rm -f -- "$dir"/{sample.mp4,mpv.log,decoded.i420}; rmdir -- "$dir"' EXIT
cd "$dir"
timeout 20 ffmpeg -nostdin -v error -f lavfi -i testsrc2=s=640x360:r=30 \
 -frames:v 8 -an -pix_fmt yuv420p -c:v libaom-av1 -usage realtime -cpu-used 8 \
 -threads 4 -row-mt 1 -lag-in-frames 0 -crf 36 -b:v 0 sample.mp4
test "$(ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,nb_frames \
 -of csv=p=0 sample.mp4)" = av1,8
timeout 12 mpv --no-config --no-audio --untimed --vo=null -v sample.mp4 >mpv.log 2>&1
grep -F 'Opening decoder libdav1d' mpv.log
grep -F 'End of file' mpv.log

# Count bytes of a tightly packed I420 stream. Fail on a silent early EOS.
bytes=$((640*360*3/2*8))
timeout 12 gst-launch-1.0 -q filesrc location=sample.mp4 ! qtdemux ! decodebin ! \
 video/x-raw,format=I420 ! filesink location=decoded.i420
test "$(stat -c %s decoded.i420)" -eq "$bytes"
timeout 20 gst-launch-1.0 -q videotestsrc num-buffers=8 ! \
 video/x-raw,format=I420,width=640,height=360,framerate=30/1 ! \
 av1enc usage-profile=realtime cpu-used=8 lag-in-frames=0 threads=4 row-mt=true ! \
 av1parse ! dav1ddec ! video/x-raw,format=I420 ! filesink location=decoded.i420
test "$(stat -c %s decoded.i420)" -eq "$bytes"
echo "AV1 software: FFmpeg, mpv, GStreamer decodebin and av1enc/dav1ddec OK (8 frames)"
