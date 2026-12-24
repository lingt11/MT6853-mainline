# Arch 配套文件

当前生成版本由 `arch/version` 决定，仓库中保存的是当前版本的可检查输出。版本不能根据 `uname -r` 推断，必须使用明确版本变量。

## 生成与归档

```sh
cd repo
arch/render.sh          # 按 arch/version 生成
arch/render.sh <版本号> # 生成新版本
git diff -- arch/
```

- `arch/modules.patch.in`、`arch/load-gauge.in`、`arch/load-rng.in` 是模板。
- `arch/modules.patch`、`arch/load-gauge`、`arch/load-rng` 是当前版本的生成输出，必须一起提交。
- 不要对历史文档或旧镜像依赖做全局版本替换。

## Arch 启动文件

当前 Arch 启动分支使用 `/arch/usr/lib/cannon-<版本>`，并绑定：

```text
/arch/usr/lib/cannon-<版本>/modules      -> /arch/usr/lib/modules/<内核 release>
/arch/usr/lib/cannon-<版本>/load-gauge   -> /arch/usr/local/lib/cannon-std/load-gauge
/arch/usr/lib/cannon-<版本>/load-rng     -> /arch/usr/local/lib/cannon-rng144/load
```

根文件系统需要提前存在 `/usr/lib/cannon-<版本>/modules/`（含 `kernel/extra/modules.dep`）、`load-gauge`、`load-rng`、`gauge.sha256`、`rng.sha256`。`usb-irq` 使用无版本路径 `/usr/lib/cannon/usb-irq`。

```sh
cd /usr/lib/cannon-<版本>/modules/extra
sha256sum cannon_gauge.ko > ../../gauge.sha256
sha256sum rng-core.ko cannon_trng.ko > ../../rng.sha256
```

`load-gauge` 和 `load-rng` 仍引用 `/usr/lib/cannon-<版本>/modules/extra`，因此版本化模块目录不能删除。旧版本模块目录和旧 `/usr/local/lib/cannon-*` 按回退需要保留。

## 根文件系统部署文件

- `arch/cannon-boot`：当前 rootfs 的 `/usr/local/sbin/cannon-boot` 源文件（由 init `switch_root` 执行）；早期 RTC、充电模块和 USB ACM 恢复逻辑在此，initramfs 不覆盖。
- `arch/clock`：RTC 早期读取/校准辅助程序；安装到 `/usr/lib/cannon/clock`。`cannon-boot` 的 `clock boot` 必须在 systemd 之前执行。
- `arch/mac`：固定 MAC 配置辅助程序；安装到 `/usr/lib/cannon/mac`。`cannon-wifi.service` 和 `wifi-bringup` 使用该路径。
- `arch/usb-irq`：USB IRQ 线程调频工具；安装到 `/usr/lib/cannon/usb-irq`，由 `arch/cannon-usb-irq.service` 调用。只改目标线程的 `uclamp.min`，保留 `uclamp.max`、调度策略和优先级；已为 0 时幂等退出。
- `/cannon13` 会在启动时由 initramfs 的 `/wifi13` 覆盖；不要把唯一一份 `mac` 或私有校准文件只放在 `/cannon13`。

## 从源码到可用部署

1. 准备对应主线内核源码、`kernel/cannon.patch`、`kernel/cannon.config`，按 ARM64、LLVM 构建内核和树内模块；Rust/Binder 工具链按内核源码要求准备。
2. 准备厂商 Wi‑Fi 源码及 `wifi/` 中补丁，构建外置模块；厂商驱动、私有固件、完整根文件系统和设备私有校准数据不在公开仓库内。
3. 按 `audio/`、`charge/`、`gauge/` 等目录 Makefile 构建外置模块；修改配置后 clean 重编全部模块。
4. 将对应版本的模块树和加载脚本放入根文件系统 `/usr/lib/cannon-<版本>/`，生成校验文件；把 `arch/load-gauge`、`arch/load-rng` 复制进去并保持可执行。
5. 部署 `arch/cannon-boot`、`arch/clock`、`arch/mac`、`arch/usb-irq` 和 `cannon-support/` 中的用户态文件；保留旧 `/usr/local/...` 文件和旧模块目录以便回退。
6. 应用 `arch/modules.patch` 到 `ramdisk/init`，重新打包 initramfs；同步 boot 镜像头 `ramdisk_size` 和 DTB 的 `linux,initrd-end`。只改启动镜像时保留已验证的旧 boot。

**增量构建说明**：现有打包脚本以已验证的上一版 boot 镜像为基底替换内核/ramdisk/init 块，不是从零开始的完整 boot/分区镜像构建；从零需要 bootloader、分区和私有根文件系统，不在本仓库。

## 校验

```sh
patch -p1 --dry-run < arch/modules.patch
# 应出现 /arch/usr/lib/cannon-<版本>、对应的 modules/gauge/rng 失败标签
```

当前 initramfs 只从 userdata 的 `/home/archroot` 启动 Arch。旧 Ubuntu 镜像、旧根分区和 Alpine 不再作为回退；也不再响应 `ubuntu.do-install` 写盘标记。Arch 根目录不可用时，保留 USB ACM 上的启动诊断。实际换用新镜像前保留经过验证的旧 boot 和与其匹配的模块。

## 内核同步和镜像检查

启用 CONFIG_NTSYNC=m 时，将匹配当前内核的 drivers/misc/ntsync.ko 安装到目标系统的模块树，运行 depmod 后将 arch/cannon-ntsync.conf 安装到 /etc/modules-load.d/。若模块目录由绑定挂载提供，需写入持久化源目录。加载后检查 /dev/ntsync。Wine 或 Proton 是否使用该接口取决于运行时。

打包 Cannon 传统 boot 镜像后，使用本次构建的两个模块核对 ramdisk，防止开机时旧副本覆盖已更新的模块。此命令只读取文件。

```sh
python3 arch/check-boot-modules.py boot.img cannon_charge.ko cannon-dual-id.ko
```

在线替换电量模块会使已运行的 Droidloom 仍引用旧 sysfs 属性。若宿主电量正常但 Android 报 battery none，先确认宿主属性可读，再重启容器以重新绑定属性。
