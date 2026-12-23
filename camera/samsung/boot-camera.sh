# SPDX-License-Identifier: GPL-2.0-only
# Sourced once by initramfs before switch_root. No userspace capture daemon.
cannon_camera_module_file() {
 [ -f "$1" ] && [ -r "$1" ] && [ -s "$1" ] && return 0
 say "Cannon camera module missing or unusable: $1"
 return 1
}

cannon_camera_load() {
 local part module

 [ -d /sys/module/cannon_battery ] || return 1
 # Check the entire on-disk kit before loading anything. This is not an ABI check.
 set --
 if [ ! -d /sys/module/regmap_i2c ]; then
  set -- /modules/lib/modules/*/kernel/drivers/base/regmap/regmap-i2c.ko
  if [ "$#" -ne 1 ]; then
   say "Cannon camera regmap-i2c path is ambiguous"
   return 1
  fi
  cannon_camera_module_file "$1" || return 1
 fi
 for part in common memops vmalloc v4l2; do
  [ -d "/sys/module/videobuf2_$part" ] ||
   cannon_camera_module_file "/camera/videobuf2-$part.ko" || return 1
 done
 for module in cannon-camera-i2c cannon-cam-power cannon-dual-overlay \
               cannon-cam-cycle mt6853-camsv-reset cannon-map-test cannon-dual-id; do
  cannon_camera_module_file "/camera/$module.ko" || return 1
 done
 [ "$#" -eq 0 ] || insmod "$1" || return 1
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
