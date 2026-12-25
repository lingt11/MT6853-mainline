#!/bin/sh
# Build out of tree in a fresh writable copy of the original FM directory.
set -eu
: "${KERNEL_OUT:?}" "${WMT:?}" "${FM_SOURCE:?}" "${BUILD_DIR:?}"
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
test ! -e "$BUILD_DIR"
mkdir -p "$BUILD_DIR"
cp -R "$FM_SOURCE/." "$BUILD_DIR/"
patch -s -d "$BUILD_DIR" -p1 < "$here/linux.patch"
cp "$here/cannon-radio.c" "$BUILD_DIR/"
exec make -C "$KERNEL_OUT" M="$(realpath "$BUILD_DIR")" ARCH=arm64 LLVM=1 \
 WMT="$WMT" CONFIG_MTK_FMRADIO=m KBUILD_EXTRA_SYMBOLS="$WMT/Module.symvers" modules
