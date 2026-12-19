#!/bin/sh
set -eu
arch_dir=$(CDPATH= cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp -R "$arch_dir" "$work/arch"
cd "$work/arch"
snapshot() {
    sha256sum version modules.patch load-gauge load-rng
}
before=$(snapshot)
./render.sh
[ "$(snapshot)" = "$before" ]
if ./render.sh invalid; then exit 1; fi
if ./render.sh 147 extra; then exit 1; fi
[ "$(snapshot)" = "$before" ]
mv load-rng.in load-rng.in.saved
if ./render.sh 999999; then exit 1; fi
[ "$(snapshot)" = "$before" ]
mv load-rng.in.saved load-rng.in
./render.sh 999999
[ "$(cat version)" = 999999 ]
grep -q '/cannon-999999' modules.patch
grep -q '/cannon-999999' load-gauge
grep -q '/cannon-999999' load-rng
[ -x load-gauge ] && [ -x load-rng ]
[ -z "$(find . -maxdepth 1 -name '.render.*' -print)" ]
echo 'arch render tests passed'
