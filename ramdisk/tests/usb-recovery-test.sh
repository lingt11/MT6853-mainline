#!/bin/sh
set -eu
src=$(CDPATH= cd "$(dirname "$0")/.." && pwd)/usb-init
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
sed -n '/^recover_acm() {/,/^}/p' "$src" > fn
. ./fn
log(){ echo "$*" >> trace; }
fail(){ log "$*"; exit 90; }
acm_ready(){ [ "$ready" = yes ]; }
wait_for(){ [ "$1" = acm_ready ] && [ "$retry_ready" = yes ]; }
udc=known-controller
mkdir -p configs/c.1 strings/0x409
touch configs/c.1/uac2.usb0
echo original > strings/0x409/product
echo "$udc" > UDC
ready=yes retry_ready=no
recover_acm
[ -f configs/c.1/uac2.usb0 ] && [ "$(cat strings/0x409/product)" = original ]
grep -q 'preserving bound ACM' trace
echo other-controller > UDC
rc=0
(recover_acm) || rc=$?
[ "$rc" = 90 ] && [ "$(cat UDC)" = other-controller ] && [ -f configs/c.1/uac2.usb0 ]
echo "$udc" > UDC
ready=no retry_ready=yes
recover_acm
[ ! -e configs/c.1/uac2.usb0 ] && [ "$(cat strings/0x409/product)" = 'Cannon ACM' ]
grep -q 'ACM recovery ready' trace
rm -rf strings
: > UDC
recover_acm
grep -q 'could not update ACM product label' trace
[ "$(cat UDC)" = "$udc" ]
echo 'USB recovery mock cases passed'
