#!/bin/bash
# Run from a private directory containing probe/ and the diagnostic module.
set -eu
cd "$(dirname "$0")"
d="$PWD/probe"
test -x "$d/system/bin/linker"
test ! -e /dev/cannon-vcu-test
test ! -e /sys/module/cannon_vcu_caps
mkdir -p "$d/sys/firmware/devicetree/base"
printf "MT6853\0" > "$d/sys/firmware/devicetree/base/model"
mkdir -p "$d/dev" "$d/proc" "$d/tmp"
chmod 1777 "$d/tmp"
if [[ ${LIVE:-0} = 1 ]]; then
 test "${VPUD_PRELOAD:-}" = /vendor/lib/libcannon_event.so
 test -s "$d$VPUD_PRELOAD"
 export CANNON_MV=1
fi
if [[ ${FFMPEG_DEC:-0} = 1 || ${FFMPEG_ENC:-0} = 1 ]]; then
 test -x ./ffmpeg
 test -s ffmpeg-m2m.sh
 if [[ ${FFMPEG_DEC:-0} = 1 ]]; then
  test "${V4L2_DEC:-0}:${FFMPEG_ENC:-0}" = 1:0
  test -s input.mp4
 else
  test "${V4L2_ENC:-0}" = 1
 fi
fi
if [[ ${FFMPEG_BENCH:-0} = 1 ]]; then
 test "${FFMPEG_DEC:-0}" = 1
fi
if [[ ${SAVE_NV12:-0} = 1 ]]; then
 test "${FFMPEG_DEC:-0}:${FFMPEG_BENCH:-0}:${PERSISTENT:-0}" = 1:0:1
fi
enc_loaded=0
check_frontend() {
 if [[ ${PERSISTENT:-0} = 1 ]]; then
  test "$(cat /sys/module/cannon_venc/parameters/persistent)" = Y
 else
  test ! -e /sys/module/cannon_venc
 fi
 test -e /sys/module/v4l2_mem2mem
}
if [[ ${CANNON_STREAM:-0} =~ ^[234]$ ]]; then
 [[ ${V4L2_DEC:-0}:${PERSISTENT:-0}:${FFMPEG_DEC:-0}:${EXTERNAL_DEC:-0} == 1:1:1:0 ]]
 [[ $FRAMES =~ ^[1-9][0-9]{0,5}$ && $FRAMES -le 432000 ]]
else
 [[ ${FRAMES:-0} =~ ^([1-9][0-9]{0,2}|0)$ ]] || exit 2
fi
started=$(python3 -I -c 'import time; print(time.monotonic())')
check_log() {
 python3 -I - "$started" <<'PYTHON'
import re, subprocess, sys
start = float(sys.argv[1])
lines = subprocess.check_output(["dmesg", "--color=never"], text=True, errors="replace")
stamps = re.findall(r"^\[\s*(\d+\.\d+)\] (.*)$", lines, re.M)
if not stamps or float(stamps[0][0]) > start:
    sys.exit("Incomplete kernel log")
for ts, msg in stamps:
    if float(ts) >= start and re.search(
            r"mtk-iommu.*fault|mtk_iommu_isr:.*suppressed|Oops:|WARNING: CPU:|"
            r"cannon-venc.*(busy|bad (IDR|AVC picture))|cannon-vcu:.*(still busy|AVC MV|rearm failed|reference mismatch)", msg):
        sys.exit("Hardware check failed: " + msg)
PYTHON
}
h=${HEIGHT:-240}
encoder=h264
if [[ -n ${NATIVE_ENC:-} ]]; then
 [[ $NATIVE_ENC =~ ^[1-9][0-9]{0,9}$ && -z ${NATIVE_ID:-} ]]
 test "${PERSISTENT:-0}:${V4L2_ENC:-0}:${V4L2_DEC:-0}:${FRAMES:-0}" = 1:0:0:0
 test "${INIT_H264:-0}${CONFIGURE:-0}${TRACE_FRAME:-0}${ENCODE:-0}${HEADER:-0}${DECODE:-0}" = 111000
 check_frontend
