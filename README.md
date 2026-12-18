# Redmi Note 9 5G · MT6853 mainline

Xiaomi cannon · arm64 · Linux 7.4.0-rc6

## 仓库内容

- `kernel/`：Linux 7.4-rc6 的 MT6853 补丁、`cannon.config`、`cannon-linux.dts`、`cannon-linux.dtb`。
- `audio/`、`backlight/`、`bt/`、`charge/`、`cpufreq/`、`display/`、`gauge/`、`gpu/`、`input/`、`rtc/`、`soc/`、`wifi/`：外置内核模块源码、设备树 overlay 和构建脚本。
- `ramdisk/`：initramfs 的 `init`、`usb-init`、`wifi-start`、`cannon-stage2`。
- `cannon-support/`：Arch 用户态支持包源码（Wi-Fi、音频、USB 桥、zram、辅助工具和 UCM2）。
- 修改内核配置后必须 clean 重编全部树内/外置模块并同步 ramdisk 模块树，避免 `CONFIG_MODVERSIONS` 不匹配或结构布局不一致。

## 已完成适配

- **显示与背光**：正常
- **音频、麦克风**：正常
- **蓝牙**：正常
- **Wi‑Fi**：2.4G网络下上下行约20 Mbps，没有验证是天线老化还是驱动问题
- **USB**：正常
- **UFS**：正常
- **GPU**：视频解码正常，部分游戏出现花屏
- **电池/RTC/充电**：电池老化严重，所以做了充电保护，按需修改
- **侧键**：正常
- **CPU 调频**：正常

## #146 真机验证

- 补齐六个 A55 与两个 A76 的 CPU 拓扑，开启 SCHED_MC 和 UCLAMP_TASK。每 MHz 相对容量沿用主线 MT8192 同代核心的 427/1024，属于估计值。按实际最高频率归一化后，手机报告 355/1024。
- 开启 PERF_EVENTS、UPROBE_EVENTS 和 BPF_EVENTS。Android 开机完成，UprobeStats 加载 25 个程序。C 与 Rust Binder 的 task_struct 共有 182 个同名字段的偏移一致，mm 偏移为 0x458。
- WMT 在 STP 就绪后才提交每日校时，成功后记录同步时间。本次启动未复现原校时超时。电量计支持[手动指定实测满充容量](gauge/README.md)，未指定时沿用 5000 mAh。
- Arch 的独立模块目录、启动补丁和 USB 中断调频设置见 [Arch 部署说明](arch/README.md)。实机使用了该补丁。通用 init 保留原有模块加载方式。

## #147 真机验证

- 启用标准 RTC class：`CONFIG_RTC_CLASS=y`、`CONFIG_RTC_SYSTOHC=y`、`RTC_SYSTOHC_DEVICE="rtc0"`。`CONFIG_RTC_HCTOSYS` 保持关闭：cannon_rtc 由 initramfs 后期加载，且硬件 RTC 初始值无效，不能让内核在校验前覆盖系统时间。
- `cannon_rtc` 改为基于 `platform_device` 的 `rtc_class_ops` 驱动，保留 PMIC 快照一致性、互斥锁、日期范围、失败处理和 Fastboot 重启通知；移除旧 misc 设备注册。
- Arch 启动早期由 `/usr/lib/cannon/clock boot` 读取 RTC（旧 `/usr/local/lib/cannon-rtc24/clock` 保留为兼容文件），仅在系统时钟未初始化且 RTC 日期有效时推进；联网后仍由系统网络校时。
- 真机验证：`/sys/class/rtc/rtc0` 名称为 `platform cannon-rtc`，`/dev/rtc0` 为 RTC class 字符设备，`hwclock --show --utc` 成功；首次启动后 RTC 被 SYSTOHC 更新，再次重启时 `clock boot` 日志显示 RTC 与系统时间一致。Fastboot 通知路径本阶段未触发。

## 内核（Kernel）

基础内核来自 Linux 7.4-rc6，使用 `kernel/cannon.patch`、`kernel/cannon.config` 和 `kernel/cannon-linux.dtb`，构建参数为 `ARCH=arm64 LLVM=1`。

将 `kernel/cannon.patch` 应用到 Linux 7.4-rc6 对应源码树，使用 `kernel/cannon.config` 作为配置，并编译 `kernel/cannon-linux.dts` 生成 DTB；按 `ARCH=arm64 LLVM=1` 构建 Image.gz 和树内模块。由于启用了 `CONFIG_RUST=y`，构建机需要 `rustc` 1.100、`bindgen` 0.73.2 和 `rust-src` 组件。

外置模块目录内附各自 Makefile，可针对同一内核构建树执行 `make ARCH=arm64 LLVM=1 M=<模块目录> modules`；带符号依赖的模块按各目录 Makefile 传入 `KBUILD_EXTRA_SYMBOLS`。修改 `kernel/cannon.config` 后必须 clean 重编全部树内/外置模块并同步 ramdisk 模块树，否则可能出现 `CONFIG_MODVERSIONS` 不匹配或结构布局不一致。

