#!/bin/bash
set -euo pipefail
SCRIPT=/home/lingt/dsh-app/workpath/kept/round2-20261218/cannon-support/files/usr/lib/cannon/usb-audio-bridge
WORK=$(mktemp -d); trap 'rm -rf "$WORK"' EXIT
cfg(){ printf 'desktop_user = %s\nspeaker_sink = alsa_output.platform-sound.HiFi__Speaker__sink\n' "$1" > "$WORK/$2"; }
cfg root root.conf; if CANNON_USB_BRIDGE_CONFIG="$WORK/root.conf" "$SCRIPT" session >/dev/null 2>&1; then echo 'root unexpectedly allowed'; exit 1; fi
cfg no_such_user_for_cannon no.conf; if CANNON_USB_BRIDGE_CONFIG="$WORK/no.conf" "$SCRIPT" session >/dev/null 2>&1; then echo 'missing user unexpectedly allowed'; exit 1; fi
if CANNON_USB_BRIDGE_CONFIG="$WORK/missing.conf" "$SCRIPT" session >/dev/null 2>&1; then echo 'missing config unexpectedly allowed'; exit 1; fi
echo 'usb-audio-bridge config failure tests ok'
