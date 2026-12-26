#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Root-only, private Cannon test directory. Trusted synthetic material only.
set -euo pipefail
cd "$(dirname "$0")"
[[ $EUID = 0 && $(stat -c '%u:%a' .) = 0:700 ]]
exec 9<.
flock -n 9 || { echo 'Codec session busy' >&2; exit 1; }
test ! -e /sys/module/cannon_vcu_caps
test ! -e /dev/cannon-vcu-test
own_dep=0
own_front=0
release_job() {
 # Never force removal after a failed hardware shutdown.
 if [[ -e /sys/module/cannon_vcu_caps ]]; then
  echo 'VCU still active, retaining dependencies' >&2
  exit 1
 fi
 if (( own_front )); then rmmod cannon_venc || exit 1; fi
 if (( own_dep )); then rmmod v4l2_mem2mem || exit 1; fi
}
start_front() {
 insmod ./cannon_venc.ko persistent=1
 own_front=1
 if command -v udevadm >/dev/null; then udevadm settle --timeout=5; fi
 idle
}
prepare_job() {
 trap release_job EXIT
 if [[ ! -e /sys/module/v4l2_mem2mem ]]; then
  insmod ./v4l2-mem2mem.ko
  own_dep=1
 fi
 if [[ ! -e /sys/module/cannon_venc ]]; then
  start_front
 else
  idle
 fi
}

idle() {
 test "$(cat /sys/module/cannon_venc/parameters/persistent)" = Y
 python3 -I check-idle.py
}
case ${1:-} in
 start)
  test ! -e /sys/module/cannon_venc
  test -e /sys/module/v4l2_mem2mem
  trap release_job EXIT
  start_front
  trap - EXIT
  exit;;
 stop)
  idle
  rmmod cannon_venc
  exit;;
 idle) idle; exit;;
 serve-once|serve)
  limit=1
  if [[ $1 = serve ]]; then
   (( $# <= 2 ))
   limit=${2:-0}
   [[ $limit =~ ^(0|[1-9][0-9]{0,4})$ ]] || exit 2
  else
   test "$#" = 1
  fi
  prepare_job
  completed=0
  while (( !limit || completed < limit )); do
   if [[ -f client-exited ]]; then unlink client-exited; fi
   echo "VDEC_SESSION $((completed + 1))"
   env -i NOTIFY_SOCKET="${NOTIFY_SOCKET:-}" PATH=/usr/bin:/bin:/usr/sbin:/sbin LC_ALL=C PERSISTENT=1 \
     VPUD_PRELOAD=/vendor/lib/libcannon_event.so INIT_H264=1 TRACE_FRAME=1 \
     LIVE=1 V4L2_DEC=1 DECODE=1 INTER=1 NEGOTIATE=1 LAZY_DECODE=1 \
     EXTERNAL_DEC=1 VPUD_SECONDS=55 unshare -m --propagation private bash test-caps.sh
   test ! -e /sys/module/cannon_vcu_caps
   test ! -e /dev/cannon-vcu-test
   idle
   completed=$((completed + 1))
  done
  echo "VDEC_DONE sessions=$completed"
  exit;;
 encode|hevc|pipe|decode) ;;
 *) echo 'Usage: codec-job.sh start|idle|stop|serve-once|serve [COUNT]|encode HEIGHT|hevc HEIGHT|pipe HEIGHT FRAMES|decode [HEIGHT FRAMES]' >&2; exit 2;;