fi
if [[ ${HEVC_ENC:-0} = 1 ]]; then
 [[ -n ${NATIVE_ENC:-} || ${V4L2_ENC:-0}:${FFMPEG_ENC:-0} = 1:1 ]]
 encoder=hevc
fi
if [[ -n ${NATIVE_ID:-} ]]; then
 w=${WIDTH:?}
 [[ $w =~ ^[1-9][0-9]{2,3}$ && $h =~ ^[1-9][0-9]{2,3}$ ]]
 (( w >= 320 && w <= 3840 && h >= 240 && h <= 2160 && !((w|h)&1) ))
 test "${V4L2_DEC:-0}:${EXTERNAL_DEC:-0}:${NEGOTIATE:-0}" = 1:1:1
else
case "$h" in
 240) w=320; rate=1000000; block=65536;;
 720) w=1280; rate=6000000; block=1048576;;
 1080) w=1920; rate=12000000; block=1048576;;
 2160) w=3840; rate=50000000; block=1048576;;
 *) exit 2;;
esac
fi
if [[ ${UHD_CLOCK:-0} = 1 ]]; then
 test "${LIVE:-0}:${STOCK_CLOCK:-0}" = 1:1
 (( w*h > 1920*1080 ))
fi
if [[ ${STOCK_CLOCK:-0} = 1 ]]; then
 test "${LIVE:-0}" = 1
fi
if [[ ${LIVE:-0} = 1 ]] && (( w*h > 1920*1080 )); then
 # Full-batch diagnostic keeps MT21 copies until userspace has read them.
 test "$(awk '/MemAvailable:/ {print $2}' /proc/meminfo)" -gt 1500000
fi
if [[ $h != 240 ]]; then
 test "$(stat -c %s "$d/sys/firmware/devicetree/base/chosen/atag,devinfo")" -eq 404
fi
if [[ ${V4L2_ENC:-0} = 1 ]]; then
 gop=${GOP:-1}
 if [[ $encoder = hevc ]]; then
  [[ ${QMIN:-2}:${QMAX:-51} = 2:51 ]] || { echo "HEVC uses automatic QP" >&2; exit 2; }
 fi
 rate=${BITRATE:-$rate}
 qmin=${QMIN:-2}
 qmax=${QMAX:-51}
 [[ $rate =~ ^[1-9][0-9]{4,8}$ && $qmin =~ ^(0|[1-9][0-9]?)$ && $qmax =~ ^(0|[1-9][0-9]?)$ ]] || exit 2
 (( rate >= 64000 && rate <= 100000000 && qmin <= qmax && qmax <= 51 )) || exit 2
 [[ $gop =~ ^([1-9]|[12][0-9]|30)$ ]] || exit 2
 test "${FRAMES:-0}" = 0
 check_frontend
 pixel=nv12
 source_file=input.nv12
 frame=$((w*h*3/2))
 convert=()
 if [[ ${YUYV:-0} = 1 ]]; then
  test "${FFMPEG_ENC:-0}:$h" = 1:720
  pixel=yuyv422
  source_file=input.yuyv
  frame=$((w*h*2))
 fi
 if [[ ${CAMERA_NV12:-0} = 1 ]]; then
  test "${FFMPEG_ENC:-0}:$h:$pixel" = 1:720:nv12
 fi
 if [[ ${YUYV:-0} = 1 || ${CAMERA_NV12:-0} = 1 ]]; then
  # Both camera formats use limited-range BT.601. The 720p
  # encoder preset signals limited-range BT.709.
  convert=(-vf scale=in_color_matrix=bt601:out_color_matrix=bt709:in_range=tv:out_range=tv,format=nv12)
 fi
 if [[ ${PIPE_FRAMES:-0} != 0 ]]; then
  test "${PERSISTENT:-0}:${FFMPEG_ENC:-0}" = 1:1
  [[ $PIPE_FRAMES =~ ^([1-9]|[12][0-9]|30)$ && -p /dev/stdin ]] || exit 2
  source_file=pipe:0
  n=$PIPE_FRAMES
  convert+=(-frames:v "$n")
 else
  bytes=$(stat -c %s "$source_file")
  n=$((bytes/frame))
  (( n >= 1 && n <= 60 && bytes == n*frame ))
 fi
 key_args=()
 key=0
 if [[ -n ${KEYFRAME_AT:-} ]]; then
  test "${FFMPEG_ENC:-0}" = 1
  [[ $KEYFRAME_AT =~ ^[1-9][0-9]?$ ]] || exit 2
  key=$KEYFRAME_AT
  (( key < n )) || exit 2
  key_args=(-force_key_frames "expr:eq(n,$key)")
 fi
 test "${INIT_H264:-0}${CONFIGURE:-0}${TRACE_FRAME:-0}${ENCODE:-0}${HEADER:-0}${DECODE:-0}" = 111000
