# Cannon microSD

MSDC1 使用 0x11240000、0x11c70000 和 GIC SPI 103。基于原厂引脚与平台时钟映射，尝试使用主线 mt6779-mmc 的控制器配置，4 位总线，限制在 25 MHz 和 3 V。未启用 UHS、SDIO、eMMC。GPIO4 高电平表示检测到卡。MT6360 LDO5 和 LDO3 分别对应卡供电和信号供电，访问由 cannon_charge 在 I²C5 上与充电和闪光灯串行化。

已在空槽确认 mmc0、卡检测中断、两路调压器注册和空闲关电。首次使用未修正的预扫描上电路径时 VMCH 返回 EIO。当前按卡检测决定是否上电，尚未验证插卡后电源就绪、枚举、DMA、读写、拔卡及重新插入。建议先使用无重要数据的卡，只查看内核日志和 lsblk。加载服务不执行分区、格式化或挂载。

## 构建和部署

- 对已有 CONFIG_MMC 关闭的匹配内核构建树，执行 `KDIR=/path/to/linux sd/build-extra.sh /tmp/cannon-sd`。脚本只在临时目录给主线控制器打补丁。
- 完整内核重编时，先对内核源码应用 `patch -p1 < /path/to/repo/sd/prescan.patch`，使用仓库配置构建 MMC、MMC_BLOCK 和 MMC_MTK 模块及其依赖。再运行上述脚本生成充电和卡槽模块。不要混装两组 MMC 模块。
- 覆盖层绑定当前设备树的 phandle，使用不同设备树时需核对时钟、GPIO、中断控制器。先更新 boot 中两份 cannon_charge.ko 和持久模块树的同名模块，确认 guard 已启用。安装配套模块、运行 depmod，安装并启用 cannon-sd.service。该服务仅负责加载模块，不常驻。加载后的覆盖层不可热卸载，回退前先卸载已挂载的卡分区、禁用服务并重启。
