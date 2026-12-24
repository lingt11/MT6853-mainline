# Cannon 相机开发

主摄和前摄已支持 V4L2 双节点、720p30 YUYV / NV12 分时采集和独立 RAW10 模式，见 [Samsung 相机说明](samsung/README.md)。以下介绍超广角和共享资源。

OV8856 超广角已接入标准模式，使用同一组相机模块。NV12 与 YUYV 已分别通过连续内置彩条采集和停流检查。实景仅在旧诊断模块上做过低亮度单帧采集。以下独立诊断路径不能和标准模式同时加载。

## 构建

在已经应用本仓库内核补丁的内核源码根目录运行以下命令。环境变量 CANNON 指向本仓库的绝对路径。使用与主内核相同的 LLVM 和 Rust 环境。

```sh
export ARCH=arm64 LLVM=1
patch -p1 -F0 < "$CANNON/camera/camsv.patch"
scripts/kconfig/merge_config.sh -m "$CANNON/kernel/cannon.config" "$CANNON/camera/media.config"
make olddefconfig
make Image modules
make M="$CANNON/camera/ov8856-ofilm" modules
```

新增的媒体模块依赖 videobuf2，部署时需重新生成模块依赖并同步所有外置驱动。不要将新模块混入运行中的旧内核。camsv.dtsi 只记录已核对的寄存器和中断，全部节点默认禁用。

## 板级约束

- CAM2 可以装 OV8856 或 OV02B10。先区分供电芯片，再验证传感器 ID。EEPROM 厂商字节无法区分两种传感器。
- I²C9 上的 FAN53870 和 PM8008 分别使用不同的寄存器寻址格式。I²C8 上的 EEPROM 在原厂 cam_cal 表使用 0x50，在 OV8856 驱动使用 0x51。地址均为 7 位。
- identify 只适用于尚未注册 I²C8/9 的 Cannon。手动加载即触发固定地址读取，短暂开总线时钟。不得与系统 I²C 驱动并用或设置自动加载。
- GPIO82 是共用电源控制线。禁止在未知供电状态下单独切换。必须明确供电顺序、时钟、CSI 通道、接收端路由与 DMA 停止流程后才能启流。

## 供电检查模块

先构建提供 cannon_pmic_read16 的电池驱动。KDIR 指向匹配运行内核的构建目录，PMIC_DIR 指向生成电池模块的目录。

```sh
make -C "$KDIR" ARCH=arm64 LLVM=1 M="$CANNON/camera/identify" \
    KBUILD_EXTRA_SYMBOLS="$PMIC_DIR/Module.symvers" modules
```

检查模块仅使用 I²C9 的 0x35 和 I²C8 的 0x51。MT6359P 的 VCAMIO 使能和监视寄存器取 bit 0，电压选择取 bits 11:8，编码 12 对应 1.8 V。FAN53870 的 L6 使能取寄存器 0x03 的 bit 5，电压编码在 0x09。设定值不代表实际已上电。读取失败的负数是 Linux 错误码，不作为标识或电压使用。

## 控制总线和电源

control.dtsi 中的两个控制器默认关闭。bus 和 power 是独立外置模块，按上面的外置构建方法编译，power 需要同一内核的电池驱动符号表和 regmap-i2c。控制器绑定后不得再用 identify。I²C 适配器仅支持短寄存器事务，不支持扫描和 EEPROM 写入。

本机实测 0x35 的 PID 为 1，VCAMIO 和 L6 均关闭。VCAMIO 选择码 12，L6 选择码 0。原厂 FAN53870 表中 L6 默认值为 2804 mV，原厂 2800 mV 请求按 8 mV 步进向上取整也得到 2804 mV。传感器和供电端按同一标称值匹配，不重编电压选择码。未测量实际输出电压。

CAM2 复位线为低，GPIO82 为高。此时两个 EEPROM 地址均未应答。不要据此选定型号。两个供电端只覆盖接口和模拟电源，尚缺共享核心电源管理及 CMMCLK2 输出。

## CAM2 临时识别

probe/ 用于已经核对过设备树和引脚状态的 Cannon。单独构建需要内核的 dtc 和主机的 xxd。它与正式采集驱动互斥，不能安装为自动加载模块。覆盖层按当前设备树的 phandle 检查时钟与 GPIO 控制器，其他设备树须重新核对。

