#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -eu
src=$(dirname "$(realpath "$0")")
tmp=$(mktemp -d)
trap 'rm -f "$tmp"/*; rmdir "$tmp"' EXIT
xml=${SYSROOT:-}/usr/share/wayland-protocols/stable
for spec in xdg-shell/xdg-shell linux-dmabuf/linux-dmabuf-v1; do
 base=$tmp/${spec##*/}
 wayland-scanner client-header "$xml/$spec.xml" "$base.h"
 wayland-scanner private-code "$xml/$spec.xml" "$base.c"
done
cc=(cc)
libs=(-lwayland-client)
if [[ -n ${SYSROOT:-} ]]; then
 lib=$SYSROOT/usr/lib
 cc=(clang --target=aarch64-linux-gnu --sysroot="$SYSROOT" -fuse-ld=lld -nostdlib -pie "$lib/Scrt1.o" "$lib/crti.o")
 libs=("$lib/libwayland-client.so" "$lib/libc.so.6" "$lib/ld-linux-aarch64.so.1" "$lib/crtn.o")
fi
"${cc[@]}" -O2 -Wall -Werror -fPIE -I"$tmp" "$src/display.c" "$tmp"/*.c "${libs[@]}" -o cannon-display