`cpufreq/cannon_cpufreq.c` 的 `transition_latency` 当前为 2 ms，schedutil 的 `rate_limit_us` 对应为 3 ms；改回较小值会让 `sugov` 在内核负载波动时明显升高。

无线移植基于 AOSP-on-Cannon 5750945，并依次应用 `wifi/port.patch`、`wifi/retry.patch`、`wifi/netdev.patch`、`wifi/ht24.patch`、`wifi/utc-ready.patch`；厂商 Wi‑Fi 驱动、固件、WMT 符号、完整上游源码和手机根文件系统需自行准备。

Cannon 默认关闭 2.4 GHz 的 VHT 扩展，保留 5 GHz VHT。需要恢复原先的 2.4 GHz 扩展时，在驱动读取的 `wifi.cfg` 中设置 `VhtIeIn2G 1`，重新加载驱动后生效。可在 `/proc/net/wlan/cfg` 查看 `D:VhtIeIn2G`。

## ramdisk（initramfs）

`ramdisk/` 维护 initramfs 脚本（`init`、`usb-init`、`wifi-start`、`cannon-stage2`），initramfs 内的模块树来自内核和外置模块构建产物。它与内核分开构建：修改 `ramdisk/` 脚本或替换模块不需要重编内核，但修改内核配置/模块后必须重编并同步 ramdisk 中的对应 `.ko`。

启动时 `init` 挂载 devtmpfs/proc/sysfs/configfs，调用 `/usb-init` 创建 ACM+UAC2 gadget，加载基础、PMIC、GPU、输入和调频模块；检测到 Arch rootfs 后把 ramdisk 的 `/wifi13` 复制为 rootfs 的 `/cannon13`，再 `switch_root`。因此更新外置模块时，除 ramdisk 内的副本外，还要同步手机 rootfs 中的 `/cannon13/`、`/usr/lib/modules/<release>/extra/` 和 `/usr/local/lib/cannon-*` 对应副本。

ramdisk 是 gzip 压缩的 newc cpio。重新打包时，boot 镜像头里的 `ramdisk_size` 必须等于压缩后的实际字节数，内核使用的设备树 `linux,initrd-end` 必须等于 `0x47c80000 + ramdisk_size`。**只替换模块导致压缩长度变化时，不能只改 boot 镜像头**：实测 ramdisk 比旧版长 133 字节而 `linux,initrd-end` 仍是旧长度时，内核会截断压缩流末尾，最后被打包的 `wmt_drv.ko` 尾部被截断，`wifi-bringup` 报 `Invalid module format`，Wi‑Fi 和依赖网络的面板都无法启动。当前已验证的 #147 boot 镜像 ramdisk 压缩长度为 `4,787,587` 字节，对应 `linux,initrd-end = 0x48110d83`（`0x47c80000 + 4,787,587`）；若替换模块后压缩长度变化，请重新压缩/补齐到约定长度，或同步更新 boot 镜像头和实际使用的设备树中的 `linux,initrd-end`。修改后重启可核对 `/cannon13/wmt_drv.ko` 能 `modinfo`，以及 `/sys/devices/system/cpu/cpufreq/schedutil/rate_limit_us` 是否为 `3000`。
## 从源码到可用部署（#147）

仓库提供内核补丁、外置模块源码、initramfs 脚本和 Arch 根文件系统配套文件，但**不包含**厂商 Wi-Fi 完整源码、固件、设备私有校准/NVRAM、完整根文件系统或 bootloader。

1. 获取 Linux 7.4-rc6 源码，应用 `kernel/cannon.patch`，使用 `kernel/cannon.config` 构建内核和树内模块；`CONFIG_RUST=y` 需要对应 Rust/bindgen 工具链。
2. 按 `wifi/README` 的补丁顺序准备厂商 Wi-Fi 源码（`port.patch`、`retry.patch`、`netdev.patch`、`ht24.patch`、`utc-ready.patch`）并构建外置模块；准备好的厂商源码、私有固件和根文件系统不随本仓库分发。
3. 按 `audio/`、`charge/`、`gauge/` 等目录的 Makefile 构建其余外置模块。修改 `kernel/cannon.config` 后必须 clean 重编所有树内/外置模块，并用 `arch/render.sh` 生成当前版本的 Arch 启动文件。
4. 将版本化模块树、`load-gauge`、`load-rng` 及校验文件放入目标根文件系统 `/usr/lib/cannon-<版本>/`；按 `arch/README.md` 部署 `cannon-boot`、`clock`、`mac`、`usb-irq` 和 systemd 单元。通用用户态文件可通过 `cannon-support/` 构建安装包。
5. 将 `arch/modules.patch` 应用到 `ramdisk/init` 后重新打包 initramfs；同步 boot 镜像头和 DTB 的 `linux,initrd-end`。现有 `tune147/pack147.py` 是基于已验证 #146 boot 镜像的**增量打包**，不是从零完整构建 boot 镜像。
6. 保留已验证的上一版 boot、模块目录和旧脚本作为回退。部署 boot 镜像前需确认目标分区、镜像校验值、回退镜像和中断窗口。

详见 [Arch 部署说明](arch/README.md)、`cannon-support/README.md` 和 `kernel/`、`ramdisk/` 说明。