识别时独占两路电源，GPIO82 只验证原有输出状态，不主动切换。CAMTG3 需已选择 24 MHz，GPIO51 在 CMMCLK2 与低电平间切换。GPIO56 为低有效复位。读取 0x36 的 0x300b/0x300c，遇到地址无应答才读取 0x3c 的 0x02/0x03，不写页选择寄存器。因此第二种读法不匹配时不能排除 OV02B10。读取结束后关时钟、恢复复位、关模拟与接口电源。确认硬件状态需检查回读，不能只看模块加载结果。

## CAM2 真机识别结果

在一台 Cannon 上通过 I²C8 地址 0x36 读取 0x300b 和 0x300c，组合得到 0x885a，确认该机 CAM2 为 OV8856。没有再访问 OV02B10，也未启流。此 ID 无法区分模组厂商、Bayer 排列或 CSI 通道顺序。其他批次不可据此直接绑定。

读完后两路电源使能均为零，复位重新拉低，GPIO82 保持高电平，GPIO51 恢复低电平。CAMTG3 启动时硬件门开但没有软件引用，测试后软件引用仍为零且硬件门关闭。覆盖层中的 FDT 需要 8 字节对齐。

## 接收端与单帧采集

采集桥建立 OV8856 → SENINF → CAMSV 媒体链，检查端点、格式和活动管线。仅支持 1632 × 1224 的打包 BGGR10，每行导出 2040 字节。DMA 使用独立缓冲区，收到有序的帧开始和完成中断，且硬件端确认停止写入后，才逐行复制到 VB2。超时、取消、乱序中断或停止失败不交付图像。无法确认停止时保留 DMA 映射。

