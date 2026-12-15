#!/bin/bash
# Build Cannon out-of-tree audio modules against a configured kernel tree.
set -euo pipefail
root=$(cd "$(dirname "$0")" && pwd)
k=$(realpath "${1:?kernel build tree}")
dest=${2:?module output directory}
sym=${3:-}
mkdir -p "$dest"
for sub in mfd machine pinmux amp; do
    extra=()
    if [[ $sub == machine ]]; then
        extra+=("KBUILD_EXTRA_SYMBOLS=$k/sound/soc/Module.symvers")
    fi
    make -C "$k" ARCH=arm64 LLVM=1 M="$root/$sub" "${extra[@]}" modules
done
for m in mfd/cannon_mt6359_mfd machine/cannon_snd pinmux/cannon_audio_pinmux amp/cannon_audio_amp; do
    install -m644 "$root/$m.ko" "$dest/"
done