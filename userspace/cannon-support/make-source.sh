#!/bin/sh
set -eu
cd "$(dirname "$0")"
ver=$(awk -F= '$1=="pkgver"{gsub(/[[:space:]"\x27]/,"",$2); print $2; exit}' PKGBUILD)
case "$ver" in ''|*[!A-Za-z0-9._+]*) echo 'invalid or missing pkgver' >&2; exit 1;; esac
name="cannon-support-$ver-src.tar.gz"
work=$(mktemp -d .make-source.XXXXXX)
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
tar --sort=name --mode=u=rwX,go=rX --mtime='UTC 1970-01-01' --owner=0 --group=0 --numeric-owner \
    --transform="s,^files,cannon-support-$ver/files," -czf "$work/$name" files
digest=$(sha256sum < "$work/$name")
mv -fT -- "$work/$name" "$name"
echo "generated $name"
printf '%s  %s\n' "${digest%% *}" "$name"
