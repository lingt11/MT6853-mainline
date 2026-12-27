# 相机

标准 V4L2 节点提供主摄、前摄、超广角和微距的 1280×720 YUYV / NV12 分时采集。主摄和前摄还支持 1920×1080，主摄可选 3840×2160（目标 30 fps）。传感器与格式限制见 [采集驱动](samsung/)。后置灯由 [MT6360](../charge/FLASH.md) 管理。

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

## 硬件 ISP

在 `cam-pm.patch` 和 [mt6853-video.patch](../video/mt6853-video.patch) 之后应用 [isp-pm.patch](isp-pm.patch)，将 [isp-pm.dtsi](isp-pm.dtsi) 合入同一设备树。

在相机和视频 SMI 补丁之后应用 [dip-smi.patch](isp/dip-smi.patch)。保留基础配置中的内置 DRM 和 MMSYS，关闭内核树中的 `CONFIG_MTK_CMDQ_MBOX` 和 `CONFIG_MTK_CMDQ`。将 CMDQ 配成模块会使 MMSYS 和显示驱动也变成模块。合入 [dip.dtsi](isp/dip.dtsi) 时保留已有的显示、相机和视频 LARB 列表。已有动态 GCE 设备树覆盖层的系统应避免重复注册邮箱节点。

从仓库根目录运行以下命令。`KDIR` 指向已编译的完整内核源码树，输出目录须不存在。脚本仅在输出目录中应用 [GCE 补丁](isp/gce.patch)，将 `cannon_gce.ko`、`cannon_cmdq.ko` 和 `cannon_dip.ko` 一起构建。安装时三个模块须配套使用。

```sh
kernel/camera/isp/build.sh "$KDIR" "$PWD/cannon-isp-build"
```

### 采集与控制

同步构建并加载 `cannon_dip` 和 `cannon_camera`。四颗摄像头按流独占同一个 DIP。四路 720p、主摄和前摄的 1080p、主摄的 2160p 均默认对 NV12 和 YUYV 请求加速。使用 `accelerate=0` 可禁用。直连不可用时按需分配 RAW10 暂存区。RAW 输出保持原路径。

NV12 硬件直连还需加载匹配的 `cannon_video`。镜头校准使用各模组的 EEPROM 数据。硬件无法停机时禁止强制卸载或复用缓冲区。

四摄在标准视频模式下默认启用自动曝光和自动白平衡。通过 V4L2 的 `auto_exposure` 切换曝光模式，手动时设置曝光行数和模拟增益。关闭 `white_balance_automatic` 后，`red_balance` 和 `blue_balance` 使用 Q8 增益，256 为单位增益。白平衡通过 DIP 的 CCM 生效，需要加载匹配的 `cannon_dip`。

### 连接硬编码器

使用单平面 NV12，两端配置相同尺寸。通过 `VIDIOC_EXPBUF` 导出相机 MMAP 缓冲区，以 `V4L2_MEMORY_DMABUF` 交给[编码器](../video/)。传入实际导出长度，`bytesused` 只计可见像素。编码器归还输入后才能将缓冲区重新交给相机。

## V4L2 取景框

在设置格式之后、分配缓冲区之前，用 `VIDIOC_G_SELECTION` 查询 `CROP_BOUNDS`、`CROP_DEFAULT` 和 `CROP`。主摄 4K 允许通过 `VIDIOC_S_SELECTION` 在 4000×3000 输入上平移固定的 3840×2160 窗口。横向为 0 至 160，按 16 像素向下对齐。纵向为 0 至 840，按 2 行向下对齐。以返回的矩形为准。其他模式的取景框固定，重新设置格式会恢复默认取景框。

## Media Controller 和子设备

每颗相机注册一个独立的 `/dev/mediaN`。用 `media-ctl -d /dev/mediaN -p` 查看传感器 → SENINF / CAMSV → Cannon ISP → 视频节点。按 model、bus_info 和实体名称匹配节点，编号可能随启动顺序变化。

标准录像模式为每路提供两个 `/dev/v4l-subdevN`。传感器端可查询 RAW10 格式、曝光和模拟增益。ISP 输入端可查询取景框，输出端反映当前视频格式。白平衡控制与视频节点共享。传感器和 ISP 通过只读子设备接口报告当前格式，应用仍在 `/dev/videoN` 上设置格式、取景和启停采集。

媒体图表示固定逻辑路径。ISP 实体包含驱动内的图像处理和格式转换，不能单独启动 DIP 或重接链路。接收资源分时使用，四条路径不能同时采集。
