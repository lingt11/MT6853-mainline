# MT6853 内存带宽管理

将本目录复制为 Linux 源码的 `drivers/soc/mediatek/cannon-ddr/`，在 `drivers/soc/mediatek/Makefile` 加入以下一行。

```make
obj-$(CONFIG_ARCH_MEDIATEK) += cannon-ddr/
```

驱动内建，适用于本仓库的 Cannon 设备树和 MT6359P。保持 `CONFIG_MTK_DVFSRC=n`，同一控制器只允许一个驱动管理。启动后等待 PMIC 和八个电源域就绪，检查原厂 SPM 接口、启动档位、PMIC 命令表及 VCORE。条件不符时保留启动配置。

显示、GPU、相机、ISP、ISP2、视频解码、视频编码和音频任一电源域上电前请求 4266 MT/s。全部关闭一秒后，将最低请求降至 3200 MT/s。硬件可以根据带宽需求保持更高档位。SPM 联动调节 VCORE，空闲请求 650 mV，活动请求 725 mV。视频会话在检查电压前请求高档，释放资源后撤销请求。驱动不重写 DRAM 训练数据和 PMIC 电压表。

`/sys/module/cannon_ddr/parameters/` 下的 `vcore_uv` 表示最近一次切换时的 PMIC 读数，`rate_mts` 读取 DDR PHY 换算的数据速率，`idle` 表示低带宽请求，`boosts` 和 `drops` 统计两种请求。切换失败时保留最高档请求并设置 `fault`。

寄存器表来自 [MediaTek MT6853 DVFSRC](https://github.com/AOSP-on-Cannon/kernel_xiaomi_cannon/tree/575094594b964272449ad3f33b56359f574426ce/drivers/devfreq/helio-dvfsrc-v3)，频率换算参照[原厂 DRAMC](https://github.com/AOSP-on-Cannon/kernel_xiaomi_cannon/blob/575094594b964272449ad3f33b56359f574426ce/drivers/memory/mediatek/dramc.c) 和 Cannon 的双通道设备树。
