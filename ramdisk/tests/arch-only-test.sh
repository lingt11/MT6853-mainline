#!/bin/sh
set -eu
repo=$(CDPATH= cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/ramdisk"
cp "$repo/ramdisk/init" "$work/ramdisk/init"
(cd "$work"; patch --fuzz=0 -p1 < "$repo/arch/modules.patch")
# Exercise the actual Arch dispatch and regenerated bind patch without mounts.
if grep -Eq 'ubuntu\.do-install|mount_ubuntu_loop|/newroot|/cannon-stage2|losetup|[[:space:]]dd[[:space:]]' "$work/ramdisk/init"; then
    echo 'legacy boot operation retained' >&2; exit 1
fi
mkdir -p "$work/home/archroot/etc" "$work/home/archroot/usr/local/sbin" "$work/camera"
printf '#!/bin/sh\n' > "$work/home/archroot/usr/local/sbin/cannon-boot"
chmod +x "$work/home/archroot/usr/local/sbin/cannon-boot"
printf 'event camera\n' > "$work/camera/boot-camera.sh"
{
cat <<'BODY'
event(){ printf '%s\n' "$*" >> "$trace"; }
say(){ :; }
fail(){ event "fail $*"; exit 31; }
prepare_arch_root(){ event prepare; }
cp(){ event copy; }
mount(){
 case "$*" in
   '--bind /arch/usr/lib/cannon-'*'/modules /arch/usr/lib/modules/7.4.0-rc6')
    event modules; [ "$scenario" != bad-modules ];;
   '--bind /arch/usr/lib/cannon-'*'/load-gauge /arch/usr/local/lib/cannon-std/load-gauge') event gauge;;
   '--bind /arch/usr/lib/cannon-'*'/load-rng /arch/usr/local/lib/cannon-rng144/load') event rng;;
   '--move /dev /arch/dev') event dev;;
   '--move /proc /arch/proc') event proc;;
   '--move /sys /arch/sys') event sys;;
   *) exit 90;;
 esac
}
switch_root(){ [ "$*" = '/arch /usr/local/sbin/cannon-boot' ] || exit 91; event switch_root; exit 0; }
BODY
sed -n '/^rootfs_os_allowed(){/,/^}/p' "$work/ramdisk/init"
sed -n '/^if rootfs_os_allowed /,$p' "$work/ramdisk/init" |
  sed 's@/home/archroot/@./home/archroot/@g; s@/camera/boot-camera.sh@./camera/boot-camera.sh@g; s@exec switch_root@switch_root@'
} > "$work/dispatch"
cd "$work"
export trace=trace scenario=good
expected=$(printf '%s\n' prepare copy modules gauge rng camera dev proc sys switch_root)
os=home/archroot/etc/os-release
for id in arch archarm '"arch"' "'archarm'"; do
 printf 'ID=%s\n' "$id" > "$os"; : > "$trace"
 "${TEST_SHELL:-sh}" dispatch; [ "$(cat "$trace")" = "$expected" ]
done
bad(){
 : > "$trace"; rc=0
 "${TEST_SHELL:-sh}" dispatch || rc=$?
 [ "$rc" = 31 ] && [ "$(cat "$trace")" = 'fail Arch root unavailable: check /home/archroot' ]
}
for id in ubuntu alpine arch-like; do printf 'ID=%s\n' "$id" > "$os"; bad; done
printf 'ID=arch\nID=ubuntu\n' > "$os"; bad
printf 'ID=arch\nX=$(touch unwanted)\n' > "$os"; : > "$trace"
"${TEST_SHELL:-sh}" dispatch; [ ! -e unwanted ] && [ "$(cat "$trace")" = "$expected" ]
chmod -x home/archroot/usr/local/sbin/cannon-boot; bad
chmod +x home/archroot/usr/local/sbin/cannon-boot
scenario=bad-modules; : > "$trace"; rc=0
"${TEST_SHELL:-sh}" dispatch || rc=$?
[ "$rc" = 31 ]
[ "$(head -n 3 "$trace")" = "$(printf '%s\n' prepare copy modules)" ]
[ "$(wc -l < "$trace")" -eq 4 ]
grep -Eq '^fail modules[0-9]+$' "$trace"
echo 'Arch-only dispatch, bind order and failure diagnostics passed'
