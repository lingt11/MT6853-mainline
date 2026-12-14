#!/bin/bash
set -eu
k=$(realpath "$1")
cd "$(dirname "$0")"
"$k/scripts/dtc/dtc" -@ -I dts -O dtb -o wifi.dtbo wifi.dtso
xxd -i wifi.dtbo | sed '1s/\[\] =/[] __aligned(8) =/' > wifi.inc
make -s -C "$k" M="$PWD" ARCH=arm64 LLVM=1 modules
