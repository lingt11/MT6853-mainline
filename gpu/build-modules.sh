#!/bin/bash
set -euo pipefail
kernel=$(realpath "${1:?pass the matching built kernel directory}")
cd "$(dirname "$0")"
"$kernel/scripts/dtc/dtc" -I dts -O dtb -o gpu.dtbo gpu.dtso
xxd -i gpu.dtbo | sed '1s/^/static const __aligned(8) /' >gpu.inc
make -C "$kernel" ARCH=arm64 LLVM=1 M="$PWD" modules
