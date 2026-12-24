#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run as the desktop user. Read sysfs only and allow the compositor to settle.
set -eu
gpu=/sys/bus/platform/devices/13000000.gpu
df=$gpu/devfreq/13000000.gpu
test -e "$gpu/of_node/operating-points-v2"
test -e /sys/firmware/devicetree/base/opp-table-gpu/opp-390000000/opp-suspend ||
 { echo "No GPU suspend OPP in the running device tree" >&2; exit 1; }
# Require a stable suspended interval to exclude transitions during reads.
count=0
for i in $(seq 1 60); do
 before=$(cat "$gpu/power/runtime_status")
 freq=$(cat "$df/cur_freq")
 after=$(cat "$gpu/power/runtime_status")
 if [ "$before:$after" = suspended:suspended ]; then
  if [ "$freq" = 390000000 ]; then
   count=$((count + 1))
   if [ "$count" -ge 3 ]; then
    echo "GPU suspended at 390 MHz"
    exit 0
   fi
  else
   count=0
  fi
 else
  count=0
 fi
 sleep 0.1
done
echo "No stable idle sample (last state $after, frequency $freq Hz)" >&2
exit 1