fi
native_args=()
if [[ $encoder = hevc ]]; then native_args+=(hevc_encode=1); fi
module_frames=${FRAMES:-0}
if [[ ${V4L2_DEC:-0} = 1 ]]; then
 if [[ ${SAVE_NV12:-0} = 1 ]]; then
  (( $(df -Pk . | awk 'END{print $4}') > (w*h*3/2*FRAMES)/1024 + 524288 ))
 fi
 # Only the test client needs to know the total length.
 module_frames=0
 test "${LIVE:-0}:${DECODE:-0}:${V4L2_ENC:-0}" = 1:1:0
 if [[ ${EXTERNAL_DEC:-0} = 1 ]]; then
  test "${PERSISTENT:-0}:${NEGOTIATE:-0}:${LAZY_DECODE:-0}:${INTER:-0}" = 1:1:1:1
  module_frames=300
  if [[ -n ${NATIVE_ID:-} ]]; then
   module_frames=432000
   native_args=(native_uid="$NATIVE_UID" native_width="$w" native_height="$h")
  fi
 elif [[ ${PERSISTENT:-0} = 1 && ${FFMPEG_DEC:-0} = 1 ]]; then
  test -s check.h264
 else
  test -s v4l2.h264
 fi
 if [[ ${EXTERNAL_DEC:-0} != 1 ]]; then test "${FRAMES:-0}" -gt 0; fi
 check_frontend
fi
module_height=$h
if [[ ${NEGOTIATE:-0} = 1 ]]; then module_height=240; fi
if [[ ${HEVC_PROBE:-0} = 1 ]]; then
 test "${VPUD_PRELOAD:-}" = /vendor/lib/libhevc_fixture.so
 test -s "$d$VPUD_PRELOAD"
 native_args+=(hevc_probe=1)
