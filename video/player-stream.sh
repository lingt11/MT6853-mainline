#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Send Y4M to an unprivileged player on stdout. Never mix in diagnostic text.
set -euo pipefail
cd "$(dirname "$0")"
[[ $EUID == 0 && $# == 0 && ! -t 1 ]]
export CANNON_STREAM=3 CANNON_VERIFY=0 SAVE_NV12=0
exec bash codec-job.sh decode 3>&1 >&2
