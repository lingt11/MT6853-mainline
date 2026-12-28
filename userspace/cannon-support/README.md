# cannon-support

Arch Linux ARM 的 Cannon 设备支持包。运行文件以 [files](files/) 为准，依赖和安装清单见 [PKGBUILD](PKGBUILD)。

在本目录以普通用户构建。修改 files 后先更新 PKGBUILD 中的 sha256sums，再执行 makepkg。

```sh
sh make-source.sh
makepkg
```

按需启用 cannon-zram 和 usb-audio-bridge 服务。系统中 /etc/systemd/system 的同名单元优先于包内文件。

- Wi-Fi 由 wlan_drv_gen4m 自动启动。需要配套的 [WMT 补丁](../../kernel/wifi/bringup.patch)、WMT_SOC.cfg 和 SOC2.0 3c_1 原厂固件。升级时停用旧的 cannon-wifi.service 并移除蓝牙对它的依赖。蓝牙应在 systemd-modules-load.service 之后启动，检查 `/dev/stpwmt` 和 `/sys/module/wlan_drv_gen4m/parameters/power_error` 是否存在，无需等待启动器日志。将原 /cannon13/WIFI_NVRAM 的本机校准数据安装到 /usr/lib/firmware/cannon/WIFI_NVRAM。可选 /etc/wifi-mac 作为模块参数传入，优先于 wifi.cfg。连接管理交给 NetworkManager。
- 音频依赖[声卡和功放](../../kernel/audio/machine/)、ALSA UCM2、PipeWire 和 WirePlumber。USB 桥接使用 /etc/cannon/usb-audio-bridge.conf 中的桌面用户配置。
- zram 使用 3 GiB、LZ4 和优先级 150。联网校时交给系统时间服务。

[开机加载列表](files/usr/lib/modules-load.d/cannon.conf) 面向完整模块树。缺少可选硬件时在 /etc/modules-load.d/ 放置同名文件并删去对应行。声卡、传感器、红外和 microSD 的依赖顺序由模块声明，更新后运行 depmod。升级时停用原独立音频加载、USB IRQ 和 SD 服务，移除重复的模块加载列表。USB 中断线程参数由 [MTU3 驱动](../../kernel/usb-irq.patch)设置。

内核模块、initramfs、私有固件与校准文件独立部署。
