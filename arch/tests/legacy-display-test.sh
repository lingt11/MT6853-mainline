#!/bin/bash
set -euo pipefail
arch_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/cannon13" "$work/sys"
touch "$work/cannon13/"{cannon_display,cannon_cpufreq,cannon_soc}.ko
sed -n '/^for m in cannon_display/,/^done$/p' "$arch_dir/cannon-boot" |
    sed -e 's@/sys/@$work/sys/@g' -e 's@"/cannon13/@"$work/cannon13/@g' > "$work/loop"
[[ -s "$work/loop" ]]
LOG="$work/output"
insmod() { echo "${1##*/}" >> "$work/calls"; }
# Native DRM has no simple-framebuffer driver.
. "$work/loop"
printf '%s\n' cannon_cpufreq.ko cannon_soc.ko > "$work/expected"
diff -u "$work/expected" "$work/calls"
# Older kernels with the driver retain their original path and ordering.
mkdir -p "$work/sys/bus/platform/drivers/simple-framebuffer"
: > "$work/calls"
. "$work/loop"
printf '%s\n' cannon_display.ko cannon_cpufreq.ko cannon_soc.ko > "$work/expected"
diff -u "$work/expected" "$work/calls"
echo 'legacy display gating tests passed'
