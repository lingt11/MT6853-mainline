# Cannon microSD

MSDC1 支持 4 位 microSD 总线，最高 25 MHz、3 V。不支持 UHS、SDIO 和 eMMC。卡和信号供电由 `cannon_charge` 管理。

控制器按卡检测状态决定是否上电。加载服务只注册设备，数据分区的挂载由系统管理。

## 构建和部署

- 对已有 CONFIG_MMC 关闭的匹配内核构建树，执行 `KDIR=/path/to/linux kernel/sd/build-extra.sh /tmp/cannon-sd`。脚本只在临时目录给主线控制器打补丁。
- 完整内核重编时，先对内核源码应用 `patch -p1 < /path/to/repo/kernel/sd/prescan.patch`，使用仓库配置构建 MMC、MMC_BLOCK 和 MMC_MTK 模块及其依赖。再运行上述脚本生成充电和卡槽模块。不要混装两组 MMC 模块。
- 覆盖层绑定当前设备树的 phandle，使用不同设备树时需核对时钟、GPIO、中断控制器。先更新 boot 中两份 cannon_charge.ko 和持久模块树的同名模块，确认 guard 已启用。安装配套模块并运行 depmod。modprobe cannon-sd 自动加载 mmc_block 和 mtk-sd，供电接口要求 guard 已启用。加载后的覆盖层不可热卸载。
