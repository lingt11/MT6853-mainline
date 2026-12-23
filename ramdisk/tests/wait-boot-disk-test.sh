#!/bin/sh
set -eu
ramdisk=$(CDPATH= cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sed -n '/^wait_userdata(){/,/^}/p' "$ramdisk/init" > "$work/helper"
. "$work/helper"
probe_userdata(){
 scans=$((scans+1))
 [ "$scans" != "$found" ] || homedev=/dev/fake-userdata
}
sleep(){ sleeps=$((sleeps+1)); }
for found in 1 4 14 15; do
 scans=0 sleeps=0 homedev= rc=0
 wait_userdata || rc=$?
 case "$found" in
  1) [ "$rc/$scans/$sleeps/$homedev" = '0/1/0//dev/fake-userdata' ];;
  4) [ "$rc/$scans/$sleeps/$homedev" = '0/4/3//dev/fake-userdata' ];;
  14) [ "$rc/$scans/$sleeps/$homedev" = '0/14/13//dev/fake-userdata' ];;
  15) [ "$rc/$scans/$sleeps/$homedev" = '1/14/13/' ];;
 esac
done
echo 'userdata timing tests passed'
