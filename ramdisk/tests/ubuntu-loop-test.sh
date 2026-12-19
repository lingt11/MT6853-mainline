#!/bin/sh
set -eu
src=$(CDPATH= cd "$(dirname "$0")/.." && pwd)/init
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sed -n '/^mount_ubuntu_loop(){/,/^}/p' "$src" > "$work/helper"
. "$work/helper"
dest=$work/root
mkdir -p "$dest/bin" "$dest/etc" "$dest/usr/local/sbin"
touch "$dest/bin/bash" "$dest/usr/local/sbin/cannon-boot"
chmod +x "$dest/bin/bash" "$dest/usr/local/sbin/cannon-boot"
say(){ :; }
fail(){ exit 90; }
losetup(){
 case "$1" in
  -f) [ "$mode" != nofree ] && printf '%s\n' /dev/loop7;;
  -d) printf 'detach %s\n' "$2" >> "$work/events";;
  *) printf 'attach %s\n' "$1" >> "$work/events"; [ "$mode" != attachfail ];;
 esac
}
mount(){ printf 'mount\n' >> "$work/events"; [ "$mode" != mountfail ]; }
umount(){ printf 'unmount\n' >> "$work/events"; [ "$mode" != umountfail ]; }
verify(){
 printf '%b' "$1" > "$work/expected"
 cmp "$work/expected" "$work/events"
 : > "$work/events"
}
: > "$work/events"
mode=nofree; if mount_ubuntu_loop fake "$dest"; then exit 1; fi; verify ''
mode=attachfail; if mount_ubuntu_loop fake "$dest"; then exit 1; fi; verify 'attach /dev/loop7\n'
mode=mountfail; if mount_ubuntu_loop fake "$dest"; then exit 1; fi; verify 'attach /dev/loop7\nmount\ndetach /dev/loop7\n'
echo ID=alpine > "$dest/etc/os-release"
mode=invalid; if mount_ubuntu_loop fake "$dest"; then exit 1; fi; verify 'attach /dev/loop7\nmount\nunmount\ndetach /dev/loop7\n'
mode=umountfail; (mount_ubuntu_loop fake "$dest") && exit 1; verify 'attach /dev/loop7\nmount\nunmount\n'
echo ID=ubuntu > "$dest/etc/os-release"
mode=ok; mount_ubuntu_loop fake "$dest"; verify 'attach /dev/loop7\nmount\n'
echo 'Ubuntu loop ownership cases passed'
