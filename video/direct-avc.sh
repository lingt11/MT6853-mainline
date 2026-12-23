#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Runs one trusted input.mp4 inside a dedicated root-owned 0700 job directory.
set -euo pipefail
cd "$(dirname "$0")"
export CANNON_VERIFY=0
if [[ ${1:-} == --verify ]]; then export CANNON_VERIFY=1; shift; fi
[[ $EUID == 0 && $# == 2 && $2 =~ ^wayland-[0-9]+$ && -x ./cannon-display ]]
uid=$(id -u -- "$1")
[[ $uid -gt 0 && -S /run/user/$uid/$2 ]]
export CANNON_UID="$uid" CANNON_WAYLAND="$2" CANNON_STREAM=2 SAVE_NV12=0
exec bash codec-job.sh decode
