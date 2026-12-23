#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Only root-selected trusted fixtures. No media path or decoder fd reaches the GUI.
set -euo pipefail
[[ $EUID == 0 && $# -ge 3 ]] || { echo "Usage: bash play-avc.sh USER wayland-N|check FILE..." >&2; exit 2; }
user=$1
display=$2
shift 2
uid=$(id -u -- "$user")
[[ $uid -gt 0 && $user != -* ]]
kit=$(dirname "$(realpath "$0")")
[[ $(stat -c '%u:%a' "$kit") == 0:700 ]]
info=$(python3 -I "$kit/avc-info.py" "$1")
read -r height frames step <<<"$info"
case $height in
 240) width=320;;
 720) width=1280;;
 1080) width=1920;;
 2160) width=3840;;
 *) exit 2;;
esac
fps=${step#*/}/${step%/*}
runtime=/run/user/$uid
if [[ $display == check ]]; then
 sink=(checksumsink hash=sha256 sync=false)
else
 [[ $display =~ ^wayland-[0-9]+$ && -S $runtime/$display && $(stat -c %u "$runtime/$display") == "$uid" ]]
 sink=(queue max-size-buffers=4 ! videoconvert ! waylandsink sync=true)
fi
python3 -I "$kit/decode-series.py" --stream "$@" | (
 cd /
 exec runuser -u "$user" -- env -i PATH=/usr/bin:/bin HOME="$(getent passwd "$uid" | cut -d: -f6)" \
   XDG_RUNTIME_DIR="$runtime" WAYLAND_DISPLAY="$display" \
   /usr/bin/gst-launch-1.0 -q fdsrc fd=0 ! rawvideoparse format=nv12 \
   width="$width" height="$height" framerate="$fps" ! "${sink[@]}"
)
