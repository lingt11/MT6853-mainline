# SPDX-License-Identifier: GPL-2.0-only
# Sourced once by initramfs before switch_root. No userspace capture daemon.
cannon_camera_load() {
 [ -d /sys/module/cannon_battery ] || return 1
 [ -d /sys/module/regmap_i2c ] ||
  insmod /modules/lib/modules/*/kernel/drivers/base/regmap/regmap-i2c.ko || return 1
 for part in common memops vmalloc v4l2; do
  [ -d "/sys/module/videobuf2_$part" ] ||
   insmod "/camera/videobuf2-$part.ko" || return 1
 done
 insmod /camera/cannon-camera-i2c.ko || return 1
 insmod /camera/cannon-cam-power.ko || return 1
 insmod /camera/cannon-dual-overlay.ko || return 1
 [ -L /sys/bus/i2c/devices/*-0035/driver ] || return 1
 insmod /camera/cannon-cam-cycle.ko scoped=1 || return 1
 insmod /camera/mt6853-camsv-reset.ko || return 1
 insmod /camera/cannon-map-test.ko scoped=1 large=1 prepare=1 || return 1
 insmod /camera/cannon-dual-id.ko video=1 scene=1 standard=1 || return 1
 grep -q '^Cannon GM1ST live' /sys/class/video4linux/video*/name &&
  grep -q '^Cannon 3L6 live' /sys/class/video4linux/video*/name
}
cannon_camera_load || say "Cannon camera unavailable, continuing boot"