esac
if [[ $1 = decode ]]; then
 test -s input.mp4
 opts=()
 if [[ ${CANNON_STREAM:-0} =~ ^[234]$ ]]; then opts=(--play); fi
 preset=$(python3 -I avc-info.py input.mp4 "${opts[@]}")
 read -r detected frames timebase <<<"$preset"
 if [[ $# = 1 ]]; then
  set -- decode "$detected" "$frames"
 elif [[ $# != 3 || $2 != "$detected" || $3 != "$frames" ]]; then
  echo "MP4 requires decode $detected $frames" >&2
  exit 2
 fi
 echo "AVC ${detected}p, timebase=$timebase, $frames frames"
fi
case ${2:-} in
 240|720|1080|2160) height=$2;;
 *) exit 2;;
esac
[[ ${CAMERA_NV12:-0} =~ ^[01]$ && ${YUYV:-0} =~ ^[01]$ && ${SAVE_NV12:-0} =~ ^[01]$ ]] || exit 2
# Do not inherit diagnostic flags from the invoking environment.
common=(env -i PATH=/usr/bin:/bin:/usr/sbin:/sbin LC_ALL=C PERSISTENT=1
        VPUD_PRELOAD=/vendor/lib/libcannon_event.so INIT_H264=1 TRACE_FRAME=1 HEIGHT="$height")
runner=(unshare -m --propagation private bash test-caps.sh)
codec() {
 local node dev
 node=$(grep -lx "Cannon H264 $1" /sys/class/video4linux/video*/name)
 dev=/dev/$(basename "$(dirname "$node")")
 shift
 timeout -k 2 "${unpack_limit:-20}" bash ffmpeg-m2m.sh "$dev" -y "$@"
}
if [[ $1 = encode || $1 = hevc || $1 = pipe ]]; then
 stream=v4l2.h264
 target=encoded.mp4
 if [[ $1 = hevc ]]; then
  common+=(HEVC_ENC=1)
  stream=v4l2.hevc
  target=encoded-hevc.mp4
 fi
 if [[ ${CAMERA_NV12:-0} = 1 ]]; then
  [[ $height = 720 && ${YUYV:-0} = 0 ]] || exit 2
 fi
 pipe_frames=0
 if [[ $1 = pipe ]]; then
  test "$#" = 3
  [[ $3 =~ ^([1-9]|[12][0-9]|30)$ && -p /dev/stdin ]] || exit 2
  pipe_frames=$3
 else
  test "$#" = 2
 fi
 if [[ $1 != pipe ]]; then
  if [[ ${YUYV:-0} = 1 ]]; then test -s input.yuyv; else test -s input.nv12; fi
 fi
 prepare_job
 "${common[@]}" PIPE_FRAMES="$pipe_frames" CAMERA_NV12="${CAMERA_NV12:-0}" YUYV="${YUYV:-0}" CONFIGURE=1 V4L2_ENC=1 FFMPEG_ENC=1 GOP="${GOP:-30}" \
    BITRATE="${BITRATE:-}" QMIN="${QMIN:-2}" QMAX="${QMAX:-51}" KEYFRAME_AT="${KEYFRAME_AT:-}" \
    "${runner[@]}" >encoder.log
 idle
 codec Encoder -r 30 -i "$stream" -map 0:v:0 -c copy \
    -bsf:v 'setts=pts=N:dts=N:duration=1:time_base=1/30' \
    -video_track_timescale 90000 -movflags +faststart -f mp4 encoded.part >pack.log 2>&1
 mv -fT encoded.part "$target"
 tail -1 encoder.log
else
 test "$#" = 3
 deadline=55
 unpack_limit=20
 if [[ ${CANNON_STREAM:-0} =~ ^[234]$ ]]; then
  [[ $3 =~ ^[1-9][0-9]{0,5}$ && $3 -le 432000 && ${SAVE_NV12:-0} = 0 ]]
  # Absolute deadline in addition to per-frame and client progress timeouts.
  seconds=$(( (frames * ${timebase%/*} + ${timebase#*/} - 1) / ${timebase#*/} ))
  if (( frames > 300 )); then
   deadline=$((55 + seconds * 2))
   unpack_limit=$((20 + seconds / 4))
  fi
  [[ ${CANNON_VERIFY:-0} =~ ^[01]$ ]]
  (( $(df -Pk . | awk 'END{print $4}') > $(stat -Lc %s input.mp4)/1024 + 524288 ))
 else
  [[ $3 =~ ^[1-9][0-9]{0,2}$ ]] && (( 10#$3 <= 300 )) || exit 2
 fi
 test -s input.mp4
 prepare_job
 # Obtain the reference picture counts from the same MP4, not a stale sidecar.
 codec Decoder -nofind_stream_info -i input.mp4 -map 0:v:0 -c copy \
    -bsf:v h264_mp4toannexb -f h264 check.h264 >unpack.log 2>&1
 python3 -I avc-count.py "$3" check.h264 >/dev/null
 clocks=()
 if [[ $height = 2160 ]]; then clocks=(STOCK_CLOCK=1 UHD_CLOCK=1); fi
 "${common[@]}" TIMEBASE="$timebase" NEGOTIATE=1 LAZY_DECODE=1 LIVE=1 V4L2_DEC=1 FFMPEG_DEC=1 DECODE=1 INTER=1 FRAMES="$3" \
    CANNON_UID="${CANNON_UID:-}" CANNON_WAYLAND="${CANNON_WAYLAND:-}" \
    CANNON_VERIFY="${CANNON_VERIFY:-1}" CANNON_STREAM="${CANNON_STREAM:-0}" SAVE_NV12="${SAVE_NV12:-0}" VPUD_SECONDS="$deadline" "${clocks[@]}" "${runner[@]}" >decoder.log
 idle
 if [[ ${SAVE_NV12:-0} = 1 ]]; then
  python3 -I - "$height" "$3" <<'PY'
from hashlib import sha256
from pathlib import Path
import sys
h, count = map(int, sys.argv[1:])
size = {240:320, 720:1280, 1080:1920, 2160:3840}[h] * h * 3 // 2
hashes = Path("v4l2.sha").read_text().splitlines()
if len(hashes) != count:
    raise SystemExit("Frame count mismatch")
with open("decoded.part", "rb") as frames:
    for i, digest in enumerate(hashes):
        data = frames.read(size)
        if len(data) != size or sha256(data).hexdigest() != digest:
            raise SystemExit(f"NV12 mismatch at frame {i}")
    if frames.read(1):
        raise SystemExit("Unexpected trailing frame data")
PY
  mv -fT decoded.part decoded.nv12
 fi
 if [[ ${CANNON_STREAM:-0} =~ ^[1234]$ ]]; then
  echo "DMA-BUF frames=$3"
 else
  grep 'frames decoded;' ffmpeg.log
 fi
fi
