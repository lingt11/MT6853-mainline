# MT6853 内存带宽管理

将本目录复制为 Linux 源码的 `drivers/soc/mediatek/cannon-ddr/`，在 `drivers/soc/mediatek/Makefile` 加入以下一行。

```make
obj-$(CONFIG_ARCH_MEDIATEK) += cannon-ddr/
```

驱动内建，适用于本仓库的 Cannon 设备树和 MT6359P。开启 `CONFIG_INTERCONNECT=y`，保持 `CONFIG_MTK_DVFSRC=n`，同一控制器只允许一个驱动管理。启动后等待 PMIC 和八个电源域就绪，检查原厂 SPM 接口、启动档位、PMIC 命令表及 VCORE。条件不符时保留启动配置。

设备树的 `memory-interconnect` 提供 ICC 路径，`memory-votes` 按 GPU、显示、相机、ISP、ISP2、解码、编码、音频和视频会话的顺序连接到 DRAM。固件使用两档带宽下限，驱动以最小非零峰值请求表示活跃。ICC 汇总中的 1 kB/s 是投票标记，不能用于估计吞吐量。

显示、GPU、相机、ISP、ISP2、视频解码、视频编码和音频任一电源域上电前请求 4266 MT/s。全部关闭一秒后，将最低请求降至 3200 MT/s。硬件可以根据带宽需求保持更高档位。SPM 联动调节 VCORE，空闲请求 650 mV，活动请求 725 mV。视频会话在检查电压前请求高档，释放资源后撤销请求。驱动不重写 DRAM 训练数据和 PMIC 电压表。

寄存器表来自 [MediaTek MT6853 DVFSRC](https://github.com/AOSP-on-Cannon/kernel_xiaomi_cannon/tree/575094594b964272449ad3f33b56359f574426ce/drivers/devfreq/helio-dvfsrc-v3)，频率换算参照[原厂 DRAMC](https://github.com/AOSP-on-Cannon/kernel_xiaomi_cannon/blob/575094594b964272449ad3f33b56359f574426ce/drivers/memory/mediatek/dramc.c) 和 Cannon 的双通道设备树。
