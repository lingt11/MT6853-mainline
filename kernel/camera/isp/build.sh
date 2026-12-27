#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
kernel=$(realpath "${1:?pass the built Cannon kernel tree}")
out=${2:?pass a new output directory}
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
if grep -Eq '^CONFIG_MTK_CMDQ(_MBOX)?=[ym]' "$kernel/.config"; then
    echo "Disable in-tree CMDQ and CMDQ_MBOX before building Cannon modules" >&2
    exit 1
fi
mkdir "$out"
out=$(realpath "$out")
mkdir "$out/drivers" "$out/drivers/mailbox"
cp "$kernel/drivers/mailbox/mtk-cmdq-mailbox.c" "$out/drivers/mailbox/"
patch -s -F0 -d "$out" -p1 < "$here/gce.patch"
mv "$out/drivers/mailbox/mtk-cmdq-mailbox.c" "$out/cannon_gce.c"
cp "$kernel/drivers/soc/mediatek/mtk-cmdq-helper.c" "$out/cannon_cmdq.c"
cp "$here"/dip-*.h "$here/cannon_dip.c" "$here/Makefile" "$out/"
exec make -C "$kernel" M="$out" ARCH=arm64 LLVM=1 CANNON_EXTERNAL_CMDQ=y modules