fi
insmod ./cannon_vcu_caps.ko negotiate="${NEGOTIATE:-0}" lazy_decode="${LAZY_DECODE:-0}" inter="${INTER:-0}" m2m_decode="${V4L2_DEC:-0}" uhd_clock="${UHD_CLOCK:-0}" stock_clock="${STOCK_CLOCK:-0}" height="$module_height" sizes="${SIZES:-0}" init_h264="${INIT_H264:-0}" configure="${CONFIGURE:-0}" trace_frame="${TRACE_FRAME:-0}" encode="${ENCODE:-0}" header="${HEADER:-0}" decode="${DECODE:-0}" live="${LIVE:-0}" frames="$module_frames" "${native_args[@]}"
cleanup(){
 if mountpoint -q "$d/proc";then umount "$d/proc";fi
 if mountpoint -q "$d/dev";then umount "$d/dev";fi
 if [[ $enc_loaded = 1 ]]; then rmmod cannon_venc; fi
 if [[ -n ${NATIVE_ID:-} ]]; then
  local params=/sys/module/cannon_vcu_caps
  for i in {1..150}; do
   [[ $(cat "$params/refcnt") == 0 ]] && break
   sleep .02
  done
  if [[ $(cat "$params/refcnt") != 0 ]]; then
   echo 'VCU still referenced, retaining module' >&2
   return 1
  fi
  local idle=0
  for i in 1 2 3; do
   idle=$(cat "$params/parameters/dec_idle") || idle=0
   [[ $idle == 1 ]] && break
   sleep .05
  done
  if [[ $idle != 1 ]]; then
   echo 'DMA not idle, retaining VCU mappings' >&2
   return 1
  fi
 fi
 rmmod cannon_vcu_caps
 if [[ ${STOCK_CLOCK:-0} = 1 && -r /sys/kernel/debug/clk/vdec_sel/clk_rate ]]; then
  test "$(cat /sys/kernel/debug/clk/vdec_sel/clk_rate)" = 218400000
 fi
}
trap cleanup EXIT
if [[ ${FRAMES:-0} != 0 && ${V4L2_DEC:-0} != 1 ]]; then
 if [[ ${LIVE:-0} = 1 ]]; then
 test "$(stat -c %s stream.bin)" -eq "$((FRAMES*block))"
 cat stream.bin > /dev/cannon-vcu-test
 else
 test "$(stat -c %s input.nv12)" -eq "$((FRAMES*115200))"
 cat input.nv12 > /dev/cannon-vcu-test
 fi
fi
mount -t tmpfs -o nosuid,noexec,size=2m tmpfs "$d/dev"
mount -t proc -o ro,nosuid,nodev,noexec,hidepid=2 proc "$d/proc"
for i in null zero urandom random; do
 mknod -m 666 "$d/dev/$i" c 1 "$((16#$(stat -c %T /dev/$i)))"
