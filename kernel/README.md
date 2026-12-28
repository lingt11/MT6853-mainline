# 内核与设备驱动

本目录包含 Linux 7.4 移植所需的差异文件和外置模块。构建时所需的寄存器表生成器、固件提取工具与驱动放在一起。手机上运行的服务和脚本见 [userspace](../userspace/)。

## 内核构建

在 Linux 源码目录依次应用 [cannon.patch](cannon.patch)、[USB 中断补丁](usb-irq.patch)、[USB 主机时钟补丁](usb-runtime.patch)、[USB 中断与电源管理补丁](usb-lifetime.patch)、[显示电源管理补丁](display/runtime-pm.patch)、[显示同步补丁](display/vblank.patch)、[面板时序补丁](display/refresh.patch)、[显示中断初始化补丁](display/early-irq.patch)、[显示回调生命周期补丁](display/irq-lifetime.patch)、[显示中断门控补丁](display/irq-power.patch)、[外围时钟补丁](idle-gates.patch)、[基础总线时钟补丁](infra-clocks.patch)、[UFS 空闲门控补丁](ufs-idle.patch) 和[异常恢复补丁](reliability.patch)，以 [cannon.config](cannon.config) 为基础配置。[cannon-linux.dts](cannon-linux.dts) 和对应 DTB 是基础设备树。按 [DDR 驱动说明](ddr/)内建 MT6853 内存带宽管理。按目标功能合并 [相机](camera/)、[视频](video/) 和 [microSD](sd/) 的补丁、配置与节点，在相机和视频时钟补丁之后应用[局部门控补丁](local-clocks.patch)，再生成整机 DTB。内核从 arm64 的 head.S 内嵌 DTB，更新后需重新汇编 head.o 并链接 Image。

保留 `clk_ignore_unused`，新增外设需在设备树中声明时钟依赖。最终设备树的 `linux,initrd-end` 须与压缩后的 initramfs 长度匹配。

从仓库根目录构建外置模块。令 `KDIR` 指向已完整构建的内核目录，`VENDOR_SRC` 指向含 `drivers/misc/mediatek` 的厂商源码根目录。两者都用绝对路径。

```sh
export ARCH=arm64 LLVM=1
make -C "$KDIR" M="$PWD/kernel/wifi/pmic" VENDOR_SRC="$VENDOR_SRC" modules
make -C "$KDIR" M="$PWD/kernel/gauge" \
  KBUILD_EXTRA_SYMBOLS="$PWD/kernel/wifi/pmic/Module.symvers" modules
```

先加载 PMIC 模块。CPUFreq 从两个共享 OPP 表生成频率列表，GPU 使用 Panfrost 的 OPP 表。核心和 SRAM 调压依赖 `cannon_battery` 提供的六条 Regulator 电源轨，须同步更新设备树、PMIC、CPUFreq 和 GPU 模块。按键和[耳机检测](audio/machine/)分别接收 MT6359P 子中断，不要求彼此的加载顺序。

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

## 异常恢复

启动器提供匹配的保留内存时，ramoops 记录内核控制台和异常信息。重启后可在 `/sys/fs/pstore/` 查找可恢复的记录。留存取决于复位方式和启动器对该内存的处理，不能保证跨重启保留。记录可能含敏感信息，仅供管理员访问。

Cannon 默认由内核维护 30 秒硬件看门狗。`/sys/class/watchdog/watchdog0/hardware_running` 读取硬件使能位。内核代管时 `state` 可以显示 `inactive`，`timeleft` 根据最近一次内核写入喂狗寄存器的时间估算剩余秒数，首次写入前返回零。打开 `/dev/watchdog0` 将接管喂狗责任。需要关闭自动启动时使用内核参数 `mtk_wdt.cannon_autostart=0`。

硬锁死触发 panic，重启延时由 `panic=` 指定。软锁死、工作队列停滞和持续阻塞的任务只记录告警。未启用通用 hung task 检测时，Cannon 使用独立的有限容量表跟踪不可中断等待，不改变外置模块依赖的任务结构。
