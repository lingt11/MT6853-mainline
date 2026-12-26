#!/usr/bin/env bash
# Build-only. Never writes a phone, root filesystem, or original boot image.
set -euo pipefail
repo=$(cd -- "$(dirname -- "$0")/.." && pwd)
mode=${1:-}
src=$(realpath -- "${2:?传入 Linux 源码目录}")
out_arg=${3:?传入独立输出目录}
mkdir -p -- "$out_arg"
out=$(realpath -- "$out_arg")
test "$out" != "$src"
expected=292ac9b693fa0ccb541abb54c60a8507507ce364
makek() { make -C "$src" O="$out" ARCH=arm64 LLVM=1 LOCALVERSION= "$@"; }
base_dts="$repo/kernel/cannon-kbase-cold.dts"
camera_dts=("$repo/camera/cam-pm.dtsi" "$repo/camera/rx/pm-test.dtsi" "$repo/camera/camsv.dtsi" "$repo/camera/cam-smi.dtsi" "$repo/camera/rx/map-test.dtsi")
dts="$out/cannon-kbase-cold-camera.dts"
make_camera_dts() { cat -- "$base_dts" "${camera_dts[@]}" > "$dts"; }
dtc="$out/scripts/dtc/dtc"
case "$mode" in
build)
    [ "$(git -C "$src" rev-parse HEAD)" = "$expected" ] || { echo "需要 Linux $expected" >&2; exit 2; }
    [ -z "$(git -C "$src" status --porcelain)" ] || { echo "请用干净、单独的内核源码树" >&2; exit 2; }
    [ ! -e "$out/.config" ] || { echo "请用没有 .config 的新输出目录" >&2; exit 2; }
    for p in kernel/cannon.patch camera/camsv.patch camera/cam-pm.patch camera/cam-smi.patch kernel/cannon-kbase-linux.patch kernel/cannon-kbase-vma-fix.patch kernel/cannon-kbase-compat.patch; do
        git -C "$src" apply --check "$repo/$p"
        git -C "$src" apply "$repo/$p"
    done
    ( cd "$out" && "$src/scripts/kconfig/merge_config.sh" -m "$repo/kernel/cannon.config" "$repo/camera/media.config" )
    "$src/scripts/config" --file "$out/.config" --disable SUSPEND --disable HIBERNATION \
        --enable MALI_CANNON_COMPILE_LAB --enable MALI_CANNON_COMPILE_LAB_DMA_FENCE \
        --enable MALI_CANNON_COLD_TEST
    makek olddefconfig scripts_dtc
    for key in OF_OVERLAY MODULES MALI_CANNON_COMPILE_LAB MALI_CANNON_COLD_TEST; do
        grep -qx "CONFIG_$key=y" "$out/.config" || { echo "缺少 CONFIG_$key" >&2; exit 2; }
    done
    make_camera_dts
    "$dtc" -@ -I dts -O dtb -o "$out/cannon-linux.dtb" "$dts"
    makek -j"${JOBS:-4}" Image modules
    test -s "$out/Module.symvers"
    work="$out/cannon-kbase-modules"
    mkdir -- "$work"
    cp -- "$repo/gpu/"{Makefile,gpu.dtso,cannon_power.c,cannon_bind.c,cannon_kbase_cold_board.h,cannon_kbase_provider_stage.h} "$work/"
    "$dtc" -I dts -O dtb -o "$work/gpu.dtbo" "$work/gpu.dtso"
    ( cd "$work"; xxd -i gpu.dtbo | sed '1s/^/static const __aligned(8) /' >gpu.inc )
    makek M="$work" modules
    echo "内核：$out/arch/arm64/boot/Image"
    echo "模块：$work/{cannon_power,cannon_bind}.ko"
    echo "请用同一输出目录重编 cannon_battery.ko、其他外置模块及打包 initramfs。"
    ;;
initrd)
    initrd=$(realpath -- "${4:?传入重新打包好的原格式 initramfs 文件}")
    grep -qx CONFIG_MALI_CANNON_COLD_TEST=y "$out/.config"
    make_camera_dts
    test -s "$out/Module.symvers"
    python3 - "$dts" "$initrd" "$out/cannon-kbase-with-initrd.dts" <<'PY'
import pathlib,re,sys
d,i,o=map(pathlib.Path,sys.argv[1:])
size=i.stat().st_size
src=d.read_text()
m=re.search(r"linux,initrd-start = <0 (0x[0-9a-f]+)>;",src)
assert m and 0 < size <= 64 * 1024 * 1024, "invalid initramfs length"
end=int(m.group(1),16)+size
text,n=re.subn(r"linux,initrd-end = <0 0x[0-9a-f]+>;",f"linux,initrd-end = <0 0x{end:x}>;",src)
assert n==1
o.write_text(text)
PY
    "$dtc" -@ -I dts -O dtb -o "$out/cannon-linux.dtb" "$out/cannon-kbase-with-initrd.dts"
    # head.S embeds the DTB; force the existing head object to be regenerated
    # even if this Kbuild does not track the incbin file as a dependency.
    rm -f -- "$out/arch/arm64/kernel/head.o"
    makek -j"${JOBS:-4}" Image
    echo "Image 已嵌入新 initrd 范围；在打包器中仍须同步镜像头长度。"
    ;;
*) echo "用法：$0 {build|initrd} LINUX_SRC BUILD_OUT [INITRAMFS]" >&2; exit 2;;
esac