done
IFS=: read -r major minor </sys/class/misc/cannon-vcu-test/dev
mknod -m 600 "$d/dev/vcu" c "$major" "$minor"
chown 65534:65534 "$d/dev/vcu"
ulimit -c 0
mkdir -p "$d/dev/socket"
python3 -I logdw.py > codec.log &
logger_pid=$!
for i in {1..50}; do [[ -S "$d/dev/socket/logdw" ]] && break; sleep .01; done
run() {
 # ARM32 bionic uses a 16-bit mutex owner even if the host PID is larger.
 unshare --pid --fork --kill-child timeout -k 1 "${VPUD_SECONDS:-2}" python3 -I - "$d" "$@" <<'PYTHON'
import os, sys, time, signal
from pathlib import Path

# A bounded supervisor in the private PID namespace. Only stop our
# own unreaped child, after the bootstrap or final consumer has finished.
if os.environ.get("PERSISTENT") == "1":
    def finished():
        if os.environ.get("EXTERNAL_DEC") == "1":
            return (Path("/sys/module/cannon_vcu_caps/parameters/client_closed").read_text().strip() == "Y"
                    or Path("client-exited").exists())
        return Path(sys.argv[1], "dev/client-done").exists()

    if os.environ.get("LAZY_DECODE") == "1":
        state = Path("/sys/module/cannon_vcu_caps/parameters/activated")
        deadline = time.monotonic() + 10
        while True:
            if os.environ.get("NATIVE_ID") and time.monotonic() > deadline:
                selected = state.with_name("selected").read_text().strip()
                if selected != "Y":
                    sys.exit(1)
            value = int(state.read_text())
            if value == 1:
                break
            if value == 0 and os.environ.get("EXTERNAL_DEC") == "1" and finished():
                sys.exit(0)
            if value < 0 or finished():
                sys.exit(1)
            time.sleep(0.005)
    child = os.fork()
    if child:
        decode = os.environ.get("V4L2_DEC") == "1"
        captured = Path("/sys/module/cannon_vcu_caps/parameters/captured")
        while True:
            pid, status = os.waitpid(child, os.WNOHANG)
            if pid:
                sys.exit(os.waitstatus_to_exitcode(status))
            if (finished() if decode else int(captured.read_text()) > 0):
                os.kill(child, signal.SIGKILL)
                os.waitpid(child, 0)
                sys.exit(0)
            time.sleep(0.01)
env = {"LD_LIBRARY_PATH": "/vendor/lib"}
if os.environ.get("VPUD_PRELOAD"):
    env["LD_PRELOAD"] = os.environ["VPUD_PRELOAD"]
if os.environ.get("CANNON_MV") == "1":
    env["CANNON_MV"] = "1"
os.chroot(sys.argv[1])
os.chdir("/")
os.setgroups([65534])
os.setgid(65534)
os.setuid(65534)
os.execve("/system/bin/linker", ["/system/bin/linker", *sys.argv[2:]], env)
PYTHON
}
run_decoder() {
 local node dev
 if [[ ${PERSISTENT:-0} != 1 ]]; then
  insmod ./cannon_venc.ko decoder=1 || return
  enc_loaded=1
 fi
 node=$(grep -lx 'Cannon H264 Decoder' /sys/class/video4linux/video*/name) || return
 dev=/dev/$(basename "$(dirname "$node")")
 if command -v udevadm >/dev/null; then udevadm settle --timeout=5 || return; fi
 v4l2-ctl -D --list-formats --list-formats-out -d "$dev" || return
 if [[ ${LAZY_DECODE:-0} = 1 ]]; then
  test "$(cat /sys/module/cannon_vcu_caps/parameters/activated)" = 0 || return 1
  if [[ ${NEGOTIATE:-0} = 1 ]]; then
   test "$(cat /sys/module/cannon_vcu_caps/parameters/selected)" = N || return 1
  fi
  echo "VDEC probe inactive"
 fi
 if [[ ${FFMPEG_DEC:-0} = 1 ]]; then
  if [[ ${CANNON_STREAM:-0} =~ ^[1234]$ ]]; then
   local report=v4l2.sha
   if [[ ${CANNON_VERIFY:-1} = 0 ]]; then report=delivered.txt; fi
   timeout -k 1 "$VPUD_SECONDS" python3 -I v4l2_decode.py "$dev" check.h264 "$w" "$h" "$FRAMES" > "$report"
   return $?
  fi
  local output=(-pix_fmt nv12 -c:v rawvideo -threads:v 1 -f framehash -hash sha256 -)
  if [[ ${FFMPEG_BENCH:-0} = 1 ]]; then
   output=(-c:v wrapped_avframe -f null -)
  elif [[ ${SAVE_NV12:-0} = 1 ]]; then
   output+=(-map 0:v:0 -fps_mode passthrough -pix_fmt nv12 -c:v rawvideo -threads:v 1 -f rawvideo decoded.part)
  fi
  timeout -k 1 "${VPUD_SECONDS:-12}" bash ffmpeg-m2m.sh "$dev" \
   -y -nofind_stream_info -c:v h264_v4l2m2m -num_output_buffers 6 -num_capture_buffers 6 \
   -i input.mp4 -map 0:v:0 -fps_mode passthrough \
   "${output[@]}" \
   > framehash.txt 2> ffmpeg.log || { tail -20 ffmpeg.log >&2; return 1; }
  grep -q "driver 'cannon-vdec'" ffmpeg.log || return 1
  grep -Fq " $FRAMES frames decoded; 0 decode errors;" ffmpeg.log || return 1
  grep -Fq " $FRAMES frames encoded;" ffmpeg.log || return 1
  if [[ ${FFMPEG_BENCH:-0} = 1 ]]; then
   grep 'speed=' ffmpeg.log
   return
  fi
  awk -F, -v expected="${TIMEBASE:-1/30}" -v n="$FRAMES" -v bytes="$((w*h*3/2))" '
   $0 == "#tb 0: " expected {tb=1}
   /^0,/ {
    if ($3+0 != i+0 || $4+0 != 1 || $5+0 != bytes) exit 1
    gsub(/[[:space:]]/, "", $6)
    print $6
    i++
   }
   END {if (!tb || i != n) exit 1}
  ' framehash.txt > v4l2.sha
  return
 fi
 timeout -k 1 "${VPUD_SECONDS:-12}" python3 -I v4l2_decode.py "$dev" v4l2.h264 "$w" "$h" "$FRAMES" > v4l2.sha
}
rc=0
client=0
if [[ ${V4L2_DEC:-0} = 1 ]]; then
 run /vendor/bin/vpud -f &
 pid=$!
 if [[ ${EXTERNAL_DEC:-0} = 1 ]]; then
  if [[ -n ${NATIVE_ID:-} ]]; then
   printf %s "$NATIVE_ID" > /sys/module/cannon_venc/parameters/ready_id
  fi
  echo VDEC_READY
  if [[ -n ${NOTIFY_SOCKET:-} ]]; then
   systemd-notify --ready --status="Waiting for one Cannon H.264 decoder client"
  fi
 else
  run_decoder || client=$?
 fi
 if [[ ${EXTERNAL_DEC:-0} != 1 && ${PERSISTENT:-0} = 1 && ( $client = 0 || ${LAZY_DECODE:-0} = 1 ) ]]; then
  : > "$d/dev/client-done"
 fi
 wait "$pid" || rc=$?
