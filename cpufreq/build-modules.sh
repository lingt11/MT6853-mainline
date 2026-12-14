#!/bin/bash
set -euo pipefail
kernel=$(realpath "${1:?pass the matching built kernel directory}")
cd "$(dirname "$0")"
make -C "$kernel" ARCH=arm64 LLVM=1 M="$PWD" modules
