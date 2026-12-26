#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Fresh installation on Arch with distribution mpv, zenity and xdg-utils.
set -euo pipefail
cd "$(dirname "$0")"
[[ $EUID = 0 && $# = 1 && -x /usr/bin/mpv && -x /usr/bin/zenity ]]
user=$1
uid=$(id -u -- "$user")
home=$(getent passwd "$uid" | cut -d: -f6)
base=/opt/cannon-player
[[ $uid -gt 0 && ! -e $base && -d $home ]]
install -d -m755 "$base/usr/bin" "$base/usr/lib"
ln -s /usr/bin/mpv "$base/usr/bin/mpv"
install -m755 cannon-player "$base/"
install -m644 controls.conf "$base/"
runuser -u "$user" -- env HOME="$home" XDG_RUNTIME_DIR="/run/user/$uid" sh -eu -c '
 cd "$HOME"
 apps=$HOME/.local/share/applications
 mkdir -p "$apps"
 test ! -e "$apps/cannon-player.desktop"
 set -C
 cat > "$apps/cannon-player.desktop"
 update-desktop-database "$apps"
 xdg-mime default cannon-player.desktop video/mp4
 xdg-mime query default video/mp4
' < cannon-player.desktop
