# 内核与设备驱动

本目录包含 Linux 7.4 移植所需的差异文件和外置模块。构建时所需的寄存器表生成器、固件提取工具与驱动放在一起。手机上运行的服务和脚本见 [userspace](../userspace/)。

## 内核构建

在 Linux 源码目录依次应用 [cannon.patch](cannon.patch)、[USB 中断补丁](usb-irq.patch)、[USB 主机时钟补丁](usb-runtime.patch)、[显示电源管理补丁](display/runtime-pm.patch)、[显示同步补丁](display/vblank.patch)、[面板时序补丁](display/refresh.patch)、[外围时钟补丁](idle-gates.patch) 和 [UFS 空闲门控补丁](ufs-idle.patch)，以 [cannon.config](cannon.config) 为基础配置。[cannon-linux.dts](cannon-linux.dts) 和对应 DTB 是基础设备树。按 [DDR 驱动说明](ddr/)内建 MT6853 内存带宽管理。按目标功能合并 [相机](camera/)、[视频](video/) 和 [microSD](sd/) 的补丁、配置与节点，再生成整机 DTB。内核从 arm64 的 head.S 内嵌 DTB，更新后需重新汇编 head.o 并链接 Image。

MT6853 的 UFS 驱动按 Auto-Hibern8 定时器向上取整到毫秒，再加 5 毫秒设置时钟门控延迟。当前设备的链路定时器为 1 毫秒，门控延迟配置为 6 毫秒，实际执行受内核时钟节拍和工作队列调度影响。未启用自动链路休眠时保留 10 毫秒默认值。

Cannon 在 USB 设备模式启动时保留 PHY 和设备侧时钟，关闭主机侧时钟。首次请求 OTG 主机模式时，内核恢复时钟并注册 xHCI。此后即使切回设备模式，主机控制器仍保留到重启，避免在外设活动期间移除控制器。

显示电源管理补丁让 DSI、MIPI-TX 和显示互斥控制器按需持有 DISP 电源域。DRM 首次关闭显示管线时，驱动解除启动阶段的供电保持。相机、编解码器或其他消费者仍在工作时，内核会继续供电。仅将背光亮度调为零不会关闭显示管线。MT6853 多媒体门控时钟的状态查询使用内核引用计数，避免访问断电寄存器。

保留 `clk_ignore_unused`。Cannon 在 INFRACFG 注册前检查设备树，关闭没有消费者的 SPI1、3、5、6、7 分支。通用 PWM 还要求接口时钟已开启且输出寄存器为零。SPI0、惯性传感器 SPI2、触摸 SPI4、显示 PWM 和共享父时钟保持原有控制方式。新增外设应在设备树声明时钟依赖。

从仓库根目录构建外置模块。令 `KDIR` 指向已完整构建的内核目录，`VENDOR_SRC` 指向含 `drivers/misc/mediatek` 的厂商源码根目录。两者都用绝对路径。

```sh
export ARCH=arm64 LLVM=1
make -C "$KDIR" M="$PWD/kernel/wifi/pmic" VENDOR_SRC="$VENDOR_SRC" modules
make -C "$KDIR" M="$PWD/kernel/gauge" \
  KBUILD_EXTRA_SYMBOLS="$PWD/kernel/wifi/pmic/Module.symvers" modules
```

按键和触控中断就绪后，空闲检查间隔为 64 毫秒。首次确认触控中断后，触控检查间隔延长至 250 毫秒。电源键和音量键两路都确认后，按键检查也延长至 250 毫秒。发现漏报后缩短检查间隔，操作期间仍使用快速采样。电源键模块还负责分发 [耳机插拔中断](audio/machine/)，应先于声卡加载。

触控固件和 GPU 覆盖层需要先生成 C 头文件。从仓库根目录调用各自的构建脚本即可。

```sh
bash kernel/input/build-modules.sh "$KDIR"
bash kernel/gpu/build-modules.sh "$KDIR"
```

## 依赖顺序

- PMIC 导出电量计与相机供电使用的符号。[充电驱动](charge/)还负责 MT6360 上的灯、OTG 和卡槽供电。
- [Wi-Fi](wifi/) 和 [蓝牙](bt/) 依赖厂商连接栈。WLAN 在既有移植补丁之后应用 [calibration.patch](wifi/calibration.patch)，启用 CFG_WLAN_ASSISTANT_NVRAM。再应用 [default-ps.patch](wifi/default-ps.patch)，注册无线设备时保留 cfg80211 的默认省电标志。站点模式下默认使用固件 Fast PSP，仍接受 NetworkManager 和 iw 的显式设置。[GNSS](gnss/) 与 [FM](fm/) 需要在同一次 WMT 构建中启用对应功能。
- [传感器](sensors/)的硬件总线也为[音频功放](audio/amp/)提供 I²C6，先注册总线，再加载功放。
- [相机接收端](camera/rx/)与[视频编解码](video/)依赖整机设备树中的电源域、时钟及内存映射。设备树和模块需成套部署。

## 标准硬件接口

- CPU PMUv3 和 DynamIQ DSU 使用 Linux perf 子系统。按 `/sys/bus/event_source/devices/` 中的设备名和事件列表选择计数器。DSU 统计整个共享单元，不能按单个进程归因。
- 四个相机各自提供一个固定的 V4L2 输入，索引为 0。使用 `VIDIOC_ENUMINPUT` 获取名称，读取 `V4L2_CID_CAMERA_ORIENTATION` 区分前后摄，通过 `V4L2_EVENT_CTRL` 订阅控制变化。选择不同镜头时打开相应的视频节点。
- `/sys/class/power_supply/battery/power_now` 和 battery 对应的 hwmon `power1_input` 以微瓦表示电池端净功率。驱动按相邻采样的电压和电流计算，正值表示充入，负值表示放电。插电时该值不代表整机输入功率。

## 看门狗状态

通过 `/sys/class/watchdog/watchdog0/` 的 `identity`、`state`、`timeout`、`bootstatus` 和 `nowayout` 属性查询硬件看门狗，无需打开设备文件。启用这些只读属性不会自动启动看门狗。直接打开 `/dev/watchdog0` 可能开始倒计时，需要由负责定时喂狗的程序管理。

Cannon 的 DSI 管线串联 OVL0_2L 和 OVL0，只有前者向 DRM 报告垂直同步。显示同步补丁关闭下游 OVL0 遗留的帧完成中断，保留两级图层处理。面板时序补丁保持 1200 Mbps 的 DSI 单通道速率和水平时序，将垂直前肩设为 329 行。DRM 模式为 1080×2340、60 Hz。
