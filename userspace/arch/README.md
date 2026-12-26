# Arch Linux ARM 启动

initramfs 挂载 userdata 的 ext4 文件系统到 `/home`，将其中的 `archroot` 绑定到 `/arch`。目标系统需提供 Arch 或 Arch ARM 的 os-release，安装 `cannon-boot` 为 `/usr/local/sbin/cannon-boot`。

## 模块目录

将 [init 和 usb-init](../ramdisk/) 放到 initramfs 根目录。默认使用系统的 `/usr/lib/modules/$(uname -r)/`。需要保留多套同 release 的模块时，在 initramfs 的 /cannon-version 写入数字编号，提前创建目标目录。init 将 /usr/lib/cannon-<编号>/modules 绑定到该目录。模块树须包含 extra 及 depmod 索引。

将本目录的 load-gauge、save-gauge 安装到 /usr/local/lib/cannon-std/，load-rng 安装为 /usr/local/lib/cannon-rng144/load，保持可执行。加载器读取本次启动的模块树，校验清单放在模块树根目录。在 modules/extra 中执行下列命令。

```sh
sha256sum cannon_gauge.ko > ../gauge.sha256
sha256sum rng-core.ko cannon_trng.ko > ../rng.sha256
```

电量保存配置见[电量计](../../kernel/gauge/)。initramfs 从 /v24 加载 RTC、SoC、GPU 温控与背光，从 /wifi13 加载调频模块并将目录复制到 /cannon13。RTC 驱动仅在系统时间尚未设定时用硬件时钟初始化 UTC。充电模块参数见[供电说明](../../kernel/charge/)。
