#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Run after build-panvk.sh in the same environment. Keep the Kbase ICD separate.
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd)
work=$(realpath -- "${1:?pass the existing build-panvk.sh work directory}")
src="$work/source"
host="$work/host-tools"
target="$work/wayland-arm64"
out="$work/dist-drm"
export PATH="$host/src/compiler/clc:$host/src/compiler/spirv:$host/src/panfrost/clc:$PATH"
args=()
if [[ -n ${CROSS_FILE:-} ]]; then
    args+=(--cross-file "$CROSS_FILE")
else
    test "$(uname -m)" = aarch64
fi
test -s "$src/.cannon-source"
if [[ ! -f "$target/build.ninja" ]]; then
    meson setup "$target" "$src" "${args[@]}" --wrap-mode=nodownload -Dbuildtype=release \
        -Dvulkan-drivers=panfrost -Dgallium-drivers= -Dplatforms=wayland \
        -Dgles1=disabled -Dgles2=disabled -Degl=disabled -Dglx=disabled -Dgbm=disabled \
        -Dtools= -Dvideo-codecs= -Dzstd=disabled -Dlmsensors=disabled -Dlibunwind=disabled \
        -Dxmlconfig=disabled -Dvalgrind=disabled -Dperfetto=false -Dllvm=disabled \
        -Dc_args=-DPANVK_CANNON_UK1131 -Dcpp_args=-DPANVK_CANNON_UK1131 \
        -Dmesa-clc=system -Dprecomp-compiler=system
fi
ninja -C "$target" -j "${JOBS:-4}" src/panfrost/vulkan/libvulkan_panfrost.so
python3 "$here/build-drm-wsi.py" "$target" "$src" "$out"
LC_ALL=C readelf -h "$out/libvulkan_cannon_drm.so" | grep -E 'Machine:.*AArch64'
install -m 755 "$here/cannon-vk" "$out/"
(cd "$out" && sha256sum cannon-vk cannon-drm.json libvulkan_cannon_drm.so >SHA256SUMS)
