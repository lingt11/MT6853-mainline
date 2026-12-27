# 相机

标准 V4L2 节点提供主摄、前摄、超广角和微距的 1280×720 YUYV / NV12 分时采集。主摄和前摄还支持 1920×1080，主摄可选 3840×2160（30 fps）。传感器与格式限制见 [采集驱动](samsung/)。后置灯由 [MT6360](../charge/FLASH.md) 管理。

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

在相机和视频 SMI 补丁之后应用 [dip-smi.patch](isp/dip-smi.patch)。保留基础配置中的内置 DRM 和 MMSYS，关闭内核树中的 `CONFIG_MTK_CMDQ_MBOX` 和 `CONFIG_MTK_CMDQ`。将 CMDQ 配成模块会使 MMSYS 和显示驱动也变成模块。合入 [dip.dtsi](isp/dip.dtsi) 时保留已有的显示、相机和视频 LARB 列表。已有动态 GCE 设备树覆盖层的系统应避免重复注册邮箱节点。

从仓库根目录运行以下命令。`KDIR` 指向已编译的完整内核源码树，输出目录须不存在。脚本仅在输出目录中应用 [GCE 补丁](isp/gce.patch)，将 `cannon_gce.ko`、`cannon_cmdq.ko` 和 `cannon_dip.ko` 一起构建。安装时三个模块须配套使用。

```sh
kernel/camera/isp/build.sh "$KDIR" "$PWD/cannon-isp-build"
```

### 主摄和前摄实时 ISP

CAMSV 按传感器实际输入行距乘行数分配各帧缓冲区，向上按页对齐，每帧前后各预留 64 KiB。直连使用三个独立映射，逐页核对 IOMMU 地址，停流并确认 DMA 排空后释放。

同步构建并加载 `cannon_dip` 和 `cannon_camera`。四颗摄像头按流独占同一个 DIP。四路 720p、主摄和前摄的 1080p、主摄的 2160p 均默认对 NV12 和 YUYV 请求加速。使用 `accelerate=0` 可禁用。直连不可用时按需分配 RAW10 暂存区。RAW 输出保持原路径。

### 视频测光和白平衡

四摄在标准视频模式下默认启用自动曝光和自动白平衡。通过 V4L2 的 `auto_exposure` 切换曝光模式，手动时设置曝光行数和模拟增益。关闭 `white_balance_automatic` 后，`red_balance` 和 `blue_balance` 使用 Q8 增益，256 为单位增益。白平衡通过 DIP 的 CCM 生效，需要加载匹配的 `cannon_dip`。

NV12 直连每六帧使用一次 MDP TDSHP 的 17 档亮度直方图。驱动累加各条带并校验像素权重总和，结果只用于高光保护。内核通过 80×60 个 Bayer 单元估算线性亮度和白平衡，滤除暗部、饱和及高色偏样本。该路径未启用独立的 P1 AAO 统计 DMA。

主摄使用 OFILM EEPROM 的对焦端点限定自动搜索范围，手动行程限制保持不变。四颗模组各自读取 OFILM 白平衡记录。长度、校验和及参考值检查通过后，驱动按模组缓存红蓝增益，在开流前初始化 DIP，手动设置优先。前摄先比较未截断的参考值，再将红增益限制到 2 倍。无有效记录时使用单位增益并在下次开流重试。

可在 `/sys/module/cannon_camera/parameters/` 查看累计计数 `hist_frames`、`wb_updates`、`exposure_updates` 和主摄校准状态 `factory_af`、`factory_wb`。`factory_wb_mask` 的位 0–3 分别表示主摄、前摄、超广角和微距已有有效缓存，模块加载时清零，四摄均通过后为 15。

### 镜头阴影和空间滤波

四摄使用各自的 OFILM 15×15 四通道网格。首次开流读取 EEPROM，检查模组尺寸、校验和、中心及各点增益，按模组缓存。NV12 在交付前使用 ARM64 NEON 原位修正亮度，按取景区域插值，每 16×8 像素共用一组增益，最大 1.75 倍。此步骤会读写 Y 平面，不额外复制整帧。UV 保持不变，未启用 DIP LSCI。无有效标定时跳过校正。

NV12 直连时 MDP RSZ 以单位比例和四分之一行相位进行轻度纵向空间滤波。细节可能略有软化，未使用多帧时域降噪。YUYV 和 RAW10 不经过上述两步。

两个开关默认开启，可在各模块的 sysfs parameters 目录分别调整。`cannon_camera/lens_shading` 控制亮度校正，首次开流时关闭则需重新开流才能读取网格。`lsc_mask` 的位序同白平衡，`lsc_frames` 统计处理帧数。`cannon_video/camera_nr` 控制硬件滤波，`filtered_frames` 统计滤波后的直连帧。

