#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# For existing Cannon builds with RC_CORE disabled, not for in-tree RC builds.
set -eu
k=$(realpath "${KDIR:?set KDIR to the matching built kernel tree}")
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
grep -qx '# CONFIG_RC_CORE is not set' "$k/.config"
dir=$(mktemp -d)
trap 'rm -rf -- "$dir"' EXIT
src=$k/drivers/media/rc
for f in rc-main.c rc-ir-raw.c lirc_dev.c rc-core-priv.h gpio-ir-tx.c; do
 cp "$src/$f" "$dir/"
done
cat >"$dir/Makefile" <<'KBUILD'
ccflags-y += -DCONFIG_RC_CORE_MODULE=1 -DCONFIG_LIRC=1
obj-m += rc-core.o gpio-ir-tx.o
rc-core-y := rc-main.o rc-ir-raw.o lirc_dev.o
KBUILD
for proto in nec jvc rc5 rc6 sanyo sharp sony; do
 cp "$src/ir-$proto-decoder.c" "$dir/"
 upper=$(printf %s "$proto" | tr '[:lower:]' '[:upper:]')
 echo "ccflags-y += -DCONFIG_IR_${upper}_DECODER_MODULE=1" >>"$dir/Makefile"
 echo "obj-m += ir-$proto-decoder.o" >>"$dir/Makefile"
done
for m in "$dir" "$here"; do
 make -s -C "$k" ARCH=arm64 LLVM=1 M="$m" modules
done
out=${1:?supply an output directory}
mkdir -p "$out"
cp "$dir"/*.ko "$here/cannon-ir.ko" "$here/cannon-ir.conf" "$out/"