else
 run /vendor/bin/vpud -f || rc=$?
fi
echo "exit=$rc"
if [[ ${PERSISTENT:-0} = 1 ]]; then : > "$d/dev/logger-done"; fi
wait "$logger_pid"
tail -10 codec.log
for attr in /sys/module/cannon_vcu_caps/parameters/*; do
 if [[ ${attr##*/} != decoder_client && ${attr##*/} != dec_idle ]]; then grep -H . "$attr"; fi
done
if [[ ${SIZES:-0} = 1 && ${INIT_H264:-0} = 0 ]]; then
 # The old 12-line tail dropped formats from the beginning of the reply.
 # Reject incomplete logs instead of treating a missing row as unsupported.
 dmesg --color=never | awk -v start="$started" '
  /^\[[[:space:]]*[0-9.]+\] cannon-vcu: / {
   sub(/^\[[[:space:]]*/, "")
   if ($1+0 < start) next
   if ($3 == "sizes" && ($4 == "dec" || $4 == "enc")) {
    seen[$4]++
    print
   } else if (($3 == "dec" || $3 == "enc") && $5 == "formats") {
    expected[$3]=$4
    print
   }
  }
  END {
   if (!expected["enc"] || !expected["dec"] ||
       expected["enc"] != seen["enc"] || expected["dec"] != seen["dec"]) {
    print "Incomplete VCU capabilities" > "/dev/stderr"
    exit 1
   }
  }'
else
 dmesg | grep 'cannon-vcu:' | tail -12
fi
case "$rc" in 0|124|137) ;; *) exit "$rc";; esac
if [[ ${TRACE_FRAME:-0} = 1 ]]; then
 params=/sys/module/cannon_vcu_caps/parameters
 if [[ ${EXTERNAL_DEC:-0} = 1 ]]; then
  test "$rc" = 0
  if [[ -f client-exited && $(cat "$params/activated") == 0 && $(cat "$params/delivered") == 0 ]]; then
   echo VDEC_UNUSED
   exit 0
  fi
  test "$(cat "$params/client_closed")" = Y
  count=$(cat "$params/delivered")
  if [[ -n ${NATIVE_ID:-} ]]; then
   if [[ $(cat "$params/cancelled") == Y || $count = 0 ]]; then
    echo "VDEC_FALLBACK delivered=$count activated=$(cat "$params/activated")"
    exit 0
   fi
   (( count <= 432000 ))
  else
   (( count > 0 && count <= 300 ))
  fi
  test "$(cat "$params/completed")" = "$count"
  test "$(cat "$params/mv_ok")" = "$count"
  check_log
  echo "VDEC_CLOSED frames=$count"
  exit 0
 fi
 if [[ ${HEVC_PROBE:-0} = 1 ]]; then
  test "$(cat "$params/parsed")" = 1
  echo HEVC_HEADERS_OK
  echo "hevc_refs=$(cat "$params/hevc_refs")"
  test "$(cat "$params/hevc_refs")" = 1
  echo HEVC_SHADOW_REFS_OK
  exit 0
 fi
 if [[ ${HEADER:-0} = 1 ]]; then echo "Header-only mode is diagnostic"; exit 2; fi
 if [[ ${LIVE:-0} = 1 ]]; then
  if [[ ${NEGOTIATE:-0} = 1 ]]; then
   test "$(cat "$params/selected")" = Y
   test "$(cat "$params/height")" = "$h"
  fi
  count=${FRAMES:-0}
  if [[ $count = 0 ]]; then count=1; else test "$(cat "$params/delivered")" = "$count"; fi
  test "$(cat "$params/completed")" = "$count"
  test "$(cat "$params/mv_ok")" = "$count"
  if [[ ${INTER:-0} = 1 ]]; then
   raw=v4l2.h264
   if [[ ${PERSISTENT:-0} = 1 && ${FFMPEG_DEC:-0} = 1 ]]; then raw=check.h264; fi
   counts=$(python3 -I avc-count.py "$count" "$raw")
   read -r p_count b_count <<<"$counts"
   test "$(cat "$params/reference_ok")" = "$p_count"
   test "$(cat "$params/b_ok")" = "$b_count"
  fi
  if [[ ${UHD_CLOCK:-0} = 1 ]]; then
   test "$(cat "$params/dec_rate")" = 546000000
  elif [[ ${STOCK_CLOCK:-0} = 1 ]]; then
   test "$(cat "$params/dec_rate")" = 416000000
  fi
  check_log
  if [[ ${V4L2_DEC:-0} = 1 ]]; then
   test "$client" = 0
   if [[ ${CANNON_VERIFY:-1} = 0 && ${CANNON_STREAM:-0} =~ ^[234]$ ]]; then
    grep -Fxq "delivered=$count" delivered.txt
   elif [[ ${FFMPEG_BENCH:-0} != 1 ]]; then
    test "$(wc -l < v4l2.sha)" = "$count"
   fi
   exit 0
  fi
  cat /dev/cannon-vcu-test > decoded.raw
  test "$(stat -c %s decoded.raw)" -eq "$((count*w*((h+31)/32*32)*3/2))"
  exit
 fi
 test "$(cat "$params/captured")" -gt 0
 if [[ -n ${NATIVE_ENC:-} ]]; then
  test "$rc" = 0
  test "$(cat "$params/configured")" = 1
  # vpud has exited. Only the kernel owns the validated workspace now.
  # The encoder drops its symbol reference before clearing the request.
  python3 -I - "$NATIVE_ENC" <<'PYTHON'
