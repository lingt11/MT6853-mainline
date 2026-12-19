#!/bin/sh
set -eu
ramdisk=$(CDPATH= cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sed -n '/^wait_boot_disk(){/,/^}/p' "$ramdisk/init" > "$work/helper"
. "$work/helper"
scans=0
sleeps=0
probe_boot_disks(){
 scans=$((scans+1))
 [ "$scans" -ne 1 ] || homedev=/dev/fake-userdata
 [ "$scans" -ne 4 ] || rootdev=/dev/fake-super
}
sleep(){ sleeps=$((sleeps+1)); }
homedev= rootdev=
wait_boot_disk home
[ "$scans/$sleeps/$homedev/$rootdev" = '1/0//dev/fake-userdata/' ]
wait_boot_disk root
[ "$scans/$sleeps/$rootdev" = '4/2//dev/fake-super' ]
scans=20 sleeps=0 rootdev=
if wait_boot_disk root; then exit 1; fi
[ "$scans/$sleeps" = 34/13 ]
echo 'boot disk timing tests passed'
