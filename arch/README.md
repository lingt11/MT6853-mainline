# Arch 配套文件

当前生成版本由 `arch/version` 决定，仓库中保存的是 **#147** 可检查输出。版本号不是根据 `uname -r` 推断：`#146` 和 `#147` 都使用 `7.4.0-rc6`，必须使用明确版本变量。

## 生成与归档

```sh
cd repo
arch/render.sh          # 使用 arch/version（当前 147）
arch/render.sh 148      # 生成下一个版本；会更新 version、modules.patch、load-gauge、load-rng
git diff -- arch/
```

- `arch/modules.patch.in`、`arch/load-gauge.in`、`arch/load-rng.in` 是模板。
- `arch/modules.patch`、`arch/load-gauge`、`arch/load-rng` 是当前版本的生成输出，必须一起提交。
- 不要把历史文档、旧镜像依赖或无关的 Ubuntu/Alpine 回退逻辑做全局 145/146 替换。

## #147 Arch 启动文件

实际 #147 boot 镜像的 Arch 分支使用 `/arch/usr/lib/cannon-147`，并绑定以下三项：

```text
/arch/usr/lib/cannon-147/modules        -> /arch/usr/lib/modules/7.4.0-rc6
/arch/usr/lib/cannon-147/load-gauge     -> /arch/usr/local/lib/cannon-std/load-gauge
/arch/usr/lib/cannon-147/load-rng       -> /arch/usr/local/lib/cannon-rng144/load
```

根文件系统需要提前存在 `/usr/lib/cannon-147/modules/`（含 `kernel/extra/modules.dep`）、`load-gauge`、`load-rng`、`gauge.sha256`、`rng.sha256`。真实镜像还包含 `cannon-usb-irq.service` 和 `usb-irq`；当前 `usb-irq` 已迁到无版本的 `/usr/lib/cannon/usb-irq`。

```sh
# 在 #147 模块树中生成校验文件
cd /usr/lib/cannon-147/modules/extra
sha256sum cannon_gauge.ko > ../../gauge.sha256
sha256sum rng-core.ko cannon_trng.ko > ../../rng.sha256
```

`load-gauge` 和 `load-rng` 仍引用 `/usr/lib/cannon-147/modules/extra`，因此版本化模块目录不能删除。旧 `/usr/lib/cannon-146` 和 `/usr/local/lib/cannon-145` 是回退材料，保留。

## 根文件系统部署文件

- `arch/cannon-boot`：当前 rootfs 的 `/usr/local/sbin/cannon-boot` 源文件（由 init `switch_root` 执行）。早期 RTC、充电模块和 USB ACM 恢复逻辑在此；initramfs 不覆盖这个文件。
- `arch/clock`：RTC 早期读取/校准辅助程序；建议安装到 `/usr/lib/cannon/clock`。`cannon-boot` 的 `clock boot` 应在 systemd 之前执行，不能等网络校时后再运行。
- `arch/mac`：固定 MAC 配置辅助程序；建议安装到 `/usr/lib/cannon/mac`。`cannon-wifi.service` 的 `ExecStartPre` 和 `wifi-bringup` 的 `pre-up` 使用该路径。
- `arch/usb-irq`：USB IRQ 线程调频工具；安装到 `/usr/lib/cannon/usb-irq`，由 `arch/cannon-usb-irq.service` 调用。只改目标线程的 `uclamp.min` 为 0，保留 `uclamp.max`、调度策略和优先级；已为 0 时幂等退出。
- `/cannon13` 会在启动时由 initramfs 的 `/wifi13` 覆盖；不要把唯一一份 `mac` 或私钥/校准文件只放在 `/cannon13`。

## 从源码到可用部署

1. 准备 Linux 7.4-rc6 源码、`kernel/cannon.patch`、`kernel/cannon.config`，按 `ARCH=arm64 LLVM=1` 构建内核和树内模块；Rust 需要 `rustc` 1.100、`bindgen` 0.73.2 和 `rust-src`。
2. 准备厂商 Wi-Fi 源码及本仓库 `wifi/port.patch`、`wifi/retry.patch`、`wifi/netdev.patch`、`wifi/ht24.patch`、`wifi/utc-ready.patch`，构建外置模块。厂商驱动、私有固件、完整根文件系统和设备私有校准数据不在公开仓库内。
3. 按 `audio/`、`charge/`、`gauge/` 等目录的 Makefile 构建外置模块；修改配置后必须 clean 重编全部树内/外置模块。
4. 将当前版本的模块树和加载脚本放入根文件系统 `/usr/lib/cannon-<version>/`，生成 `gauge.sha256`/`rng.sha256`；把 `arch/load-gauge`、`arch/load-rng` 复制进去并以 755 权限保存。
5. 安装用户态支持包（见 `cannon-support/`）。对 `#147`，把 `arch/cannon-boot`、`arch/clock`、`arch/mac`、`arch/usb-irq` 与包内单位/配置部署到 rootfs；保留旧 `/usr/local/...` 文件和旧模块目录以便回退。
6. 应用 `arch/modules.patch` 到仓库 `ramdisk/init`，重新打包 initramfs；这需要同步更新 boot 镜像头 ramdisk 长度和设备树 `linux,initrd-end`（见仓库 README 的 ramdisk 段）。仅在需要改变启动镜像时执行，保留已验证的旧 boot。

**增量构建说明**：当前 `tune147/pack147.py` 以已验证的 #146 boot 镜像为基底替换内核/ramdisk/init 块。这是基于 #146 的增量打包，不是从零开始的完整 boot/分区镜像构建；从零需要 bootloader、分区和私有根文件系统，不在本仓库。

## 校验

```sh
# 在仓库根目录对 ramdisk/init 应用补丁并检查 Arch 段
patch -p1 --dry-run < arch/modules.patch
# 应出现 /arch/usr/lib/cannon-147、modules147/gauge147/rng147
```

实机 #147 的 init 与 `ramdisk/init + arch/modules.patch` 在 Arch/Ubuntu/Alpine 相关段落对齐；`pack147.py` 的镜像验证仍需配合私人 boot 回退镜像进行。
