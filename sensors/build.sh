#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -eu
k=$(realpath "${1:?Pass the configured Cannon kernel source directory}")
here=$(dirname "$(realpath "$0")")
grep -qx '# CONFIG_IIO is not set' "$k/.config"
grep -qx '# CONFIG_I2C_GPIO is not set' "$k/.config"
mkdir -p "$here/build"
cp "$here"/{Makefile,cannon-imu.c,cannon-sensor-bus.c,probe.dts,cannon-sensors.conf,cannon-hardware.conf} "$here/build/"
cd "$here/build"
cp "$here"/{hardware.dts,cannon-bmi220.c,cannon-i2c1.c} .
sed "s/probe-blob/hardware-blob/" cannon-sensor-bus.c >cannon-hw-bus.c
src=$k/drivers/iio
cp "$src"/imu/bmi270/{bmi270_core.c,bmi270.h} .
cp "$k"/drivers/i2c/{algos/i2c-algo-bit,busses/i2c-gpio}.c .
cp "$src"/{iio_core*.h,industrialio-{core,event,buffer,trigger}.c,inkern.c,buffer/{industrialio-triggered-buffer,kfifo_buf}.c,magnetometer/ak8975.c,light/stk3310.c} .
make -s -j6 -C "$k" M="$PWD" ARCH=arm64 LLVM=1 modules
mapfile -t modules < <(sed "s/\\.o$/.ko/" modules.order)
sha256sum "${modules[@]}" cannon-sensors.conf cannon-hardware.conf > SHA256SUMS
