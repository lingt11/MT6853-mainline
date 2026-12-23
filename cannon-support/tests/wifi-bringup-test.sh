#!/bin/bash
set -euo pipefail
SCRIPT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)/files/usr/lib/cannon/wifi-bringup"
[ -x "$SCRIPT" ] || { printf 'missing executable fixture: %s\n' "$SCRIPT" >&2; exit 1; }
WORK=$(mktemp -d)
cleanup() {
  for dir in "$WORK"/*; do
    D=$dir
    kill_launcher
  done
  rm -rf -- "$WORK"
}
trap cleanup EXIT

setup() {
  CASE=$1; rm -rf "$WORK/$CASE"; D=$WORK/$CASE
  mkdir -p "$D/run" "$D/cannon13" "$D/sys/module/cannon_battery" "$D/sys/class/net" "$D/proc" "$D/bin" "$D/dev"
  printf 'NVRAM_TEST_DATA' > "$D/cannon13/WIFI_NVRAM"
  ln -s /dev/null "$D/dev/wmtwifi"
  cat > "$D/bin/insmod" <<'EOF'
#!/bin/bash
echo "$*" >> "$MOCK_LOG"
mod=$(basename "$1" .ko)
mkdir -p "$CANNON_SYS_MODULE/$mod"
case "$1" in
  *cannon_wifion.ko|*wlan_drv_gen4m.ko) mkdir -p "$CANNON_SYS_CLASS_NET/wlan0/device"; : > "$CANNON_SYS_CLASS_NET/wlan0/device/driver"; printf '02:08:22:aa:bb:01\n' > "$CANNON_SYS_CLASS_NET/wlan0/address";;
esac
if [ "$(basename "$1")" = wlan_drv_gen4m.ko ]; then
  if [ "$MOCK_DELAY_WMT" = 1 ]; then ( sleep 1; ln -sf /dev/null "$CANNON_WMTWIFI_DEV" ) &
  else [ -d "$CANNON_WMTWIFI_DEV" ] || ln -sf /dev/null "$CANNON_WMTWIFI_DEV"; fi
fi
exit 0
EOF
  cat > "$D/bin/wmtloader" <<'EOF'
#!/bin/bash
echo wmtloader >> "$MOCK_LOG"
exit 0
EOF
  cat > "$D/bin/mtk_launcher" <<'EOF'
#!/bin/bash
echo launcher >> "$MOCK_LOG"
echo $$ > "$MOCK_LAUNCHER_PID_FILE"
fake="$CANNON_PROC_DIR/$$"
mkdir -p "$fake"
printf 'mtk_launcher\n' > "$fake/comm"
printf '0::/system.slice/cannon-wifi.service\n' > "$fake/cgroup"
printf '0:0\n' > "$fake/status"
if [ "${MOCK_LAUNCHER_READY:-1}" = 1 ]; then echo '上电完成'; fi
if [ "${MOCK_LAUNCHER_STAY:-0}" = 1 ]; then
  trap 'rm -rf "$fake"' EXIT
  while :; do sleep 1; done
fi
sleep 0.2
rm -rf "$fake"
if [ "${MOCK_LAUNCHER_READY:-1}" = 1 ]; then exit 0; fi
exit 1
EOF
  cat > "$D/bin/ip" <<'EOF'
#!/bin/bash
echo "ip $*" >> "$MOCK_LOG"
exit 0
EOF
  chmod 755 "$D/bin/"*
  : > "$D/mock.log"
}

common_env() {
  env CANNON_RUN_DIR="$D/run" CANNON13_DIR="$D/cannon13" CANNON_SYS_CLASS_NET="$D/sys/class/net" CANNON_SYS_MODULE="$D/sys/module" CANNON_PROC_DIR="$D/proc" CANNON_BIN_DIR="$D/bin" \
    CANNON_WMTLOADER="$D/bin/wmtloader" CANNON_MTK_LAUNCHER="$D/bin/mtk_launcher" CANNON_PYTHON="${TEST_PYTHON:-/usr/bin/python3}" \
    CANNON_MAC_TOOL="$D/no-mac" CANNON_WIFI_MAC_FILE="$D/no-wifi-mac" CANNON_NVRAM="$D/cannon13/WIFI_NVRAM" \
    CANNON_WMTWIFI_DEV="${TEST_WMTWIFI_DEV:-$D/dev/wmtwifi}" CANNON_STPWMT_DEV=/dev/null CANNON_IP="$D/bin/ip" CANNON_INSMOD="$D/bin/insmod" \
    CANNON_LOCK_WAIT=1 CANNON_LAUNCHER_WAIT=2 CANNON_WLAN_WAIT=2 CANNON_STPWMT_WAIT=1 CANNON_WMTWIFI_WAIT=3 \
    MOCK_LOG="$D/mock.log" MOCK_LAUNCHER_PID_FILE="$D/launcher.pid" "$SCRIPT"
}

assert_contains() { grep -Fq -- "$2" "$1" || { echo "missing '$2' in $1"; cat "$1"; exit 1; }; }
assert_absent() { ! grep -Fq -- "$2" "$1" || { echo "unexpected '$2' in $1"; cat "$1"; exit 1; }; }
kill_launcher() {
  if [ -f "$D/launcher.pid" ]; then
    p=$(cat "$D/launcher.pid" 2>/dev/null || true)
    if [ -n "$p" ]; then kill "$p" 2>/dev/null || true; sleep 0.2; fi
  fi
  rm -f "$D/launcher.pid"
}

echo '== initial success + health repeat'
setup success; D=$WORK/success; export MOCK_LAUNCHER_READY=1 MOCK_LAUNCHER_STAY=1
common_env > "$D/wifi.log"
assert_contains "$D/run/cannon-wifi.state" 'stage=ready'
assert_contains "$D/run/wifi-state" 'wlan0 ready for NetworkManager'
assert_contains "$D/wifi.log" 'NVRAM submitted (bytes=15 write=27); driver_ack=not_exposed'
calls_after_first=$(wc -l < "$D/mock.log")
# the mock launcher is still alive in the fake service cgroup
common_env >/dev/null
[ "$(grep -c 'NVRAM submitted' "$D/wifi.log")" = 1 ] || { echo 'health repeat wrote NVRAM again'; cat "$D/wifi.log"; exit 1; }
[ "$(wc -l < "$D/mock.log")" = "$calls_after_first" ] || { echo 'health repeat called external commands'; cat "$D/mock.log"; exit 1; }
echo 'health repeat ok'

echo '== existing wlan0 with launcher outside expected service'
launcher_pid=$(cat "$D/launcher.pid")
printf '0::/system.slice/cannon-wifi.service-debug\n' > "$D/proc/$launcher_pid/cgroup"
if common_env >/dev/null; then
  echo 'similar service name unexpectedly accepted'
  exit 1
fi
assert_contains "$D/run/cannon-wifi.state" 'stage=failed'
assert_contains "$D/run/wifi-state" 'mtk_launcher not in cannon-wifi.service cgroup'
[ "$(wc -l < "$D/mock.log")" = "$calls_after_first" ] || { echo 'failed health check called external commands'; exit 1; }
kill_launcher

echo '== stale marker without wlan0'
setup stale; D=$WORK/stale; mkdir -p "$D/run/wifi13-started"; export MOCK_LAUNCHER_READY=1 MOCK_LAUNCHER_STAY=0
if common_env >/dev/null; then echo 'stale unexpectedly succeeded'; exit 1; fi
assert_contains "$D/run/cannon-wifi.state" 'stage=failed'
assert_contains "$D/run/wifi-state" 'failed: stale'
assert_absent "$D/mock.log" 'insmod'
[ -d "$D/run/wifi13-started" ] || { echo 'stale marker was deleted'; exit 1; }

echo '== missing NVRAM'
setup missing; D=$WORK/missing; rm "$D/cannon13/WIFI_NVRAM"; export MOCK_LAUNCHER_READY=1
if common_env >/dev/null; then echo 'missing NVRAM unexpectedly succeeded'; exit 1; fi
assert_contains "$D/run/cannon-wifi.state" 'stage=failed'
assert_absent "$D/mock.log" 'insmod'

echo '== launcher timeout'
setup timeout; D=$WORK/timeout; export MOCK_LAUNCHER_READY=0
if CANNON_LAUNCHER_WAIT=1 common_env >/dev/null; then echo 'timeout unexpectedly succeeded'; exit 1; fi
assert_contains "$D/run/cannon-wifi.state" 'stage=failed'
assert_contains "$D/run/wifi-state" 'launcher timeout'

echo '== NVRAM short write'
setup short; D=$WORK/short; export MOCK_LAUNCHER_READY=1
cat > "$D/bin/fakepython" <<'EOF'
#!/bin/bash
echo 'bytes=15 write=1'
exit 0
EOF
chmod 755 "$D/bin/fakepython"
if TEST_PYTHON="$D/bin/fakepython" common_env >/dev/null; then echo 'short write unexpectedly succeeded'; exit 1; fi
assert_contains "$D/run/cannon-wifi.state" 'stage=failed'
assert_contains "$D/run/wifi-state" 'NVRAM short write'

echo '== half-initialized launcher without wlan0'
setup half; D=$WORK/half; export MOCK_LAUNCHER_READY=1 MOCK_LAUNCHER_STAY=0
mkdir -p "$D/proc/124"; printf 'mtk_launcher\n' > "$D/proc/124/comm"; printf '0::/system.slice/cannon-wifi.service\n' > "$D/proc/124/cgroup"; printf '0:0\n' > "$D/proc/124/status"
if common_env >/dev/null; then echo 'half-initialized unexpectedly succeeded'; exit 1; fi
assert_contains "$D/run/cannon-wifi.state" 'stage=failed'
assert_absent "$D/mock.log" 'insmod'

echo '== launcher exits after init message'
setup exit; D=$WORK/exit; export MOCK_LAUNCHER_READY=1 MOCK_LAUNCHER_STAY=0
if common_env >/dev/null; then echo 'launcher exit unexpectedly succeeded'; exit 1; fi
assert_contains "$D/run/cannon-wifi.state" 'stage=failed'
assert_contains "$D/run/wifi-state" 'post-init runtime check failed: mtk_launcher not running'
[ ! -e "$D/run/wifi13-started" ] || { echo 'marker written despite dead launcher'; exit 1; }

echo '== delayed WMT command device'
setup delayed; D=$WORK/delayed; rm -f "$D/dev/wmtwifi"; export MOCK_LAUNCHER_READY=1 MOCK_LAUNCHER_STAY=1 MOCK_DELAY_WMT=1
common_env >/dev/null
assert_contains "$D/run/cannon-wifi.state" 'stage=ready'
kill_launcher
unset MOCK_DELAY_WMT MOCK_LAUNCHER_STAY

echo '== non-character WMT command path'
setup nonchar; D=$WORK/nonchar; mkdir -p "$D/dev/wmtwifi-dir"; export MOCK_LAUNCHER_READY=1 MOCK_LAUNCHER_STAY=0 TEST_WMTWIFI_DEV="$D/dev/wmtwifi-dir"
if common_env >/dev/null; then echo 'non-char device unexpectedly succeeded'; exit 1; fi
assert_contains "$D/run/cannon-wifi.state" 'stage=failed'
assert_contains "$D/run/wifi-state" 'not a character device'
unset TEST_WMTWIFI_DEV

echo 'wifi-bringup mock tests ok'
