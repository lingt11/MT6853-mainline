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
insmod ./cannon_vcu_caps.ko init_h264="${INIT_H264:-0}" configure="${CONFIGURE:-0}" trace_frame="${TRACE_FRAME:-0}" encode="${ENCODE:-0}" header="${HEADER:-0}" decode="${DECODE:-0}" live="${LIVE:-0}"
cleanup(){
 if mountpoint -q "$d/proc";then umount "$d/proc";fi
 if mountpoint -q "$d/dev";then umount "$d/dev";fi
 rmmod cannon_vcu_caps
}
trap cleanup EXIT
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
 timeout -k 1 2 env -i PATH=/usr/bin:/bin LD_LIBRARY_PATH=/vendor/lib   chroot --userspec=65534:65534 --groups=65534 "$d" /system/bin/linker "$@"
}
rc=0
run /vendor/bin/vpud -f || rc=$?
echo "exit=$rc"
wait "$logger_pid"
tail -10 codec.log
grep . /sys/module/cannon_vcu_caps/parameters/*
dmesg | grep 'cannon-vcu:' | tail -12
case "$rc" in 0|124|137) ;; *) exit "$rc";; esac
if [[ ${TRACE_FRAME:-0} = 1 ]]; then
	if [[ ${HEADER:-0} = 1 ]];then echo "Header-only mode is diagnostic"; exit 2; fi
	if [[ ${LIVE:-0} = 1 ]];then cat /dev/cannon-vcu-test > decoded.raw; test -s decoded.raw; exit;fi
	if [[ ${ENCODE:-0} = 1 ]];then cat /dev/cannon-vcu-test > frame.h264; test -s frame.h264;fi
 test "$(cat /sys/module/cannon_vcu_caps/parameters/captured)" -gt 0
 exit
fi
test "$(cat /sys/module/cannon_vcu_caps/parameters/answered)" = 3
if [[ ${INIT_H264:-0} = 1 ]]; then
 test "$(cat /sys/module/cannon_vcu_caps/parameters/closed)" = 3
fi
if [[ ${CONFIGURE:-0} = 1 ]]; then
 test "$(cat /sys/module/cannon_vcu_caps/parameters/configured)" = 1
fi
