#!/bin/bash
set -euo pipefail
kernel=$(realpath "${1:?pass the matching built kernel directory}")
cd "$(dirname "$0")"
xxd -i -n focaltech_fw focaltech_ts_fw_xinli.bin > focaltech_fw.inc
make -C "$kernel" ARCH=arm64 LLVM=1 M="$PWD" modules
