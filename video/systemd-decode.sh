#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# One transient unit per trusted sample. No unit files installed.
set -euo pipefail
cd "$(dirname "$0")"
[[ $EUID = 0 && $(stat -c '%u:%a' .) = 0:700 ]]
test -x ./ffmpeg
test -x /usr/bin/systemd-notify
test -s input.mp4
exec 8>.decoder-lock
flock -n 8 || exit 1
preset=$(python3 -I avc-info.py input.mp4)
read -r height frames timebase <<<"$preset"
unit=cannon-vdec-job.service
systemd-run --unit="$unit" --service-type=notify --working-directory="$PWD" \
 --property=NotifyAccess=all --property=KillMode=mixed \
 --property=TimeoutStartSec=15 --property=TimeoutStopSec=70 \
 --property=LimitCORE=0 --property=PrivateMounts=yes \
 /usr/bin/bash ./codec-job.sh serve-once
rc=0
timeout -k 2 50 unshare -m --propagation private python3 -I decoder-client.py \
 >framehash.part 2>ffmpeg.log || rc=$?
for i in {1..650}; do
 if ! systemctl is-active --quiet "$unit"; then break; fi
 sleep .1
done
if systemctl is-active --quiet "$unit" || systemctl is-failed --quiet "$unit" ||
   [[ -e /sys/module/cannon_vcu_caps || -e /dev/cannon-vcu-test ]]; then
 echo "Check journalctl -u $unit" >&2
 exit 1
fi
test "$rc" = 0
grep -q "driver 'cannon-vdec'" ffmpeg.log
grep -F " $frames frames decoded; 0 decode errors;" ffmpeg.log
test "$(grep -c '^0,' framehash.part)" = "$frames"
grep -Fxq "#tb 0: $timebase" framehash.part
mv -fT framehash.part framehash.txt
echo "Cannon VDEC ${height}p, timebase=$timebase, $frames frames"
