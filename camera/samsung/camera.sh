#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run next to the matched, stripped kernel modules on Cannon.
set -eu
cd "$(dirname "$0")"
modules="cannon_dual_id cannon_map_test mt6853_camsv_reset cannon_cam_cycle cannon_cam_power cannon_camera_i2c cannon_dual_overlay"
unload() {
    for name in $modules; do
        if [ -d "/sys/module/$name" ]; then
            rmmod "$name" || return 1
        fi
    done
}
case "${1:-}" in
    stop) unload; exit ;;
    bars) scene=0 ;;
    live) scene=1 ;;
    *) echo "usage: $0 bars|live|stop" >&2; exit 2 ;;
esac
frames=${2:-0}
case "$frames" in *[!0-9]*) exit 2;; esac
[ "$frames" -le 18000 ] || exit 2
for name in $modules cannon_cam_probe cannon_cam_overlay; do
    [ ! -d "/sys/module/$name" ] || { echo "$name already loaded" >&2; exit 1; }
done
sha256sum -c SHA256SUMS
modprobe regmap-i2c
trap unload EXIT
insmod cannon-camera-i2c.ko
insmod cannon-cam-power.ko
insmod cannon-dual-overlay.ko
sleep 1
test -L /sys/bus/i2c/devices/*-0035/driver
insmod cannon-cam-cycle.ko scoped=1
insmod mt6853-camsv-reset.ko
insmod cannon-map-test.ko scoped=1 large=1 prepare=1
insmod cannon-dual-id.ko video=1 scene="$scene" hd_frames="$frames"
[ "$frames" -gt 0 ] || grep -H "^Cannon GM1ST " /sys/class/video4linux/video*/name
grep -H "^Cannon 3L6 " /sys/class/video4linux/video*/name
trap - EXIT
