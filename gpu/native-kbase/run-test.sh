#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd)
dist=$(realpath -- "${1:?用法: run-test.sh ICD目录 测试程序目录 Vulkan加载器路径 [smoke|triangle]}")
clients=$(realpath -- "${2:?缺少测试程序目录}")
loader=${3:?缺少系统的 libvulkan.so.1 路径}
test=${4:-triangle}
case "$test" in smoke|triangle) ;; *) echo "用 smoke 或 triangle" >&2; exit 2;; esac
manifest=cannon-kbase_icd.json
icd=libvulkan_cannon_kbase.so
# Verify the staged files against what build-panvk.sh produced first.
# Trust the supplied local source/build tree and system loader.
(
    cd -- "$dist"
    sha256sum --strict -c SHA256SUMS
)
sum() { sha256sum "$1" | cut -d' ' -f1; }
exec python3 "$here/run-pinned.py" "$clients/cannon-vulkan-$test" \
    "$dist/$manifest" "$(sum "$dist/$manifest")" "$dist/$icd" "$(sum "$dist/$icd")" \
    "$loader" "$(sum "$loader")"
