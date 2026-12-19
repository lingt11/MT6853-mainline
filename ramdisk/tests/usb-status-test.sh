#!/bin/sh
set -eu
src=$(CDPATH= cd "$(dirname "$0")/.." && pwd)/usb-init
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sed -n '/^report_local_usb() {/,/^}/p' "$src" > "$work/fn"
. "$work/fn"
log(){ printf '%s\n' "$*"; }
out=$(report_local_usb 'ACM + UAC2' "$work/missing")
[ "$out" = 'ACM + UAC2 locally ready; UDC state: unknown; host function not verified' ]
for state in 'not attached' addressed configured; do
    printf '%s\n' "$state" > "$work/state"
    out=$(report_local_usb 'ACM + RNDIS' "$work/state")
    [ "$out" = "ACM + RNDIS locally ready; UDC state: $state; host function not verified" ]
done
echo 'USB status cases passed'
