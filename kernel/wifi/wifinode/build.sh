#!/bin/bash
set -euo pipefail
k=$(realpath "$1")
cd "$(dirname "$0")"
"$k/scripts/dtc/dtc" -@ -I dts -O dtb -o wifi.dtbo wifi.dtso
inc=$(mktemp ./wifi.inc.XXXXXX)
trap 'rm -f -- "$inc"' EXIT
trap 'exit 1' HUP INT TERM
xxd -i wifi.dtbo | sed '1s/\[\] =/[] __aligned(8) =/' > "$inc"
chmod 0644 -- "$inc"
# Replace the destination entry itself, never a symlink target or directory contents.
mv -fT -- "$inc" wifi.inc
make -s -C "$k" M="$PWD" ARCH=arm64 LLVM=1 modules
