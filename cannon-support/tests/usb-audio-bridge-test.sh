#!/bin/bash
set -euo pipefail
SCRIPT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)/files/usr/lib/cannon/usb-audio-bridge"
[[ -x $SCRIPT ]] || { echo "missing executable: $SCRIPT" >&2; exit 1; }
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
unset CANNON_DESKTOP_USER CANNON_SPEAKER_SINK
cfg(){ printf 'desktop_user = %s\nspeaker_sink = alsa_output.platform-sound.HiFi__Speaker__sink\n' "$1" > "$WORK/$2"; }
expect_failure() {
    local file=$1 expected=$2 output status=0
    output=$(CANNON_USB_BRIDGE_CONFIG="$WORK/$file" "$SCRIPT" session 2>&1) || status=$?
    if [[ $status != 1 || $output != *"usb-audio-bridge: $expected"* ]]; then
        echo "unexpected result for $file (exit $status): $output" >&2
        exit 1
    fi
}
cfg root root.conf
expect_failure root.conf 'configured desktop_user must not be root'
cfg no_such_user_for_cannon no.conf
expect_failure no.conf 'configured desktop_user does not exist: no_such_user_for_cannon'
expect_failure missing.conf 'cannot read'
echo 'usb-audio-bridge config failure tests ok'
