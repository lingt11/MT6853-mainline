#!/bin/bash
# One-shot clean rebuild for the Cannon kernel, in-tree modules and all
# out-of-tree modules.  Run from a workspace that contains codex/work/kernel12
# and codex/work/vendor12 (the same layout as wifi/build.sh).
#
#   tools/rebuild-all.sh
#
# Environment overrides: CODEX_DIR, MODULE_STAGE, WIFI_STAGE, STAGE_DIR.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
codex=${CODEX_DIR:-$(cd "$root/../codex" && pwd)}
K=$codex/work/kernel12
V=$codex/work/vendor12/drivers/misc/mediatek
W=$codex/work/wifi12
B=${STAGE_DIR:-$codex/work/rebuilt28}
STAGE=${MODULE_STAGE:-$codex/work/v41-stage}
WR=${WIFI_STAGE:-$codex/rebuilt13}
E=$STAGE/lib/modules/7.4.0-rc6/extra
test -d "$K" && test -d "$V" || { echo "missing codex/work/kernel12 or vendor12" >&2; exit 1; }
mkdir -p "$B/bat12" "$B/repo" "$B/audio" "$E" "$WR"
cd "$codex"

echo '[1/6] compile DTB and clean kernel'
dtb=$(mktemp)
if [ ! -x "$K/scripts/dtc/dtc" ]; then make -C "$K" ARCH=arm64 LLVM=1 -j"$(nproc)" scripts >/dev/null; fi
"$K/scripts/dtc/dtc" -I dts -O dtb -o "$dtb" "$root/kernel/cannon-linux-v27.dts"
make -C "$K" ARCH=arm64 LLVM=1 clean >/dev/null
cp "$dtb" "$K/cannon-linux.dtb"
rm -f "$dtb"

echo '[2/6] build Image.gz + in-tree modules'
make -C "$K" ARCH=arm64 LLVM=1 -j"$(nproc)" Image.gz modules > "$B/build-kernel.log" 2>&1

echo '[3/6] install in-tree modules'
make -C "$K" ARCH=arm64 LLVM=1 INSTALL_MOD_PATH="$STAGE" modules_install > "$B/build-install.log" 2>&1

echo '[4/6] clean out-of-tree build directories'
for d in backlight soc gauge rtc display charge cpufreq input gpu audio/mfd audio/machine audio/pinmux audio/amp bt; do
  make -s -C "$K" ARCH=arm64 LLVM=1 M="$root/$d" clean >/dev/null 2>&1 || true
done
for m in btif/common connectivity/common connectivity/wlan/adaptor connectivity/wlan/core/gen4m; do
  make -s -C "$K" ARCH=arm64 LLVM=1 M="$V/$m" clean >/dev/null 2>&1 || true
done
for d in emi pmic bind conn wifinode wifion; do
  make -s -C "$K" ARCH=arm64 LLVM=1 M="$W/$d" clean >/dev/null 2>&1 || true
done

echo '[5/6] rebuild out-of-tree modules'
log=$B/build-modules.log
: > "$log"
make -C "$K" ARCH=arm64 LLVM=1 M="$W/pmic" modules >> "$log" 2>&1
cp "$W/pmic/cannon_battery.ko" "$W/pmic/Module.symvers" "$B/bat12/"
sym=$B/bat12/Module.symvers
for d in backlight soc gauge rtc display charge cpufreq; do
  make -C "$K" ARCH=arm64 LLVM=1 M="$root/$d" modules KBUILD_EXTRA_SYMBOLS="$sym" >> "$log" 2>&1
  cp "$root/$d/"*.ko "$B/repo/"
done
bash "$root/input/build-modules.sh" "$K" >> "$log" 2>&1
cp "$root/input/"*.ko "$B/repo/"
bash "$root/gpu/build-modules.sh" "$K" >> "$log" 2>&1
cp "$root/gpu/"*.ko "$B/repo/"
bash "$root/audio/build-modules.sh" "$K" "$B/audio" >> "$log" 2>&1
bash "$root/wifi/build.sh" > "$B/build-wifi.log" 2>&1
for d in bind conn wifinode wifion; do
  extra=()
  if [ "$d" = wifion ]; then extra+=(KBUILD_EXTRA_SYMBOLS="$V/connectivity/common/Module.symvers"); fi
  make -C "$K" ARCH=arm64 LLVM=1 M="$W/$d" modules "${extra[@]}" >> "$log" 2>&1
done
# Kernel top-level Module.symvers is used automatically for in-tree bluetooth
# symbols; do not add the possibly stale net/bluetooth/Module.symvers.
make -C "$K" ARCH=arm64 LLVM=1 M="$root/bt" modules KBUILD_EXTRA_SYMBOLS="$V/connectivity/common/Module.symvers" >> "$log" 2>&1
cp "$V/btif/common/btif.ko" "$W/pmic/cannon_battery.ko" "$W/bind/cannon_btif_bind.ko" "$W/conn/cannon_conn.ko" "$W/emi/cannon_emi.ko" "$W/wifinode/cannon_wifinode.ko" "$W/wifion/cannon_wifion.ko" "$V/connectivity/common/wmt_drv.ko" "$V/connectivity/wlan/adaptor/wmt_chrdev_wifi.ko" "$V/connectivity/wlan/core/gen4m/wlan_drv_gen4m.ko" "$WR/"

echo '[6/6] sync staging trees'
for m in bind bl charge cpufreq gauge gpu_temp keys power rtc soc touch; do cp "$B/repo/cannon_$m.ko" "$E/"; done
cp "$B/audio/"*.ko "$E/"
cp "$W/pmic/cannon_battery.ko" "$E/"
cp "$V/btif/common/btif.ko" "$E/"
cp "$W/bind/cannon_btif_bind.ko" "$E/"
cp "$W/conn/cannon_conn.ko" "$E/"
cp "$W/emi/cannon_emi.ko" "$E/"
cp "$W/wifinode/cannon_wifinode.ko" "$E/"
cp "$W/wifion/cannon_wifion.ko" "$E/"
cp "$V/connectivity/common/wmt_drv.ko" "$E/"
cp "$V/connectivity/wlan/adaptor/wmt_chrdev_wifi.ko" "$E/"
cp "$V/connectivity/wlan/core/gen4m/wlan_drv_gen4m.ko" "$E/"
cp "$root/bt/stp_chrdev_bt.ko" "$E/"
depmod -a -b "$STAGE" 7.4.0-rc6
cp "$K/cannon-linux.dtb" "$root/kernel/cannon-linux.dtb"
echo 'done: kernel Image.gz + staging/ramdisk module trees updated'
