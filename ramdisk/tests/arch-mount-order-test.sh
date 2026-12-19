#!/bin/sh
set -eu
src=$(CDPATH= cd "$(dirname "$0")/.." && pwd)/init
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
sed -n '/^prepare_arch_root(){/,/^}/p' "$src" |
    sed 's@ /arch\([ /]\|$\)@ ./arch\1@g' > fn
. ./fn
say(){ printf '%s\n' "$*" >> trace; }
fail(){ say "FAILED: $*"; exit 31; }
mkdir(){
    if [ "${1:-}" = -p ]; then command mkdir "$@"; return; fi
    [ "$bound" = yes ] || exit 90
    case "$mode:$1" in
        readonly:*|second:./arch/cannon13|badumount:./arch/cannon13) return 1;;
    esac
    command mkdir "$@"
}
mount(){
 case "$*" in
   '--bind /home/archroot ./arch') bound=yes; say root-bind;;
   '--bind /home ./arch/home') [ -d ./arch/home ] && say home-bind;;
   *) exit 91;;
 esac
}
umount(){ [ "$1" = ./arch ] || exit 92; say root-unbind; [ "$mode" != badumount ]; }
run_bad(){ rc=0; (prepare_arch_root) || rc=$?; [ "$rc" = 31 ]; }
command mkdir -p arch/home arch/cannon13
echo existing > arch/home/keep
mode=normal; bound=no; prepare_arch_root
[ -f arch/home/keep ]; grep -q home-bind trace
rm -rf arch; : > trace
prepare_arch_root
[ -d arch/home ] && [ -d arch/cannon13 ]; grep -q home-bind trace
rm -rf arch; : > trace
mode=readonly; run_bad
[ ! -e arch/home ]; grep -q '^FAILED: cannot create Arch target ./arch/home$' trace
grep -q root-unbind trace
: > trace; mode=second; run_bad
[ ! -e arch/home ]; grep -q '^FAILED: cannot create Arch target ./arch/cannon13$' trace
grep -q root-unbind trace
: > trace; mode=normal
touch arch/cannon13; run_bad; [ -f arch/cannon13 ] && [ ! -e arch/home ]
rm arch/cannon13; ln -s "$work" arch/cannon13; run_bad; [ -L arch/cannon13 ] && [ ! -e arch/home ]
rm arch/cannon13; : > trace; mode=badumount; run_bad
grep -q '^cannot unmount Arch root after cannot create Arch target ./arch/cannon13$' trace
grep -q '^FAILED: cannot create Arch target ./arch/cannon13$' trace
echo 'Arch mount namespace and cleanup cases passed'
