# cannon-support

Cannon MT6853（Redmi Note 9 5G）Arch Linux ARM 用户态支持包。

## 已完成适配

- **Wi-Fi**：WMT 加载、NVRAM 单次提交、固定 MAC 和 wlan0 就绪；失败可见，不把残留标记当成功。
- **音频**：声卡模块加载、目标 PCM 校验，以及 UCM2 HiFi/Speaker 路由。
- **USB 音频桥**：按本机配置的桌面用户运行，输出到固定 Speaker sink。
- **电源与存储**：zram 3 GiB LZ4、优先级 150；有界启动校时；USB IRQ 仅降低 `uclamp.min`。
- **辅助工具**：RTC 读取、固定 MAC 配置、只读部署预检。

## 包含

- `/usr/lib/cannon/`：`wifi-bringup`、`cannon-audio`、`usb-audio-bridge`、`zram`、`mac`、`clock`、`usb-irq`、`cannon-preflight`、`cannon-init.sh`
- `/usr/lib/systemd/system/`：`cannon-wifi`、`cannon-audio`、`cannon-zram`、`usb-audio-bridge`、`cannon-usb-irq`、`cannon-init`
- `/etc/cannon/usb-audio-bridge.conf`、WirePlumber UCM 规则、systemd drop-in、UCM2 配置

## 不包含

启动镜像、initramfs、内核模块/固件、`load-gauge`/`load-rng`、`/usr/lib/cannon-<版本>`、`/etc/wifi-mac`、NVRAM 和连接凭据。

## 依赖

运行：`alsa-lib`、`alsa-ucm-conf`、`bash`、`coreutils`、`curl`、`gawk`、`iproute2`、`kmod`、`pipewire`、`python`、`systemd`、`util-linux`、`wireplumber`。

可选：`networkmanager`、`bluez`、`upower`。

## 构建与安装

```sh
cd cannon-support
makepkg --verifysource
makepkg -f
```

`files/` 是源码，`make-source.sh` 生成源码归档，`PKGBUILD` 用其 SHA256 校验。包不会自动刷 boot、改 initramfs、停 SSH、重启或覆盖网络配置。安装前运行 `cannon-preflight` 并备份旧文件。当前手机运行文件为手工部署，`cannon-support` 尚未通过 pacman 安装。

源码归档名随 `pkgver` 更新。归档统一目录和文件权限，保留可执行位。修改 `files/` 或 `pkgver` 后，先运行 `./make-source.sh`，将输出的 SHA256 更新至 `PKGBUILD` 的 `sha256sums`，再运行 `makepkg -f`。

> 已提交的 pkgrel=2 二进制不含本次 Wi-Fi 就绪检查修复。用上面的命令构建 pkgrel=3，不要把旧包当成新包安装。
