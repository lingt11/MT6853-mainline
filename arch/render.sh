#!/bin/sh
# Render the version-specific Arch boot patch and loader scripts.
# Usage: ./render.sh [version]   (version must be digits; defaults to ./version)
set -eu
cd "$(dirname "$0")"
if [ "$#" -gt 0 ]; then
    printf '%s\n' "$1" > version
fi
ver=$(cat version)
case "$ver" in ''|*[!0-9]*) echo "invalid Arch version: $ver" >&2; exit 2;; esac
both_file() {
    [ -f "$1.in" ] || { echo "missing $1.in" >&2; exit 1; }
    sed "s/@VERSION@/$ver/g" "$1.in" > "$1.tmp"
    mv "$1.tmp" "$1"
}
both_file modules.patch
both_file load-gauge
both_file load-rng
chmod 755 load-gauge load-rng
echo "Arch boot files rendered for cannon-$ver"
