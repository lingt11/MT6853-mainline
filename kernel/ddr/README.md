# MT6853 内存带宽管理

将本目录复制为 Linux 源码的 `drivers/soc/mediatek/cannon-ddr/`，在 `drivers/soc/mediatek/Makefile` 加入以下一行。

```make
obj-$(CONFIG_ARCH_MEDIATEK) += cannon-ddr/
```

驱动内建，适用于本仓库的 Cannon 设备树和 MT6359P。开启 `CONFIG_INTERCONNECT=y`，保持 `CONFIG_MTK_DVFSRC=n`，同一控制器只允许一个驱动管理。启动后等待 PMIC 和八个电源域就绪，检查原厂 SPM 接口、启动档位、PMIC 命令表及 VCORE。条件不符时保留启动配置。

设备树的 `memory-interconnect` 提供 ICC 路径，`memory-votes` 按 GPU、显示、相机、ISP、ISP2、解码、编码、音频和视频会话的顺序连接到 DRAM。合并显示补丁后应用 [DRM 与 Panfrost 带宽请求](workloads.patch)，与本目录代码一同内建。相机和视频模块依赖相同的内核导出符号。

显示按当前模式的像素数、刷新率和每像素四字节计算扫描带宽。GPU 按 Devfreq 忙碌占比和当前频率估算。相机按 RAW 行跨度和帧高计算，ISP 计入 NV12 输出，视频按输入、参考和输出表面计算。相机和编解码采用 30 fps 预算。音频使用固定预留。ICC 平均值和峰值表示带宽预算，单位为十进制 kB/s。

驱动接管空闲的 DVFSRC SW_BW2、SW_BW3，分别提交 GPU 和多媒体汇总请求，按 100 MB/s 向上取整。启动时任一通道已有请求则保留原有设置。EMI 硬件报告 0 至 6 的总负载档位，达到第 5 档请求高档。硬件没有在这个接口提供逐设备字节计数。

电源域活跃或视频会话打开时保留 4266 MT/s 下限。域关闭、会话结束且总负载降低后延迟一秒允许 3200 MT/s。SPM 联动调节 VCORE，空闲请求 650 mV，活动请求 725 mV。驱动不重写 DRAM 训练数据和 PMIC 电压表。

寄存器表来自 [MediaTek MT6853 DVFSRC](https://github.com/AOSP-on-Cannon/kernel_xiaomi_cannon/tree/575094594b964272449ad3f33b56359f574426ce/drivers/devfreq/helio-dvfsrc-v3)，频率换算参照[原厂 DRAMC](https://github.com/AOSP-on-Cannon/kernel_xiaomi_cannon/blob/575094594b964272449ad3f33b56359f574426ce/drivers/memory/mediatek/dramc.c) 和 Cannon 的双通道设备树。
