#!/bin/sh
# Run this from a writable copy of the source folder, not the Linux source tree.
# KERNEL_SRC KERNEL_OUT VENDOR_SRC WMT_SYMVERS LLVM_BIN must be absolute paths.
set -eu
: "${KERNEL_SRC:?}" "${KERNEL_OUT:?}" "${VENDOR_SRC:?}" "${WMT_SYMVERS:?}" "${LLVM_BIN:?}"
case "${CONFIG_GNSS_MODE:-external}" in
  external)
    grep -qx '# CONFIG_GNSS is not set' "$KERNEL_OUT/.config"
    ;;
  *) echo "This recipe requires GNSS to be disabled in the target kernel." >&2; exit 1 ;;
esac
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
cp "$KERNEL_SRC/drivers/gnss/core.c" "$here/gnss_core_vendorbuild.c"
PATH="$LLVM_BIN:$PATH"
export PATH
exec make -C "$KERNEL_SRC" O="$KERNEL_OUT" M="$here" ARCH=arm64 LLVM=1 \
    VENDOR_SRC="$VENDOR_SRC" KBUILD_EXTRA_SYMBOLS="$WMT_SYMVERS" modules
