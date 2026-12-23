#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run next to the matched, stripped kernel modules on Cannon.
set -eu
cd "$(dirname "$0")"
modules="cannon_dual_id cannon_map_test mt6853_camsv_reset cannon_cam_cycle cannon_cam_power cannon_camera_i2c cannon_dual_overlay"
state=/run/cannon-camera-modules
unload() {
    [ -d "$state" ] || return 0
    for name in $modules; do
        if [ -d "/sys/module/$name" ]; then
            rmmod "$name" || return 1
        fi
    done
    for name in videobuf2_v4l2 videobuf2_vmalloc videobuf2_memops videobuf2_common regmap_i2c; do
        [ -f "$state/$name" ] || continue
        if [ -d "/sys/module/$name" ]; then
            rmmod "$name" || return 1
        fi
        unlink "$state/$name" || return
    done
    rmdir "$state"
}
rollback() {
    rc=$?
    trap - EXIT
    unload || printf '%s\n' "Cannon camera rollback incomplete" >&2
    exit "$rc"
}
standard=0
case "${1:-}" in
    stop) unload; exit ;;
    bars) scene=0 ;;
    standard) scene=1; standard=1 ;;
    standard-bars) scene=0; standard=1 ;;
    live) scene=1 ;;
    *) echo "usage: $0 standard|standard-bars|bars|live|stop [frames] [front|main]" >&2; exit 2 ;;
esac
frames=${2:-0}
case "$frames" in *[!0-9]*) exit 2;; esac
# module_param(uint) uses base autodetection; pass canonical decimal.
frames=${frames#"${frames%%[!0]*}"}
frames=${frames:-0}
[ "${#frames}" -le 5 ] && [ "$frames" -le 18000 ] || exit 2
case "${3:-front}" in
    main) rear=1; [ "$frames" != 0 ] || exit 2 ;;
    front) rear=0 ;;
    *) exit 2 ;;
esac
if [ "$standard" = 1 ]; then frames=0; rear=0; fi
for name in $modules cannon_cam_probe cannon_cam_overlay; do
    [ ! -d "/sys/module/$name" ] || { echo "$name already loaded" >&2; exit 1; }
done
# Check coverage before validating digests or loading any module.
LC_ALL=C awk '
    BEGIN {
        split("videobuf2-common.ko videobuf2-memops.ko videobuf2-vmalloc.ko videobuf2-v4l2.ko cannon-camera-i2c.ko cannon-cam-power.ko cannon-dual-overlay.ko cannon-cam-cycle.ko mt6853-camsv-reset.ko cannon-map-test.ko cannon-dual-id.ko", names)
        for (i in names)
            required[names[i]] = 1
    }
    substr($0, 65, 2) ~ /^ [ *]$/ &&
        length($1) == 64 && $1 !~ /[^0-9a-fA-F]/ {
        seen[substr($0, 67)]++
    }
    END {
        for (name in required)
            if (seen[name] != 1) {
                print "SHA256SUMS: expected one entry for " name
                invalid = 1
            }
        exit invalid
    }
' SHA256SUMS >&2
sha256sum -c SHA256SUMS
mkdir -m 700 "$state"
trap rollback EXIT
if [ ! -d /sys/module/regmap_i2c ]; then
    modprobe regmap-i2c
    touch "$state/regmap_i2c"
fi
for k in common memops vmalloc v4l2; do
    if [ ! -d "/sys/module/videobuf2_$k" ]; then
        insmod "videobuf2-$k.ko"
        touch "$state/videobuf2_$k"
    fi
done
insmod cannon-camera-i2c.ko
insmod cannon-cam-power.ko
insmod cannon-dual-overlay.ko
sleep 1
test -L /sys/bus/i2c/devices/*-0035/driver
insmod cannon-cam-cycle.ko scoped=1
insmod mt6853-camsv-reset.ko
insmod cannon-map-test.ko scoped=1 large=1 prepare=1
insmod cannon-dual-id.ko video=1 scene="$scene" hd_frames="$frames" hd_main="$rear" standard="$standard"
[ "$standard" = 0 ] && [ "$frames" -gt 0 ] && [ "$rear" = 0 ] || grep -H "^Cannon GM1ST " /sys/class/video4linux/video*/name
[ "$rear" = 1 ] || grep -H "^Cannon 3L6 " /sys/class/video4linux/video*/name
trap - EXIT
