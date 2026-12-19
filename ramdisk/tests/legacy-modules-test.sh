#!/bin/sh
set -eu
ramdisk=$(CDPATH= cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# The implementation is embedded so no helper needs adding to initramfs.
sed -n '/^install_legacy_modules(){/,/^}/p' "$ramdisk/init" > "$work/helper"
. "$work/helper"
say(){ printf '%s\n' "$*" >&2; }
from="$work/staging-modules/7.4.0-rc6-cannon"
to="$work/legacy-modules/7.4.0-rc6-cannon"
mkdir -p "$from" "$to"
state="$work/legacy-modules/.cannon-modules-7.4.0-rc6-cannon"
echo old > "$to/old"
echo new > "$from/new"
if install_legacy_modules "$from" "$to"; then exit 1; fi
[ "$(cat "$to/old")" = old ]
: > "$from/modules.dep"
(
 cp(){ return 1; }
 if install_legacy_modules "$from" "$to"; then exit 1; fi
)
[ "$(cat "$to/old")" = old ]
(
 mv(){
    case "$1" in */.cannon-modules-*/new/*) return 1;; esac
    command mv "$@"
 }
 if install_legacy_modules "$from" "$to"; then exit 1; fi
)
[ "$(cat "$to/old")" = old ]
[ ! -e "$state/new" ]
# Simulate an interrupted boot immediately after the backup rename.
mkdir -p "$state/previous"
mv "$to" "$state/previous/"
# Replay the actual Ubuntu/legacy invocation, redirecting its two root paths.
sed -n '/^ release=\$(uname -r)$/,+2p' "$ramdisk/init" |
  sed -e 's@"/modules/lib/modules/\$release"@"$work/missing-source/$release"@'       -e 's@"/newroot/lib/modules/\$release"@"$work/legacy-modules/$release"@' > "$work/call"
[ "$(wc -l < "$work/call")" -eq 3 ]
(
 uname(){ printf '%s\n' 7.4.0-rc6-cannon; }
 . "$work/call"
)
[ "$(cat "$to/old")" = old ]
[ ! -e "$state/previous/7.4.0-rc6-cannon" ]
install_legacy_modules "$from" "$to"
[ ! -e "$to/old" ]
[ "$(cat "$to/new")" = new ]
[ -f "$to/modules.dep" ]
[ "$(cat "$state/previous/7.4.0-rc6-cannon/old")" = old ]
# A successful repeat updates the prior backup without nesting it.
install_legacy_modules "$from" "$to"
[ "$(cat "$state/previous/7.4.0-rc6-cannon/new")" = new ]
[ ! -e "$to/7.4.0-rc6-cannon" ]
install_legacy_modules "$from" "$work/absent/a-release"
[ "$(cat "$work/absent/a-release/new")" = new ]
echo 'legacy module update tests passed'
