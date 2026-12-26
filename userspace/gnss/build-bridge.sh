#!/bin/sh
set -eu
lab=${1:?path to private Android runtime}
clang --target=aarch64-linux-android30 -fuse-ld=lld -nostdlib -fPIE -pie \
    -Wl,-E -o "$lab/bridge" bridge.c -L"$lab" -lmnl -lc
