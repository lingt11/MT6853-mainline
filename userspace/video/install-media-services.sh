#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Requires the existing private Cannon runtime and matching kernel modules.
set -euo pipefail
cd "$(dirname "$0")"
D=/opt/cannon-player
V=$D/vdec
[[ $EUID = 0 && $(stat -c '%u:%a' "$V") = 0:700 ]]
grep -q ' #15[23456] ' /proc/version
getent passwd qq >/dev/null
module_dir=${MODULE_DIR:-../../kernel/video}
for k in cannon_venc.ko cannon_vcu_caps.ko; do cmp "$module_dir/$k" "$V/$k"; done
test ! -e /sys/module/cannon_venc
for f in "$D"/usr/bin/{mpv,ffmpeg,ffprobe} "$V"/{cannon_venc.ko,cannon_vcu_caps.ko,v4l2-mem2mem.ko,probe/system/bin/linker};do test -s "$f";done
test ! -e /sys/module/cannon_vcu_caps
for name in mpv ffmpeg ffprobe; do
 dst=/usr/local/bin/$name
 if [[ ! -e $dst && ! -L $dst && ! -x /usr/bin/$name ]]; then install -m755 arch-media "$dst"; fi
done
install -m755 arch-media "$D/ffmpeg"
install -m644 native-broker.py frontend.sh media-client.py codec-job.sh vcu-session.sh "$V/"
install -m644 cannon-native.service cannon-v4l2.service cannon-vdec.service cannon-media@.service cannon-venc@.service cannon-henc@.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable --now cannon-v4l2.service
bash "$V/codec-job.sh" idle
systemctl enable --now cannon-native.service