### 动态亮度曲线

四摄 NV12 直连在自动曝光时使用 MDP TDSHP 亮度直方图调整中间调。每次测光检查统计总量，限制调整幅度并抑制高光过曝时的提亮。手动曝光或统计不完整时，在测光时停用曲线。ARM64 NEON 与镜头阴影校正共用一次原位处理，保持黑白端点和 UV 不变，不依赖标定网格。

`/sys/module/cannon_camera/parameters/auto_gamma` 默认开启。同目录的 `tone_strength` 表示曲线强度（−16 至 32，0 为关闭），`tone_updates` 和 `tone_frames` 分别统计强度变化次数和应用曲线的帧数。

### 硬件分块与缩放

超广角 OV8856 和微距 HI259 的 720p NV12 保留整个水平视场。DIP IMGI 按 2048 字节行距直接读取 CAMSV 三缓冲，从奇数行开始将 BGGR 对齐到 GRBG。OV8856 从第 153 行取 1632×918，HI259 从第 151 行取 1600×900，行号从零开始。每帧按三列两排读取六块 704×720 RAW10。MDP 将有效区域拼入可复用的 NV12 中间缓冲区，再用同一套缩放相位一次缩放至 1280×720，写入相机导出的 DMA-BUF。硬件读写中间帧，CPU 无需复制图像。YUYV 和软件兼容路径仍使用 [Bayer 单元压紧](samsung/cam2-raw.h)。

[实时转换](isp/dip-hd.h) 支持主摄与前摄 720p、1080p 以及主摄 2160p 的 NV12 直连。CAMSV 三缓冲轮转，处理线程持有的帧在 DIP 和测光结束前不会复用。DIP 与 CAMSV 共享 IOMMU 地址域，直接读取 RAW10。

主摄与前摄 720p 下，IMGI 保持 1600 字节行距，通过 TDRI 偏移读取左右两块，每块 704×720，起点为 0 和 720 字节。每块在接缝侧多取 64 像素供去马赛克使用，最终各保留 640 像素。硬件通过 G2CX、C42、YNR 输出选择和 BS_D1 将 YUV422 写到 LARB9 端口 8 的 CRZO 缓冲区。软件转换时，内核在 CPU 上按两行缓存、拼接并转换为有限范围 BT.601，NV12 额外做垂直色度平均。支持时使用 ARM64 NEON 加速上述转换。

1080p 使用传感器原生模式，RAW10 行距为 2400 字节。DIP 按三列两排读取六个 704×720 区域，每块保留 640×540。横向内部边缘至少保留 32 像素邻域，纵向在接缝两侧各保留 180 行。下排从第 360 行读取，MDP 跳过前 180 行，将下半帧分别写入 NV12 的 Y 第 540 行和 UV 第 270 行（从零计数）。

主摄 UHD 使用 GM1ST 的 4000×3000 模式，默认从第 420 行、第 80 列开始取 3840×2160（从零计数）。传感器时钟为 482 MHz，行长 5024，帧长 3198，目标 30 fps。默认分辨率仍为 720p。

主摄 UHD NV12 直连时，DIP IMGI 按 5056 字节行距直接读取 RAW10，基址跳过 420 行，条带偏移包含水平裁剪的 100 字节。无需 CPU 搬运整帧，测光和对焦仍会采样原图。其他 UHD 路径保留双缓冲。DIP 每帧读取六条 704×2160 的图像，交替使用两个 CRZO 输出缓冲区，每条保留 640 列。

上述 NV12 直连路径需要同时加载匹配的 `cannon_video`。DIP 的 G2CX 输出有限范围 BT.601 YUYV。MDP RDMA0 读取已完成的条带，WROT0 将 Y 和 UV 直接写入 V4L2 目标缓冲区。该路径不依赖 IMG3O。MDP 不可用时保留 CPU 转换，帧率可能降低。可通过 `/sys/module/cannon_video/parameters/camera_nv12_frames` 查看硬件直接输出的累计帧数。

在 /sys/module 下对比各模块 parameters 中的计数增量。直连成功时 cannon_dip 的 `camsv_direct_frames` 和 cannon_video 的 `camera_nv12_frames` 一起增长。直连尝试转入软件暂存时 cannon_camera 的 `camsv_staged_frames` 增长。编码输入另看 cannon_video 的 `venc_direct_frames` 和 `venc_staged_frames`，相机预排队会使采集数多于编码数。

### 连接硬编码器

