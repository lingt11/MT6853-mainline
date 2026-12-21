#!/bin/bash
set -eu
uname -v|grep '^#152 '
test ! -e /sys/devices/platform/10228000.mailbox
mods=()
cleanup() {
 sleep 1
 for ((i=${#mods[@]}-1;i>=0;i--));do rmmod "${mods[i]}" || break;done
 dmesg|grep -Ei 'cannon-queue|mtk_cmdq|10228000|overlay:|cmdq_thread'|tail -12
}
trap cleanup EXIT
for m in cannon_overlay cannon_gce cannon_cmdq cannon_queue_test;do
 insmod "./$m.ko"
 mods+=("$m")
done
cat /sys/module/cannon_queue_test/parameters/passed
test "$(cat /sys/module/cannon_queue_test/parameters/passed)" = 3
