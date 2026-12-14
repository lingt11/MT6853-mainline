#!/bin/bash
# Build against the exact configured kernel tree used for Cannon #29.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
k=$(realpath "${1:?kernel build tree}")
sym=$(realpath "${2:?cannon_battery Module.symvers}")
dest=${3:?module output directory}
test -s "$k/Module.symvers"
grep -qw cannon_pmic_read16 "$sym"
grep -qw cannon_pmic_write16 "$sym"
mkdir -p "$dest"
for sub in soc backlight rtc gauge; do
    args=()
    if [[ $sub == rtc ]]; then args+=("KBUILD_EXTRA_SYMBOLS=$sym"); fi
    make -C "$k" ARCH=arm64 LLVM=1 M="$root/$sub" "${args[@]}" modules
done
for m in soc/cannon_soc soc/cannon_gpu_temp rtc/cannon_rtc backlight/cannon_bl gauge/cannon_gauge; do
    install -m644 "$root/$m.ko" "$dest/"
done
