#!/bin/sh
set -eu
src=$(CDPATH= cd "$(dirname "$0")/.." && pwd)/init
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# Replay the real fallback stage; regular files stand in for block nodes.
sed -n "/^say 'falling back to Alpine root'/,/^mount -t ext4 -o ro,noload/p" "$src" |
    sed 's/-b "\$rootdev"/-f "$rootdev"/g' > "$work/entry"
say(){ :; }
fail(){ [ "$*" = 'legacy Alpine root missing' ] && exit 91; exit 1; }
wait_boot_disk(){
 [ "$1" = root ] && [ -z "$rootdev" ] || exit 1
 echo wait >> "$work/calls"
 [ "$mode" != absent ] || return 1
 rootdev=$work/late
}
mount(){ [ "$*" = "-t ext4 -o ro,noload $rootdev /lower" ] || exit 1; echo mount >> "$work/calls"; }
: > "$work/late"
mode=normal; rootdev=$work/late
. "$work/entry"
[ "$(cat "$work/calls")" = mount ]
: > "$work/calls"
mode=normal; rootdev=
. "$work/entry"
[ "$(cat "$work/calls")" = "$(printf 'wait\nmount')" ]
: > "$work/calls"
mode=absent; rootdev=$work/stale
status=0
(. "$work/entry") || status=$?
[ "$status" = 91 ] && [ "$(cat "$work/calls")" = wait ]
echo 'Alpine fallback cases passed'
