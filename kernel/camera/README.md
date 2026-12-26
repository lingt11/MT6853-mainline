# 相机

标准 V4L2 节点提供主摄、前摄、超广角和微距的 1280×720 YUYV / NV12 分时采集。传感器与格式限制见 [采集驱动](samsung/)。后置灯由 [MT6360](../charge/FLASH.md) 管理。

## 构建

在基础内核补丁之上合入 cam-pm.patch、cam-smi.patch 和 camsv.patch，合并 media.config。整机设备树需纳入 CAM 电源域、CAMSV、SMI、控制总线以及 [rx/pm.dtsi](rx/pm.dtsi) 和 [rx/map.dtsi](rx/map.dtsi)。电源节点名和 compatible 字符串属于现有设备树接口，需与已部署的 DTB 保持一致。使用同一内核执行 `make Image modules`，生成 videobuf2 模块和 mt6853-camsv-reset.ko。

先按[内核说明](../)构建 PMIC，再从仓库根目录编译相机模块。

```sh
make -C "$KDIR" ARCH=arm64 LLVM=1 M="$PWD/kernel/camera" \
    KBUILD_EXTRA_SYMBOLS="$PWD/kernel/wifi/pmic/Module.symvers" modules
```

将 cannon_camera.ko、cannon_battery、regmap-i2c、videobuf2 系列模块和 mt6853-camsv-reset 安装到同一内核模块树，运行 depmod。通过 `modprobe cannon_camera` 注册总线、电源、设备树覆盖层和采集节点。Arch 支持包提供开机加载配置。更新时移除旧的 initramfs 相机加载入口，避免重复注册。

[独立 OV8856 子设备](ov8856-ofilm/)需要单独的媒体图和供电描述，不能与这套采集驱动同时控制同一颗传感器。

## DMA-BUF 导出

四路相机的 MMAP 采集队列支持 `VIDIOC_EXPBUF`。选择 NV12 可以将转换后的帧交给 [MDP 或 JPEG](../video/README.md)。等待采集完成再提交给消费者，所有消费者用完后才能重新入队。导出的是 V4L2 成品帧，传感器 RAW 转换仍由相机驱动处理。

NV12 队列为 HEVC 末尾色度行预留空间。有效尺寸和 bytesused 保持不变，映射和导入按 QUERYBUF 返回的实际缓冲区长度执行。详见[编码共享输入](../video/README.md)。

## ISP 电源与时钟

在 cam-pm.patch 和 [mt6853-video.patch](../video/mt6853-video.patch) 之后应用 [isp-pm.patch](isp-pm.patch)，将 [isp-pm.dtsi](isp-pm.dtsi) 合入同一设备树。ISP 和 ISP2 对应显示域的子域 4 和 5。两组门控都使用 img1_sel 作为父时钟，ISP2 的电源时钟使用 img2_sel。ISP 使用 MM_2 两步总线保护，ISP2 只操作 SRAM 隔离。电源域默认关闭。

在相机和视频 SMI 补丁之后应用 [dip-smi.patch](isp/dip-smi.patch)，应用 [GCE 补丁](isp/gce.patch)，启用 `CONFIG_MTK_CMDQ_MBOX=m` 和 `CONFIG_MTK_CMDQ=m` 并构建内核及模块。最后合入 [dip.dtsi](isp/dip.dtsi)，保留已有的显示、相机和视频 LARB 列表。使用下列命令单独构建 DIP 模块。

```sh
make -C "$KDIR" ARCH=arm64 LLVM=1 M="$PWD/kernel/camera/isp" modules
```

MT6853 仅启用一个 DIP。LARB9 对应 IMGI、IMGBI、DMGI、DEPI、CRZO 和 IMG3O，LARB11 仅配置总线。模块检查 32 位 DMA 地址域、端口翻译和空闲状态，上电设置 IMGI 与 IMG3O 的 FIFO，并回读主摄和前摄 1280×720 的平面尺寸及步长。IMGI 接收每行 1600 字节的紧密打包 RAW10，IMG3O 和 IMG3BO 分别按 720 行 Y 和 360 行 UV 配置，每行 1280 字节。挂起时恢复寄存器。此布局不适用于行距 2048 字节的相机。尚未启动 DIP 图像 DMA。当前 RAW10 到 NV12 或 YUYV 仍由 CAMSV 和内核软件转换完成。

DIP1 上电时要求 CQ0 描述符基址为空，按原厂 DIP_INIT_ARY 设置线程 0 默认值。挂起前检查 START 并等待 LARB9 空闲，超时保留时钟和寄存器。空闲状态不能作为帧完成凭据。原厂设备树将 DIP CQ0 至 CQ18 帧完成分别映射到 GCE 事件 225 至 243。DIP 使用 GCE 通道 7 批量写入三个平面的尺寸与步长。GCE 的 SPI 203 通知命令包结束，驱动等待回调后逐项回读。该回调与 DIP 的 SPI 346 都不能替代 CQ0 帧完成事件。

发起图像任务还需要按传感器生成 P2 参数、分块描述符和对应的 DIP 指令表。原厂 `libdip_postproc` 和 `libdpframework` 在运行时计算这些内容，镜头调校文件不能作为指令表直接提交。

P2 使用 DM_D1 的通用去马赛克参数和 CCM_D1 的单位颜色矩阵。DM 的 0x25f4 位 10 来自 MISC_SEL 位 2。Cannon 在 0x2600 和 0x2618 的有效默认值分别为 0x8 和 0x10。驱动仅在 DMA_EN1、DMA_EN2 和 CQ0 基址均为空且总线空闲时配置，逐项核对 41 个寄存器，挂起时恢复并再次回读。此过程不使能图像处理流水线。

原厂 TPIPE 比对函数使用的寄存器镜像在 DIP 控制块前多出 0x1000。以下偏移均相对设备树中的 0x15021000，不能将镜像偏移直接用于 MMIO。

| 字段 | 镜像偏移 | MMIO 偏移 | 位 |
|---|---|---|---|
| IMGI 格式 | 0x2050 | 0x1050 | 4–0 |
| IMG3O 格式 | 0x2054 | 0x1054 | 16–12 |
| IMGI 使能 | 0x2024 | 0x1024 | 0 |
| IMG3O 使能 | 0x2028 | 0x1028 | 3 |

### DIP 单块描述符

[dip-tile.h](isp/dip-tile.h) 按线性 1280×720 RAW10 到 NV12 的候选路径生成一个小端 TDR 模板。MISC_SEL（0x1058）位 1–0 提供当前像素排列。前 6 个字为控制头，随后依次为 C42 边界、DM 边界、IMG3BO 三个字、IMG3O 三个字和 UNP 偏移。两个输出平面的地址偏移分别相对各自基址。该组合共 15 个字，载入长度字段为 14。

模板仅保存在内核内存中。控制头和可变段对应同一组模块，改变模块组合时必须重新计算段布局。实际提交前仍需根据传感器设置像素排列、确认单块宽度上限、配置各模块和缓冲区，并接入帧完成事件。GCE 写入寄存器的命令包与 TDR 图像描述符不能混用。
