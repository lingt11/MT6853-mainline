#!/bin/bash
# Build Cannon out-of-tree audio modules against a configured kernel tree.
# Optional third arg: external Module.symvers from the exact same kernel build.
set -euo pipefail
root=$(cd "$(dirname "$0")" && pwd)
k=$(realpath "${1:?kernel build tree}")
dest=${2:?module output directory}
sym=${3:-}
extra=()
if [[ -n $sym ]]; then
    sym=$(realpath -e -- "$sym")
    if [[ ! -f $sym || ! -r $sym || ! -s $sym || $sym =~ [[:space:]] ]]; then
        echo 'Invalid external Module.symvers path' >&2
        exit 2
    fi
    if [[ ! -s $k/Module.symvers ]]; then
        echo 'Kernel build Module.symvers is required' >&2
        exit 2
    fi
    # Refuse shadowing of any in-tree provider, even at an identical CRC.
    # A matching CRC alone cannot establish build provenance or symbol ownership.
    awk -F '\t' '
        function reject(why) {
            print FILENAME ":" FNR ": " why > "/dev/stderr"
            bad = 1
        }
        NF != 5 || $1 !~ /^0x[0-9a-fA-F]+$/ || length($1) != 10 ||
        $2 !~ /^[A-Za-z0-9_]+$/ || $3 == "" ||
        ($4 != "EXPORT_SYMBOL" && $4 != "EXPORT_SYMBOL_GPL") {
            reject("invalid Module.symvers record")
            next
        }
        NR == FNR { kernel[$2] = 1; next }
        ($2 in kernel) || seen[$2]++ { reject("duplicate symbol provider for " $2) }
        END { exit bad ? 2 : 0 }
    ' "$k/Module.symvers" "$sym"
    extra+=("KBUILD_EXTRA_SYMBOLS=$sym")
fi
mkdir -p "$dest"
for sub in mfd machine pinmux amp; do
    make -C "$k" ARCH=arm64 LLVM=1 M="$root/$sub" "${extra[@]}" modules
done
for m in mfd/cannon_mt6359_mfd machine/cannon_snd pinmux/cannon_audio_pinmux amp/cannon_audio_amp; do
    install -m644 "$root/$m.ko" "$dest/"
done