from pathlib import Path
import select, sys
params = Path("/sys/module/cannon_venc/parameters")
with (params/"request_id").open("rb", buffering=0) as req:
    poll = select.poll()
    poll.register(req, select.POLLPRI | select.POLLERR)
    (params/"ready_id").write_text(sys.argv[1])
    while True:
        req.seek(0)
        if int(req.read(64)) != int(sys.argv[1]):
            break
        poll.poll(2000)
PYTHON
  test "$(cat /sys/module/cannon_vcu_caps/refcnt)" = 0
  echo "VENC_CLOSED id=$NATIVE_ENC codec=$encoder height=$h"
  exit 0
 fi
 if [[ ${V4L2_ENC:-0} = 1 ]]; then
  if [[ ${PERSISTENT:-0} != 1 ]]; then
   insmod ./cannon_venc.ko
   enc_loaded=1
  fi
  node=$(grep -lx 'Cannon H264 Encoder' /sys/class/video4linux/video*/name)
  dev=/dev/$(basename "$(dirname "$node")")
  if command -v udevadm >/dev/null; then udevadm settle --timeout=5; fi
  if [[ ${FFMPEG_ENC:-0} = 1 ]]; then
   v4l2-ctl -d "$dev" --list-ctrls-menus --get-output-parm > controls.log
   qp_args=(-qmin "$qmin" -qmax "$qmax")
   if [[ $encoder = hevc ]]; then qp_args=(); fi
   timeout -k 2 20 bash ffmpeg-m2m.sh "$dev" -y \
    -f rawvideo -video_size "${w}x${h}" -framerate 30 -pixel_format "$pixel" -i "$source_file" "${convert[@]}" \
    -pix_fmt nv12 -c:v "${encoder}_v4l2m2m" -bf 0 "${key_args[@]}" -g "$gop" -b:v "$rate" "${qp_args[@]}" -num_output_buffers 4 \
    -num_capture_buffers 4 -f "$encoder" "v4l2.$encoder" 2> ffmpeg.log
   grep -q "driver 'cannon-venc'" ffmpeg.log
  else
  time timeout -k 2 20 v4l2-ctl -d "$dev" \
   --set-ctrl="video_gop_size=$gop,video_bitrate=$rate,h264_minimum_qp_value=$qmin,h264_maximum_qp_value=$qmax" --set-fmt-video-out=width=$w,height=$h,pixelformat=NV12 \
   --set-fmt-video=width=$w,height=$h,pixelformat=H264 \
   --stream-out-mmap=2 --stream-mmap=2 --stream-from=input.nv12 \
   --stream-to=v4l2.h264 --stream-count="$n"
  fi
  check_log
  if [[ $encoder = hevc ]]; then
   python3 -I - "$n" "$gop" "$key" <<'PYHEVC'
