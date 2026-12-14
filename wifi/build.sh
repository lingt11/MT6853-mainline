#!/bin/bash
set -eu
src=$(cd "$(dirname "$0")" && pwd)
# Run from a build directory containing work/kernel12 and patched work/vendor12.
git -C work/vendor12 apply --reverse --check "$src/port.patch"
git -C work/vendor12 apply --reverse --check "$src/retry.patch"
mkdir -p work/wifi12 rebuilt13
for n in emi pmic; do
  mkdir -p "work/wifi12/$n"
  cp "$src/$n/Makefile" "$src/$n"/cannon_*.c "work/wifi12/$n/"
done
g=$PWD/work/vendor12/drivers/misc/mediatek/connectivity/wlan/core/gen4m
d=$PWD/work/vendor12/drivers/misc/mediatek
make -s -C work/kernel12 M="$d/btif/common" ARCH=arm64 LLVM=1 modules
deps="$d/btif/common/Module.symvers"
for n in emi pmic; do
  make -s -C work/kernel12 M="$PWD/work/wifi12/$n" ARCH=arm64 LLVM=1 modules
  deps="$deps $PWD/work/wifi12/$n/Module.symvers"
done
for m in common wlan/adaptor; do
make -k -j10 -Otarget -C work/kernel12 M="$d/connectivity/$m" ARCH=arm64 LLVM=1 CONFIG_MTK_COMBO=m CONFIG_MTK_PLATFORM=mt6853 CONFIG_MTK_COMBO_CHIP='"CONSYS_6853"' CONFIG_MTK_COMBO_WIFI=m CONFIG_MTK_PMIC_CHIP_MT6359P=y TARGET_BUILD_VARIANT=user ADAPTOR_OPTS=CONNAC2X2 CONFIG_MTK_BTIF=y KCFLAGS="-DCONFIG_MTK_PMIC_CHIP_MT6359P=1 -DCONFIG_MTK_BTIF=1 -DCONFIG_MTK_COMBO_CHIP_CONSYS_6853=1 -I$PWD/work/vendor12/include -I$d/include/mt-plat/mt6853/include -I$d/pmic/include/mt6359p -I$d/btif/common/inc -I$d/include/mt-plat -I$d/connectivity/common -I$d/connectivity/common/common_main/include -I$d/connectivity/common/common_main/linux/include -Wno-error=missing-prototypes -Wno-error=implicit-fallthrough" modules KBUILD_EXTRA_SYMBOLS="$deps" >work/wifi12/${m##*/}.log 2>&1
deps="$deps $d/connectivity/$m/Module.symvers"
done
make -k -j10 -Otarget -C work/kernel12 M="$g" ARCH=arm64 LLVM=1 CONFIG_MTK_SUPPORT_OS=linux CONFIG_MTK_PLATFORM=mt6853 CONFIG_MTK_COMBO_WIFI=m MTK_ANDROID_WMT=y MTK_ANDROID_EMI=y MTK_COMBO_CHIP=CONNAC2X2 CONFIG_MTK_COMBO_WIFI_HIF=axi WIFI_IP_SET=3 modules KBUILD_EXTRA_SYMBOLS="$deps" >work/wifi12/port.log 2>&1

for n in bind conn wifinode wifion; do
  dest=$PWD/work/wifi12/$n
  mkdir -p "$dest"
  cp "$src/$n/"* "$dest/"
  make -s -C work/kernel12 M="$dest" ARCH=arm64 LLVM=1 modules KBUILD_EXTRA_SYMBOLS="$deps"
done
cp "$g/wlan_drv_gen4m.ko" "$d/connectivity/wlan/adaptor/wmt_chrdev_wifi.ko" "$d/connectivity/common/wmt_drv.ko" "$d/btif/common/btif.ko" work/wifi12/{emi,pmic,bind,conn,wifinode,wifion}/cannon_*.ko rebuilt13/
sha256sum rebuilt13/*.ko
