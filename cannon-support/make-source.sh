#!/bin/sh
set -eu
cd "$(dirname "$0")"
ver=$(awk -F= '$1=="pkgver"{gsub(/[[:space:]"\x27]/,"",$2); print $2; exit}' PKGBUILD)
name="cannon-support-$ver-src.tar.gz"
tar --sort=name --mtime='UTC 1970-01-01' --owner=0 --group=0 --numeric-owner \
    --transform="s,^files,cannon-support-$ver/files," -czf "$name" files
echo "generated $name"
sha256sum "$name"
