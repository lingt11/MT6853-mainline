#!/bin/bash
set -euo pipefail
support=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
arch="$support/../arch/usb-irq"
packaged="$support/files/usr/lib/cannon/usb-irq"
cmp "$arch" "$packaged"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/proc/123"
printf '143: 0 0 0 11201000.usb\n' > "$tmp/proc/interrupts"
printf 'irq/143-11201000.usb\n' > "$tmp/proc/123/comm"
printf 'Name:\tirq/143-11201000.usb\nPPid:\t2\n' > "$tmp/proc/123/status"
printf 'prio : 120\npolicy : 0\nuclamp.min : 1\nuclamp.max : 1024\n' > "$tmp/proc/123/sched"
cat > "$tmp/uclampset" <<'EOF'
#!/bin/bash
set -eu
while [ "$#" -gt 0 ]; do case "$1" in -m) shift; min=$1;; -p) shift; pid=$1;; esac; shift; done
printf '%s\n' "$pid" >> "$CANNON_PROC/calls"
sed -i "s/^uclamp.min : .*/uclamp.min : $min/" "$CANNON_PROC/$pid/sched"
EOF
chmod 755 "$tmp/uclampset"
run() { CANNON_PROC="$tmp/proc" CANNON_UCLAMPSET="$tmp/uclampset" "$packaged"; }
run
grep -Fxq 'uclamp.min : 0' "$tmp/proc/123/sched"
grep -Fxq 'uclamp.max : 1024' "$tmp/proc/123/sched"
grep -Fxq 'policy : 0' "$tmp/proc/123/sched"
grep -Fxq 'prio : 120' "$tmp/proc/123/sched"
run
[[ $(cat "$tmp/proc/calls") == 123 ]]
printf 'Name:\tirq/143-11201000.usb\nPPid:\t1\n' > "$tmp/proc/123/status"
if run; then
    echo 'non-kernel process unexpectedly accepted' >&2
    exit 1
fi
[[ $(cat "$tmp/proc/calls") == 123 ]]
echo 'usb-irq mock test ok'