同机型 [厂商库](https://github.com/AOSP-on-Cannon/vendor_xiaomi_cannon/tree/b239779ce47f5fafeeb82a241924e07ab1c802e9/proprietary/vendor/lib64) 的静态核对结果如下。

- 运行 `python3 camera/check-cam2.py /path/to/vendor/lib64` 可核对配置表。CAM2 的偏移 +8 字段为 4，CSI 查询表对应记录为 (4, 0, 8)。同一构建的 HalSensor::configure 通过命令 0x5006 取该字段并调用 getCSIInfo。端口 4 对应 SENINF_TOP +0x60、CSI2 0x1a004a00、DPHY 0x11c82000 和 MIPI 0x11c83000。不能把 4 直接用作 CAMSV 实例号，寄存器地址由同机型库静态推导，已读取 SENINF1 空闲中断状态。
- `libimageio_plat_drv.so` 的 DMAO_CAMSV_B 配置路径使用 0x430 和 0x434 写入两个减一的尺寸字段，0x438 同时包含步长和总线控制位。setBaseAddr 路径清零 0x428 并写入 0x420。当前代码仅允许已观察到的控制位组合，未为手机选定默认值。
- 实际启流仍需确认 CSI 物理通道、PHY 时序、复用路由、RAW10 排列、CAMSV 总线模式和 SMI 写入结束条件。板级后端未注册，不能仅通过加载这批模块取得图像。

## 彩条与停机验证范围

临时识别模块默认只读芯片 ID。显式设置 `bars=1` 才会向已识别的 OV8856 写入预览表和内部彩条寄存器，核对待机、时序和测试模式后短时启流。此路径不配置接收器或 DMA。实机回读 1632 × 1224、HTS 1932、VTS 2482，模式寄存器为 1，测试寄存器为 0x80。停止后回到待机，模拟和接口电源使能均为零。未获得图像或验证链路包计数。

正式子设备支持 `V4L2_CID_TEST_PATTERN`，默认关闭。I²C 总线每次只读一个字节，芯片 ID 拆成两次读取。该路径仍需完整媒体链。

CAMSV 停机遵循原厂 ISP_StopSVHW，先关取景、等 TG 空闲、执行局部复位再关 CMOS。设备树 camsv3/4、5/6、7/8 分别共用 LARB13 端口 6、7、8。轮询繁忙状态和未完成事务只是必要检查。板级驱动仍须保证没有新的写入，任何一步失败都保留缓冲区。此部分只通过编译与符号检查。

### CAM 电源域

在已应用 kernel/cannon.patch 的源码上用 patch -p1 应用 camera/cam-pm.patch，构建设备树时把 camera/cam-pm.dtsi 追加到 kernel/cannon-linux.dts。两者配套使用。CAM 是 DISP 子域，使用 <&disp_pm 1>，保持默认关闭。仅电源管理驱动使用四个桥时钟。按原厂 clk-mt6853-pg.c 的顺序分两阶段隔离，解除时交换阶段并保留各阶段内部顺序。共用的 MM 保护位要求父域保持上电。

camera/rx 的只读诊断模块只访问 SPM 和 INFRACFG。真机空闲时 DISP 两路状态均为 1，CAM 均为 0，CAM_PWR_CON 为 0x1112。按 EN_2、MM、EN_1、VDNR 顺序取 CAM 掩码后，请求为 0/0/0/0，应答为 1/5/0/0。不能从应答单独判断总线可访问。首次上电后再关电，保护请求与应答均为 1/f/400000/80000。不能直接访问断电的相机寄存器。

仅在测试设备树末尾追加 rx/pm-test.dtsi。cannon-cam-cycle 不自动加载。手动加载使平台总线请求 CAM 子域并核对两路电源状态、SRAM、隔离、复位及四个桥门控。卸载后等待域关闭，再用 cannon-rx 和 pm_genpd_summary 复核。此检查不配置传感器或数据通路。

实机已完成两轮 CAM 上下电。控制字从 0x1112 变为 0x0d，关电后恢复。第二轮加载 cannon-cam-cycle 时传入 check_rx=1，仅在三个顶层时钟已开且局部门控关闭时短暂打开 SENINF。门控由 0x3fffa 变为 0x3fefa，SENINF1 + 0xac8 空闲读数为 0。退出前恢复局部门控。该读数不能证明 PHY 锁定或收帧成功。

接收端空闲检查使用 check_rx=1 timing=1 route=1。原厂 OV8856 预览为 144 Mpixel/s、RAW10、两条数据线，每线 720 Mbit/s。根据 hal_csirx_dphy_init 的非 CPHY 分支，使用默认 settle 0x1f、hs_trail 0x16，低于 800 Mbit/s 时置位 bit 29。端口 4 走 hal_csirx_dphy_setting 的半端口分支。实机读回数据时序 0x301f1602、选择字段 0x532041、CSI2 低四位 3、TOP 低两位 1。退出时逐字段回读确认恢复，再关闭 CAM 域。这只验证寄存器可配置，未置位 DPHY +4 bit 31，未上电 PHY A，未验证实际通道上的包或图像。

### CAM2 彩条联测

在上述电源测试树上加载总线、电源和控制覆盖层，先用默认参数加载 cannon-cam-cycle 保持 CAM 域，再加载 cannon-cam-probe 并明确设置 bars=1 link_test=1。仅此组合在校验 OV8856 待机、模式和内置彩条后打开接收端。不得与其他相机驱动并用。测试完先卸载探测模块，再卸载电源域检查模块。检查内核日志中的结果和清理状态，模块加载成功本身不能证明探测成功。

两轮真机联测均观察到 SENINF1 +0xadc 包计数从零开始变化，停流时为 0x04c904c9。第二轮五次采样相邻值均有变化，+0xac8 在原厂 debug 排除 0x324 位后未观察到其余置位。模拟前端使用缺少 atag,devinfo 时的默认值，未验证温度和长时间运行下的可靠性。已确认停流、时序恢复和关电。此测试不启用 CAMSV 或 DMA，不能验证像素、色彩或帧完整性。

在彩条联测参数上增加 mux_size=1 可验证 SENINF MUX0，再加 cam_mux=1 可验证 CAM_MUX3。CAMSV 三个门控均关闭时，CAM_MUX 使能寄存器复位值为 0xffff。测试仅临时切换第 3 路并恢复。两级实际尺寸寄存器分别在 SENINF1 +0xd30、+0x538，启流前为零，停流后均为 0x04c80660（1632 × 1224），错误尺寸及对应状态位均为零。此结果不确定下游 CAMSV 实例编号，也未验证像素写入。

### LARB13 映射检查

在 cam-pm.patch 基础上应用 cam-smi.patch。MT6853 的 SMI 表按 MTK_LARB_NR_MAX 分配，补齐原厂 smi_larb13_init_pair 的 12 项。按顺序追加 cam-pm.dtsi、rx/pm-test.dtsi、camsv.dtsi、cam-smi.dtsi、rx/map-test.dtsi。最后一项仅用于诊断，单独启用 CAMSV3 地址的测试节点，不能绑定采集驱动。其余 CAMSV 保持关闭。

手动加载 cannon-map-test 核对 LARB13 端口 6 的地址转换使能、bank 和 OSTD，分配 2048 × 1224 字节的临时缓冲区，逐页比对 IOMMU 页表与分配器返回的物理页，然后释放。不会设置采集地址或触发 DMA。此检查不覆盖实际总线传输、子公共模块配置、硬件故障归属或停机排空，不能据此单独放行 DMA。

真机映射检查通过。LARB13 端口 6 读回 MMU=1、bank=0、OSTD=6，612/612 页一致。卸载后 LARB13 暂停，CAM 域关闭。测试期间没有新增 IOMMU 故障记录。尚未让 CAMSV 写入缓冲区。

### 内置彩条单帧 DMA

在上述测试树上，tg_test=1 将下游切换到 CAM_MUX5，连接 CAMSV3（0x1a092000）。先确认四帧时序，再用 cannon-map-test 的 prepare=1 和探测模块的 bars=1 link_test=1 mux_size=1 cam_mux=1 tg_test=1 single=1 做单帧诊断。禁止与正式驱动并用。若排空超时，保留映射，重启后再测试。

两端各留 64 KiB，实机核对 644/644 页。关闭外部帧头写入以避免访问地址零。首个 SOF 后关闭 VF，等待尺寸稳定再停流。最终中断状态 0x1841，两级尺寸均为 1632 × 1224，排空成功。成功路径通过 debugfs 的 cannon-ov8856-bars 导出。

用安装了 Pillow 的 Python 运行 `python3 preview-bars.py frame.raw bars.png`。RAW10 每行有效 2040 字节，步长 2048 字节。在旧 FIFO 配置下，按从零开始的行号统计，仅余数为 0、1 的行（模 6）含非零数据，共 408 行。预览按 BGGR 每 2 × 2 像素合成一个 RGB 像素，保留全零行。帧完成中断不能证明像素完整。

延后 120 ms 采集、纵向裁去两行、行距改为 2040 字节均未消除周期黑行。恢复原尺寸和行距，将 CAMSV3 的 0x43c、0x440、0x444 分别设为 0x80000100、0x00800060、0x00400020 后，两次独立单帧的 SHA-256 均为 `8b62935ab12d05d9bc04a2f487f3d339d6bf9c79f4fe986c7b32d9e3c9952597`。1224 行均有数据，612 对 Bayer 行一致，行尾及缓冲区保护区完整。上述重复行检查仅适用于标准竖彩条。三个 FIFO 参数一起调整，未单独验证各字段的影响。

### 实景单帧与 RAW10 格式

只有手动指定 scene=1、single=1、link_test=1、mux_size=1、cam_mux=1、tg_test=1 并关闭 bars 才能走实景路径。仅在明确允许拍摄时使用。先关着 VF 等待 120 ms，再放行一帧。卸载探测模块时删除 debugfs 的 cannon-ov8856-scene。实景的相邻行通常不同，mismatches 只用于彩条判定。

用 `python3 preview-scene.py scene.raw scene.png` 生成半分辨率诊断图。假设黑电平为 64，按通道均值提亮，应用伽马和轻度平滑，不能代替标定。真机第二帧 RGB 均值约 72、80、73，整体过暗，需继续检查进光和曝光。

CAMSV3 的原始行距为 2048 字节，四个小端连续 10 位样本占五字节。V4L2 SBGGR10P 每组前四字节存各样本高八位，第五字节按顺序存低两位，输出行距 2040。复制时重排并去除填充。本地用实景帧逐像素回解验证，尚未通过 /dev/video 节点采集。

### 手动曝光和增益

OV8856 子设备在停流时接受 V4L2_CID_EXPOSURE（6 至 2476 行）和 V4L2_CID_ANALOGUE_GAIN（128 至 1920，步进 2，128 表示 1 倍）。启流前写入，默认值为 1230 和 384。预览行时长按 1932 / 144 MHz 计算。固定帧长 2482 行，保留 6 行余量。

单帧诊断路径共用寄存器编码，实景参数 exposure=2400 gain=1536 约为 32.2 ms、12 倍。真机回读通过，1224 行均有数据，RGB 原始均值约 120、182、135。按黑电平 64 估计，相比前一帧有效信号约为 7.5 倍。手动曝光已验证，尚无自动曝光或镜头标定。标准子设备已编译，实机使用的是诊断模块。
