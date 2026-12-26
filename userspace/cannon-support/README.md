# cannon-support

Arch Linux ARM 的 Cannon 设备支持包。运行文件以 [files](files/) 为准，依赖和安装清单见 [PKGBUILD](PKGBUILD)。

在本目录以普通用户构建。修改 files 后先更新 PKGBUILD 中的 sha256sums，再执行 makepkg。

```sh
sh make-source.sh
makepkg
```

按需启用 cannon-wifi、cannon-audio、cannon-zram、cannon-usb-irq 和 usb-audio-bridge 服务。系统中 /etc/systemd/system 的同名单元优先于包内文件。

- Wi-Fi 需要 WMT、原厂 NVRAM 和本机 MAC 配置。连接管理交给 NetworkManager。
- 音频依赖[声卡和功放](../../kernel/audio/machine/)、ALSA UCM2、PipeWire 和 WirePlumber。USB 桥接使用 /etc/cannon/usb-audio-bridge.conf 中的桌面用户配置。
- zram 使用 3 GiB、LZ4 和优先级 150。clock 在 systemd 启动前读取 RTC，联网校时交给系统时间服务。

内核模块、initramfs、私有固件与校准文件独立部署。
