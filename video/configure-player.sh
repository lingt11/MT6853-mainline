#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
cd "$(dirname "$0")"
[[ $(id -un) == qq ]]
conf=${XDG_CONFIG_HOME:-$HOME/.config}/mpv/mpv.conf
plugins=${XDG_DATA_HOME:-$HOME/.local/share}/gstreamer-1.0/plugins
mkdir -p "$(dirname "$conf")" "$plugins"
# Optional AV1 plugins for the private Arch runtime. Prefer distro packages
# on a full installation, and never overwrite existing user plugins.
for name in libgstvideo4linux2.so libgstisomp4.so libgstdav1d.so libgstaom.so; do
 case "$name" in
  libgstdav1d.so|libgstaom.so) [[ ! -e /usr/lib/gstreamer-1.0/$name ]] || continue ;;
 esac
 src=/opt/cannon-player/gst/$name
 if [[ -f $src && ! -e $plugins/$name && ! -L $plugins/$name ]]; then ln -s "$src" "$plugins/$name"; fi
done
if [[ -e $conf || -L $conf ]]; then
 cmp -s cannon-mpv.conf "$conf" || { echo "请手动合并 cannon-mpv.conf 到 $conf 的全局段，保留其他设置"; exit 1; }
else
 install -m644 cannon-mpv.conf "$conf"
fi
