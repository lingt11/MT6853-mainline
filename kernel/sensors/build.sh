#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -eu
k=$(realpath "${1:?Pass the configured Cannon kernel source directory}")
here=$(dirname "$(realpath "$0")")
grep -qx '# CONFIG_IIO is not set' "$k/.config"
grep -qx 'CONFIG_SPI_MT65XX=y' "$k/.config"
mkdir -p "$here/build"
cp "$here"/{Makefile,hardware.dts,cannon-bmi220.c,cannon-i2c1.c,cannon-hw-bus.c} "$here/build/"
cp "$here/../cannon-clocks.h" "$here/build/"
cd "$here/build"
src=$k/drivers/iio
cp "$src"/imu/bmi270/{bmi270_core.c,bmi270.h} .
cp "$here/bmi220-fifo.inc" .
cp "$here/bmi220-steps.inc" .
cp "$here"/{bmi220-motion.inc,bmi220-detect.inc} .
patch -s -p0 < "$here/bmi220.patch"
cp "$src"/{iio_core*.h,industrialio-{core,event,buffer,trigger}.c,inkern.c,buffer/{industrialio-triggered-buffer,kfifo_buf}.c,magnetometer/ak8975.c,light/stk3310.c} .
patch -s -p0 < "$here/ak09918.patch"
cp "$here/stk-events.inc" .
patch -s -p0 < "$here/stk3335.patch"
make -s -j6 -C "$k" M="$PWD" ARCH=arm64 LLVM=1 modules
mapfile -t modules < <(sed "s/\\.o$/.ko/" modules.order)
sha256sum "${modules[@]}" > SHA256SUMS
