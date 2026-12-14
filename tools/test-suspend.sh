#!/bin/sh
set -eu
cd /sys/power
grep -qw freeze state
test -w /sys/module/cannon_keys/parameters/wake_after
test -e /sys/class/power_supply/charger/status
test "$(cat /sys/module/cannon_charge/parameters/error)" = 0
test "$(cat pm_test | grep -o '\[none\]')" = '[none]'
test "$(cat /sys/module/cannon_keys/parameters/wake_after)" -gt 0
echo "start $(date -u) $(cat /proc/uptime)"
cat suspend_stats/success suspend_stats/fail
prev=$(cat /run/screen.state)
restore(){
 if [ "$prev" = on ]; then /usr/local/bin/screen-set on || true; fi
 echo "end $(date -u) $(cat /proc/uptime)"
 cat suspend_stats/success suspend_stats/fail
 cat suspend_stats/last_failed_dev suspend_stats/last_failed_step
 dmesg | grep -Ei 'pm: suspend|suspend timeout wake|power key wake|failed to suspend|PM: failed|error -[0-9]|Call trace' | tail -18
}
trap restore EXIT
if [ "$prev" = on ]; then /usr/local/bin/screen-set off; fi
sleep 2
sync
echo freeze >state
