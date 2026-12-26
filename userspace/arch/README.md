# Arch Linux ARM 启动

initramfs 挂载 userdata 的 ext4 文件系统到 `/home`，将其中的 `archroot` 绑定到 `/arch`。目标系统需提供 Arch 或 Arch ARM 的 os-release，安装 `cannon-boot` 为 `/usr/local/sbin/cannon-boot`。

## 生成启动文件

在仓库根目录执行。构建目录中预先放置完整的 initramfs 文件，`RAMDISK_DIR` 指向其根目录。

```sh
sh userspace/arch/render.sh
cp userspace/ramdisk/init userspace/ramdisk/usb-init "$RAMDISK_DIR/"
patch "$RAMDISK_DIR/init" < userspace/arch/modules.patch
```

[version](version) 指定模块目录编号，和内核 release 分开管理。可向 render.sh 传入数字以同时更新编号、modules.patch、load-gauge 和 load-rng。更换内核 release 时同步修改 modules.patch.in 的目标目录。

## 持久模块树

在根文件系统的 `/usr/lib/cannon-<编号>/` 放置 modules、load-gauge 和 load-rng。modules 包含内核模块树、extra 和 depmod 生成的索引。在 modules/extra 中生成加载清单。

```sh
sha256sum cannon_gauge.ko > ../../gauge.sha256
sha256sum rng-core.ko cannon_trng.ko > ../../rng.sha256
```

提前创建绑定目标 `/usr/lib/modules/7.4.0-rc6`、`/usr/local/lib/cannon-std/load-gauge` 和 `/usr/local/lib/cannon-rng144/load`。电量保存配置见[电量计](../../kernel/gauge/)。启用 NTSYNC 模块时将 cannon-ntsync.conf 放到 /etc/modules-load.d/。

启动阶段从 /v24 加载 RTC、SoC、GPU 温控与背光模块，从 /wifi13 加载调频模块并将目录复制到系统的 /cannon13。RTC 工具由 [cannon-support](../cannon-support/) 安装。充电模块参数见[供电说明](../../kernel/charge/)。