import re, sys
from pathlib import Path
n, gop, key = map(int, sys.argv[1:])
units = re.split(b'\x00\x00\x00?\x01', Path('v4l2.hevc').read_bytes())
types = [b[0] >> 1 for b in units[1:] if len(b) >= 3]
expected = []
for i in range(n):
    expected.extend([1] if (i if i < key else i - key) % gop else [32, 33, 34, 19])
if units[0] or len(types) != len(units) - 1 or [19 if t == 20 else t for t in types] != expected:
    sys.exit(f"Unexpected HEVC NAL sequence {types[:20]}")
print(f"V4L2 HEVC: {n} frames, GOP {gop}")
PYHEVC
   exit 0
  fi
  test -s v4l2.h264
  python3 -I - "$n" "$gop" "$key" <<'PYTHON'
import sys
from pathlib import Path
n, gop, key = map(int, sys.argv[1:])
prefix, *frames = Path('v4l2.h264').read_bytes().split(bytes.fromhex("0000000109"))
if prefix or len(frames) != n:
    sys.exit("Incomplete V4L2 output")
for i, packet in enumerate(frames):
    if (i if i < key else i - key) % gop:
        if not packet.startswith(bytes.fromhex("300000000141")):
            sys.exit(f"Expected P at frame {i}")
    elif (not packet.startswith(bytes.fromhex("100000000167")) or
          bytes.fromhex("0000000168") not in packet or
          bytes.fromhex("0000000165") not in packet):
        sys.exit(f"Expected SPS, PPS and IDR at frame {i}")
print(f"V4L2 AVC: {n} frames, GOP {gop}")
PYTHON
 elif [[ ${ENCODE:-0} = 1 ]]; then
  check_log
  cat /dev/cannon-vcu-test > frame.h264
  test -s frame.h264
 fi
 exit
fi
test "$(cat /sys/module/cannon_vcu_caps/parameters/answered)" = 3
if [[ ${INIT_H264:-0} = 1 ]]; then
 test "$(cat /sys/module/cannon_vcu_caps/parameters/closed)" = 3
fi
if [[ ${CONFIGURE:-0} = 1 ]]; then
 test "$(cat /sys/module/cannon_vcu_caps/parameters/configured)" = 1
fi
