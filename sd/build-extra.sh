#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
k=$(realpath "${KDIR:?supply the matching compiled kernel tree}")
out=${1:?supply the output directory}
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
mkdir -p "$out"
build() {
 m=$1; shift
 make -s -C "$k" ARCH=arm64 LLVM=1 M="$m" "$@"
}
build "$here/../charge"
build "$here" KBUILD_EXTRA_SYMBOLS="$(realpath "$here/../charge/Module.symvers")"
cp "$here"/../charge/cannon_charge.ko "$here"/cannon-sd.ko "$here"/cannon-sd.service "$out/"
if grep -qx '# CONFIG_MMC is not set' "$k/.config"; then
 d=$(mktemp -d)
 trap 'rm -rf -- "$d"' EXIT
 mkdir -p "$d/core" "$d/host"
 cp "$k"/drivers/mmc/core/*.[ch] "$k"/drivers/mmc/core/Makefile "$d/core/"
 cp "$k"/drivers/mmc/host/mtk-sd.c "$k"/drivers/mmc/host/cqhci*.[ch] "$k"/drivers/mmc/host/mmc_hsq.[ch] "$d/host/"
 patch -d "$d" -p3 -F0 < "$here/prescan.patch"
 echo 'obj-m += cqhci.o mmc_hsq.o mtk-sd.o
cqhci-y := cqhci-core.o' >"$d/host/Makefile"
 echo 'subdir-ccflags-y += -DCONFIG_MMC_MODULE=1 -DCONFIG_MMC_BLOCK_MODULE=1 -DCONFIG_MMC_BLOCK_MINORS=8
obj-m += core/ host/' >"$d/Makefile"
 build "$d" CONFIG_MMC=m CONFIG_MMC_BLOCK=m
 cp "$d"/core/*.ko "$d"/host/*.ko "$out/"
fi
