#!/bin/sh
# SPDX-License-Identifier: MIT
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
out=${1:?用法: build-smoke.sh 独立输出目录}
mkdir -p -- "$out"
for test in smoke triangle; do
    # shellcheck disable=SC2046
    "${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror \
        $(pkg-config --cflags vulkan) "$here/cannon_vulkan_$test.c" \
        -o "$out/cannon-vulkan-$test" $(pkg-config --libs vulkan)
done
