#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Limit FFmpeg's automatic V4L2 probing to the temporary codec.
set -eu
dev=$1
shift
[[ $dev =~ ^/dev/video[0-9]+$ ]]
name=$(cat "/sys/class/video4linux/${dev##*/}/name")
[[ $name == 'Cannon H264 Decoder' || $name == 'Cannon H264 Encoder' ]]
IFS=: read -r major minor <"/sys/class/video4linux/${dev##*/}/dev"
exec unshare --mount --propagation private bash -eu -c '
dev=$1
major=$2
minor=$3
shift 3
mount -t tmpfs -o nosuid,noexec,size=1m tmpfs /dev
mknod -m 600 "$dev" c "$major" "$minor"
mknod -m 666 /dev/null c 1 3
mknod -m 666 /dev/zero c 1 5
mknod -m 444 /dev/urandom c 1 9
exec ./ffmpeg -hide_banner -nostdin -nostats -loglevel verbose "$@"
' private-ffmpeg "$dev" "$major" "$minor" "$@"
