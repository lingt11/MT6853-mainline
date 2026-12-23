#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Trusted, private input only. GUI sees an inherited read-only media fd.
set -euo pipefail
cd "$(dirname "$0")"
[[ $EUID = 0 && $# == 2 && $2 =~ ^wayland-[0-9]+$ && $(stat -c '%u:%a' .) = 0:700 ]]
uid=$(id -u -- "$1")
run=/run/user/$uid
[[ $uid -gt 0 && -S $run/$2 && $(stat -c %u "$run/$2") == "$uid" ]]
info=$(python3 -I avc-info.py input.mp4 --play)
read -r height frames step <<<"$info"
case $height in
 240) width=320;;
 720) width=1280;;
 1080) width=1920;;
 2160) width=3840;;
 *) exit 2;;
esac
fps=${step#*/}/${step%/*}
exec 4<input.mp4
CANNON_STREAM=4 CANNON_VERIFY=0 SAVE_NV12=0 bash codec-job.sh decode 4<&- 3>&1 >&2 | (
 cd /
 exec runuser -u "$1" -- env -i HOME="$(getent passwd "$uid" | cut -d: -f6)" USER="$1" \
  PATH=/usr/bin:/bin LANG=C.UTF-8 XDG_SESSION_TYPE=wayland XDG_RUNTIME_DIR="$run" \
  DBUS_SESSION_BUS_ADDRESS="unix:path=$run/bus" WAYLAND_DISPLAY="$2" \
  CANNON_TEST_SOCKET="${CANNON_TEST_SOCKET:-}" /opt/cannon-player/cannon-player --cannon-frames "$width" "$height" "$fps"
)
