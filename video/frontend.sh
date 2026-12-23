#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")"
case "$1" in
 start)
  own=0
  if [[ ! -e /sys/module/v4l2_mem2mem ]]; then
   insmod ./v4l2-mem2mem.ko
   own=1
  fi
  if ! bash codec-job.sh start; then
   if (( own )); then rmmod v4l2_mem2mem; fi
   exit 1
  fi
  if (( own )); then touch /run/cannon-v4l2.owned; fi;;
 stop)
  bash codec-job.sh stop
  if [[ -e /run/cannon-v4l2.owned ]]; then
   rmmod v4l2_mem2mem
   unlink /run/cannon-v4l2.owned
  fi;;
 *) exit 2;;
esac
