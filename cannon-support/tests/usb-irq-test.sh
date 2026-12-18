#!/bin/bash
set -euo pipefail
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
sed -i "s/^uclamp.min : .*/uclamp.min : $min/" "$CANNON_PROC/$pid/sched"
EOF
chmod 755 "$tmp/uclampset"
CANNON_PROC="$tmp/proc" CANNON_UCLAMPSET="$tmp/uclampset" /home/lingt/dsh-app/workpath/kept/round2-20261218/repo/arch/usb-irq
grep -E 'uclamp.min|uclamp.max|policy|prio' "$tmp/proc/123/sched"
CANNON_PROC="$tmp/proc" CANNON_UCLAMPSET="$tmp/uclampset" /home/lingt/dsh-app/workpath/kept/round2-20261218/repo/arch/usb-irq
echo 'usb-irq mock test ok'