选择单平面 NV12。相机用 MMAP 分配队列，通过 VIDIOC_EXPBUF 导出缓冲区。取到完整帧后，将对应 fd 作为 [VENC](../video/) 的 V4L2_MEMORY_DMABUF 输入，编码器归还输入缓冲后再交还相机。两端尺寸必须相同。应用传递实际缓冲区长度，bytesused 只包含可见像素。UHD 的可见数据为 12,441,600 字节，四颗摄像头的 NV12 缓冲区均在可见数据之后预留 64 KiB，用于覆盖 HEVC 对齐需求和检测越界。导入时以实际导出长度为准。

直接导入避免复制一整帧 NV12。RAW10 裁剪、DIP 分块与输出拼接仍有内存搬运。未使用 DMA-BUF 或映射不满足硬件要求时，编码器仍可走原有拷贝路径。

启动时先提交合成阶跃图。参数 `crzo_only=1` 仅运行合成图，不发布相机接口。基础颜色矩阵按合成灰阶调整，视频流可动态调整白平衡。共享 DMA 地址空间没有硬件隔离。原厂同步脉冲涉及 IMGSYS1，避免同时启用其他控制该硬件的驱动。

### IMG3O 参考配置

下列 IMG3O 双平面配置仍存在完成事件超时，实时流走 CRZO。LARB9 对应 IMGI、IMGBI、DMGI、DEPI、CRZO 和 IMG3O，LARB11 仅配置总线。

DIP1 上电时要求 CQ0 描述符基址为空，按原厂 DIP_INIT_ARY 设置线程 0 默认值。挂起前检查 START 并等待 LARB9 空闲，超时保留时钟和寄存器。空闲状态不能作为帧完成凭据。原厂设备树将 DIP CQ0 至 CQ18 帧完成分别映射到 GCE 事件 225 至 243。DIP 使用 GCE 通道 7 批量写入三个平面的尺寸与步长。GCE 的 SPI 203 通知命令包结束，驱动等待回调后逐项回读。该回调与 DIP 的 SPI 346 都不能替代 CQ0 帧完成事件。

驱动提供固定几何的 P2 参数、分块描述符和 DIP 指令表。原厂 `libdip_postproc` 和 `libdpframework` 在运行时计算这些内容，镜头调校文件不能作为指令表直接提交。

P2 使用 DM_D1 的通用去马赛克参数和 CCM_D1 的单位颜色矩阵。DM 的 0x25f4 位 10 来自 MISC_SEL 位 2。Cannon 在 0x2600 和 0x2618 的有效默认值分别为 0x8 和 0x10。驱动仅在 DMA_EN1、DMA_EN2 和 CQ0 基址均为空且总线空闲时配置，逐项核对寄存器，挂起时恢复并再次回读。此过程不使能图像处理流水线。

原厂 TPIPE 比对函数使用的寄存器镜像在 DIP 控制块前多出 0x1000。以下偏移均相对设备树中的 0x15021000，不能将镜像偏移直接用于 MMIO。

| 字段 | 镜像偏移 | MMIO 偏移 | 位 |
|---|---|---|---|
| IMGI 格式 | 0x2050 | 0x1050 | 4–0 |
| IMG3O 格式 | 0x2054 | 0x1054 | 16–12 |
| IMGI 使能 | 0x2024 | 0x1024 | 0 |
| IMG3O 使能 | 0x2028 | 0x1028 | 3 |

### DIP 分块与颜色处理

[dip-tile.h](isp/dip-tile.h) 将 1280×720 NV12 输出分成左右两块，每块 640 像素。原厂 DM 默认宽度参数为 744，接缝需要 4 像素邻域。每块输入 644 像素。IMGI 将起点向下、终点向上对齐至 32 位，每行读取 808 字节，左右起点为 0 和 792 字节。UNP 在左块使用结束位 8，在右块使用起始位 24。两者均以 32 位字为单位取余，避免把对齐填充当成有效像素。

每块 TDR 依次包含 6 个控制字、C42_D2 边界、CRP 裁剪范围、CRSP 色度重采样参数、DM 边界、IMG3BO 和 IMG3O 各 3 个字、IMGI 偏移和尺寸、UNP 位范围，共 23 个小端字。载入长度字段为 22。Y 和 UV 输出偏移分别相对各平面起点，左块为 0，右块为 640 字节。只有右块设置最后中断。

驱动分配 184 字节一致性 DMA 缓冲区，在 DIP 空闲且 TDRI 基址为零时写入首块地址，挂起前清零并回读。两个块的切换时序与实际接缝仍需确认。

GGM 使用原厂默认的 192 点三通道曲线和两个控制字，G2C 使用 6 个系数寄存器。0x33c0 的位 28 在 Cannon 上读回为零。尚未设置传感器白平衡。

### DIP CQ0 模块表

