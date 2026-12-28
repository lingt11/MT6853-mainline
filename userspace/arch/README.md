# Arch Linux ARM 启动

initramfs 挂载 userdata 的 ext4 文件系统到 `/home`，将其中的 `archroot` 绑定到 `/arch`。目标系统需提供 Arch 或 Arch ARM 的 os-release，安装 `cannon-boot` 为 `/usr/local/sbin/cannon-boot`。

## 模块目录

将 [init 和 usb-init](../ramdisk/) 放到 initramfs 根目录。默认使用系统的 `/usr/lib/modules/$(uname -r)/`。需要保留多套同 release 的模块时，在 initramfs 的 /cannon-version 写入数字编号，提前创建目标目录。init 将 /usr/lib/cannon-<编号>/modules 绑定到该目录。模块树须包含 extra 及 depmod 索引。

将本目录的 load-gauge、save-gauge 安装到 /usr/local/lib/cannon-std/，load-rng 安装为 /usr/local/lib/cannon-rng144/load，保持可执行。加载器读取本次启动的模块树，校验清单放在模块树根目录。在 modules/extra 中执行下列命令。

```sh
sha256sum cannon_gauge.ko > ../gauge.sha256
sha256sum rng-core.ko cannon_trng.ko > ../rng.sha256
```

[电量保存](../../kernel/gauge/)和[供电策略](../../kernel/charge/)需与启动环境中的驱动配套。RTC 使用 UTC。

启动镜像需包含板级设备树和配套的 cannon_battery、cannon_bind、cannon_keys、cannon_touch、cannon_rtc、cannon_bl。MFG 驱动包含首次上电序列。CPU 调频、温控、充电和随机数使用系统模块树，更新模块后执行 depmod。cannon-boot 在 systemd 启动前写入 /run/modprobe.d 的板级策略，保留随机数质量上限和原有充电供电选择。

使用编号目录时可同时放置 cannon-boot、wifi-bringup、load-gauge、load-rng、cannon.conf、cannon-fm.service 和 cannon-gnss.service。对应挂载目标必须预先存在。GNSS 使用 /opt/cannon-gnss/nmea.py。
