#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Run in a fresh build directory with an unpacked FFmpeg release as $1.
set -eu
src=$(realpath "${1:?Usage: build-ffmpeg.sh /path/to/ffmpeg-9.1}")
test "$(cat "$src/RELEASE")" = 9.1
test ! -e config.h
test ! -e ffmpeg
args=()
if [[ -n ${CANNON_CC:-} ]]; then
 args=(--enable-cross-compile --arch=aarch64 --target-os=linux
       --cc="$CANNON_CC" --ld="$CANNON_CC" --ar=llvm-ar --ranlib=llvm-ranlib
       --nm=llvm-nm --strip=llvm-strip --host-cc=clang)
elif [[ $(uname -m) != aarch64 ]]; then
 echo 'Set CANNON_CC to an AArch64 Linux compiler wrapper including its sysroot.' >&2
 exit 2
fi
"$src/configure" "${args[@]}" \
 --disable-everything --disable-autodetect --disable-network --disable-doc \
 --disable-debug --disable-ffplay --disable-ffprobe --enable-ffmpeg \
 --enable-v4l2-m2m --enable-protocol=file,pipe --enable-demuxer=h264,hevc,mov,rawvideo \
 --enable-muxer=rawvideo,h264,hevc,framehash,null,mp4 --enable-parser=h264,hevc \
 --enable-decoder=h264_v4l2m2m,rawvideo \
 --enable-encoder=rawvideo,h264_v4l2m2m,hevc_v4l2m2m,wrapped_avframe \
 --enable-filter=scale,format,setpts,null \
 --enable-bsf=h264_mp4toannexb,filter_units,h264_metadata,setts --enable-small
for component in DECODER ENCODER; do
 grep -qx "#define CONFIG_H264_V4L2M2M_${component} 1" config_components.h
done
grep -qx '#define CONFIG_HEVC_V4L2M2M_ENCODER 1' config_components.h
grep -qx '#define CONFIG_H264_DECODER 0' config_components.h
make -j"${JOBS:-4}" ffmpeg