[dip-cq.h](isp/dip-cq.h) 为 DIP 自身的模块加载器生成 150 个模块槽及一个结束槽，每槽 8 字节。0x1210 中的长度 0x4b8 只包含指令，系数位于同一映射内的独立对齐区域。槽 71、73、112、113 分别装载 CCM_D1、GGM_D1、G2C_D1 和 C42_D2。槽 65 对应 DM_D1 的 26 个字，前 23 个采用通用配置，末 3 个从本次上电后的 0x261c、0x2620、0x2624 读取并原样保留。槽 1–3、34–37、77、138、139 配置输入和输出通道，槽 49 在任务启动前装入 8 个控制字（0x1060–0x107c），从 TDRI 读取分块数据，槽 51 装载 DCM3 时钟控制，槽 132 和 142 配置色度重采样和裁剪，槽 94–95、97–98、100–101、117–118 和 124–125 下发五组原厂初始值，其余槽跳过。

驱动在空闲时通过 GCE 同一命令包设置系数、TDRI 和 CQ0 基址，挂起时清零两个基址并回读。空闲配置不设置 START。原厂 onConfigTile 按字偏移乘 4 选择 TDRI 地址。原厂 tile_proc_main_single 将累计字数写入每块元数据的 0x1c 字段。本布局中第二块偏移 23 个字（92 字节），块间不补齐至 16 字节边界。图像任务按块等待完成事件后再切换。原厂 onWaitEvent 的 CQ0 分支按位写入 0x15022000 的位 0，随后经命令后端等待事件。原厂 MDP 枚举 43 对应 CMDQ_EVENT_DIP_CQ_THREAD0_EOF，属性 dip_cq_thread0_frame_done 在 MT6853 上映射到 GCE 事件 225。不能将 GCE 写寄存器结束视为图像输出完成。

### DIP 图像缓冲区

运行时恢复时分别分配 RAW10 输入和 NV12 输出，Y 与 UV 共用输出映射。每块的偏移、行宽及末行结束位置必须落在各自平面内。GCE 设置 IMGI、IMG3O、IMG3BO 基址并清零各通道附加偏移。正常挂起前检查 START、LARB9 和两个 DMA 使能寄存器，清除描述符基址并恢复、回读原寄存器后释放图像缓冲区。

命令超时通过 mailbox flush 取消 GCE 等待。该操作不停止 DIP 总线访问。原厂 DIP_Reset 缺少实际复位流程，默认保持 START 和图像 DMA 关闭。若无法确认总线空闲、DMA 关闭或地址恢复，驱动保留映射、电源和模块引用，拒绝后续提交，直到重启。若 GCE 取消失败，同时保留命令包和通道。此保护不覆盖强制移除设备。

IMGI 和 IMG3O 格式字段分别位于 0x1050 的位 4–0 和 0x1054 的位 16–12。当前配置使用 9 和 3，开启 UNP、DM、CCM、GGM、G2C、C42_D2、CRP、CRSP 和 PLNW1 的处理位。未提供原厂白平衡调校数据时，帧和分块均旁路 WB。C42 使用帧级默认值 1 和 15，分块另设边界。

原厂 onWaitEvent 在 START 前对 0x15020210 的低四位先置位再清零。此地址位于 DIP 资源之外，尚未确认控制范围及与其他图像客户端的互斥关系。


## V4L2 取景框

在设置格式之后、分配缓冲区之前，用 `VIDIOC_G_SELECTION` 查询 `CROP_BOUNDS`、`CROP_DEFAULT` 和 `CROP`。主摄 4K 允许通过 `VIDIOC_S_SELECTION` 在 4000×3000 输入上平移固定的 3840×2160 窗口。横向为 0 至 160，按 16 像素向下对齐。纵向为 0 至 840，按 2 行向下对齐。以返回的矩形为准。其他模式的取景框固定，重新设置格式会恢复默认取景框。

同步更新 cannon_camera 和 cannon_dip，确保硬件直通、测光与软件转换使用同一取景框。主摄软件短闪见 [MT6360](../charge/FLASH.md)。

## Media Controller 和子设备

每颗相机注册一个独立的 `/dev/mediaN`。用 `media-ctl -d /dev/mediaN -p` 查看传感器 → SENINF / CAMSV → Cannon ISP → 视频节点。按 model、bus_info 和实体名称匹配节点，编号可能随启动顺序变化。

标准录像模式为每路提供两个 `/dev/v4l-subdevN`。传感器端可查询 RAW10 格式、曝光和模拟增益。ISP 输入端可查询取景框，输出端反映当前视频格式。白平衡控制与视频节点共享。传感器和 ISP 通过只读子设备接口报告当前格式，应用仍在 `/dev/videoN` 上设置格式、取景和启停采集。

媒体图表示固定逻辑路径。ISP 实体包含驱动内的图像处理和格式转换，不能单独启动 DIP 或重接链路。接收资源分时使用，四条路径不能同时采集。
