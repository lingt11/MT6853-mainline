#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build-only: does not install files, talk to a device, or open /dev/mali0.
set -euo pipefail

here=$(cd -- "$(dirname -- "$0")" && pwd)
workarg=${1:?用法: build-panvk.sh 独立输出目录 [已下载的源码归档]}
mkdir -p -- "$workarg"
work=$(realpath -- "$workarg")
case "$work" in /|"$here") echo "需要独立输出目录" >&2; exit 2;; esac

version=f43437501d8cd8c0733327adaf87d818d86ce64b
digest=3b3d2fe26f9c66828904a17bc9ee3a19d332405aa106f426f7398a21c64521c6
archive=${2:-"$work/mali-panvk-$version.tar.gz"}
src="$work/source"
host="$work/host-tools"
target="$work/arm64"
out="$work/dist"

if test -z "${CROSS_FILE:-}"; then
    test "$(uname -m)" = aarch64 || { echo "在 ARM64 glibc 本机编译，或提供 CROSS_FILE" >&2; exit 2; }
    getconf GNU_LIBC_VERSION >/dev/null
fi

if test ! -f "$archive"; then
    test "$#" -eq 1 || { echo "源码归档不存在：$archive" >&2; exit 2; }
    tmp=$(mktemp "$work/.download.XXXXXX")
    trap 'rm -f -- "$tmp"' EXIT
    curl --fail --location --proto '=https' --proto-redir '=https' \
        "https://codeload.github.com/JimVulkan/mali-panvk/tar.gz/$version" -o "$tmp"
    printf '%s  %s\n' "$digest" "$tmp" | sha256sum -c -
    mv -- "$tmp" "$archive"
    trap - EXIT
fi
printf '%s  %s\n' "$digest" "$archive" | sha256sum -c -

patches=("$here/jim-f434-cannon-uk1131.patch"
         "$here/jim-f434-cannon-native-memory-only.patch"
         "$here/jim-f434-cannon-only-instance.patch"
         "$here/jim-f434-jm-position-bool.patch")
stamp=$(sha256sum "${patches[@]}" | cut -d' ' -f1)
if test ! -d "$src"; then
    tmp=$(mktemp -d "$work/.source.XXXXXX")
    trap 'rm -rf -- "$tmp"' EXIT
    tar -xzf "$archive" --strip-components=1 --no-same-owner -C "$tmp"
    for patch in "${patches[@]}"; do
        git -C "$tmp" apply --check "$patch"
        git -C "$tmp" apply "$patch"
    done
    printf '%s\n' "$stamp" >"$tmp/.cannon-source"
    mv -T -- "$tmp" "$src"
    trap - EXIT
else
    test "$(cat "$src/.cannon-source")" = "$stamp" || { echo "补丁已变更，请用新的输出目录。" >&2; exit 2; }
    for patch in "${patches[@]}"; do git -C "$src" apply --reverse --check "$patch"; done
fi

common=(--wrap-mode=nodownload -Dbuildtype=release
        -Dvulkan-drivers=panfrost -Dgallium-drivers= -Dplatforms=
        -Dgles1=disabled -Dgles2=disabled -Degl=disabled -Dglx=disabled -Dgbm=disabled
        -Dtools= -Dvideo-codecs= -Dzstd=disabled -Dlmsensors=disabled -Dlibunwind=disabled
        -Dxmlconfig=disabled -Dvalgrind=disabled -Dperfetto=false)
host_flags=()
target_flags=()
test -z "${HOST_NATIVE_FILE:-}" || host_flags+=(--native-file "$HOST_NATIVE_FILE")
test -z "${CROSS_FILE:-}" || target_flags+=(--cross-file "$CROSS_FILE")
if test ! -f "$host/build.ninja"; then
    meson setup "$host" "$src" "${host_flags[@]}" "${common[@]}" -Dllvm=enabled \
        -Dmesa-clc=enabled -Dprecomp-compiler=enabled -Dmesa-clc-bundle-headers=enabled
fi
ninja -C "$host" -j "${JOBS:-4}" src/compiler/clc/mesa_clc \
    src/compiler/spirv/vtn_bindgen2 src/panfrost/clc/panfrost_compile
export PATH="$host/src/compiler/clc:$host/src/compiler/spirv:$host/src/panfrost/clc:$PATH"
if test ! -f "$target/build.ninja"; then
    # Local guards apply to target code only; the host tools never access the GPU.
    meson setup "$target" "$src" "${target_flags[@]}" "${common[@]}" -Dllvm=disabled \
        -Dc_args=-DPANVK_CANNON_UK1131 -Dcpp_args=-DPANVK_CANNON_UK1131 \
        -Dmesa-clc=system -Dprecomp-compiler=system
fi
ninja -C "$target" -j "${JOBS:-4}" src/panfrost/vulkan/libvulkan_panfrost.so
lib="$target/src/panfrost/vulkan/libvulkan_panfrost.so"
LC_ALL=C readelf -h "$lib" | grep -E 'Machine:.*AArch64' >/dev/null
# The private ICD must not depend on Android's Bionic/graphics services.
if LC_ALL=C readelf -d "$lib" | grep -E 'NEEDED.*(liblog\.so|libandroid\.so|libc\.so\]|libGLES_mali|libhardware\.so)' >/dev/null; then
    echo "错误：ICD 引入了 Android 运行时依赖。" >&2; exit 2
fi
mkdir -p -- "$out"
install -m 0644 "$lib" "$out/libvulkan_cannon_kbase.so"
python3 - "$out" <<'PY'
import json, pathlib, sys
d = pathlib.Path(sys.argv[1])
p = d / "cannon-kbase_icd.json"
p.write_text(json.dumps({
 "file_format_version":"1.0.0",
 "ICD":{"library_path":"./libvulkan_cannon_kbase.so","api_version":"1.0.0"},
}, indent=2) + "\n", encoding="utf-8")
PY
(
    cd -- "$out"
    sha256sum libvulkan_cannon_kbase.so cannon-kbase_icd.json >SHA256SUMS
)
printf 'ICD 与清单：%s\n' "$out"
