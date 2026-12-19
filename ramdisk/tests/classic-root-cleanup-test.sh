#!/bin/sh
set -eu
src=$(CDPATH= cd "$(dirname "$0")/.." && pwd)/init
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
# Replay just the classic mount branch, with no real mount or block device.
sed -n '/^ if mount -t ext4 -o rw "\$rootdev" \/newroot; then$/,/^ fi$/p' "$src" |
    sed 's@/newroot@./newroot@g' > entry
[ -s entry ]
mkdir -p newroot/bin newroot/usr/local/sbin newroot/etc
touch newroot/bin/bash newroot/usr/local/sbin/cannon-boot
chmod +x newroot/bin/bash newroot/usr/local/sbin/cannon-boot
rootdev=fake
say(){ :; }
fail(){ case "$*" in 'cannot unmount rejected legacy root') exit 31;; *) exit 32;; esac; }
mount(){ printf 'mount\n' >> trace; [ "$mode" != mountfail ]; }
umount(){ printf 'umount\n' >> trace; [ "$mode" != cleanupfail ]; }
run(){
 mode=$1 ubuntu_ok=0
 : > trace
 . ./entry
 printf 'after:%s\n' "$ubuntu_ok" >> trace
}
expect(){ printf '%b' "$1" > expected; cmp expected trace; }
echo ID=ubuntu > newroot/etc/os-release
run success; expect 'mount\nafter:1\n'
echo ID=alpine > newroot/etc/os-release
run invalid; expect 'mount\numount\nafter:0\n'
rc=0; (set +e; run cleanupfail) || rc=$?
[ "$rc" = 31 ]; expect 'mount\numount\n'
run mountfail; expect 'mount\nafter:0\n'
echo 'Classic root cleanup cases passed'
