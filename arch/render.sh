#!/bin/sh
# Render the version-specific Arch boot patch and loader scripts.
# Usage: ./render.sh [version]   (version must be digits; defaults to ./version)
set -eu
cd "$(dirname "$0")"
case "$#" in
    0) ver=$(cat version);;
    1) ver=$1;;
    *) echo "usage: $0 [version]" >&2; exit 2;;
esac
case "$ver" in ''|*[!0-9]*) echo "invalid Arch version: $ver" >&2; exit 2;; esac
# Prepare all files before replacing any of the tracked outputs.
stage=$(mktemp -d .render.XXXXXX)
trap 'rm -rf "$stage"' EXIT
trap 'exit 1' HUP INT TERM
for f in modules.patch load-gauge load-rng; do
    [ -f "$f.in" ] || { echo "missing $f.in" >&2; exit 1; }
    sed "s/@VERSION@/$ver/g" "$f.in" > "$stage/$f"
done
chmod 755 "$stage/load-gauge" "$stage/load-rng"
if [ "$#" -eq 1 ]; then
    printf '%s\n' "$ver" > "$stage/version"
fi
for f in modules.patch load-gauge load-rng; do
    mv "$stage/$f" "$f"
done
if [ "$#" -eq 1 ]; then
    mv "$stage/version" version
fi
echo "Arch boot files rendered for cannon-$ver"
