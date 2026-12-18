# Redmi Note 9 5G · MT6853 mainline

Xiaomi cannon · arm64 · Linux 7.4.0-rc6

本仓库只维护当前最终的**内核侧**内容和 `ramdisk/`：内核补丁、设备树/config、外置内核模块和 initramfs 脚本。内核与 ramdisk 分开构建、分开打包；仓库不包含手机用户态配置、面板、Denial/NetworkManager/PipeWire 配置或发布镜像。

## 仓库内容

- `kernel/`：Linux 7.4-rc6 的 MT6853 补丁、`cannon.config`、当前 `cannon-linux.dts` 和 `cannon-linux.dtb`。
- `audio/`、`backlight/`、`bt/`、`charge/`、`cpufreq/`、`display/`、`gauge/`、`gpu/`、`input/`、`rtc/`、`soc/`、`wifi/`：外置内核模块源码、设备树 overlay 和构建脚本。
- `ramdisk/`：initramfs 的 `init`、`usb-init`、`wifi-start`、`cannon-stage2`。
- 修改内核配置后必须 clean 重编全部树内/外置模块并同步 ramdisk 模块树，避免 `CONFIG_MODVERSIONS` 不匹配或结构布局不一致。

## 已完成并验证

- **显示与背光**：`CONFIG_DRM_MEDIATEK` 接管 1080×2340 内屏，补齐 mmsys/mutex、OVL/RDMA、DSI、MIPI D-PHY、SMI/LARB、M4U IOMMU、DIS 电源域、pinctrl 和 `j22_43_03_0b_vdo` 面板驱动。LM36273 注册标准背光设备，面板 prepare/disable 与 DCS 点亮按顺序控制背光；DSI VM 命令带 FIFO 长度边界检查。实机验证 DPMS 关/开和背光亮度变化。
- **音频内核**：MT8192 AFE 时钟/电源域、MT6359 codec、MT6359 audio MFD / machine card、AW87519 扬声器 LINKOUT 路径和 MTKAIF 校准。内置麦克风接 AIN3，`cannon_snd` 默认启用 `Capture_1` 并自动配置 AIN3、ADC/PGA、MTKAIF 和 UL1_CH1/CH2 路由；双声道采集和 `plughw` 单声道采集均已验证。
- **蓝牙内核**：BlueZ HCI 和 MT6359 蓝牙音频路径；STP TX 组帧、有限重试、关闭清理和 HCI down/up 已实机验证。
- **Loom 内核 ABI**：启用 Rust Binder（`CONFIG_RUST=y`、`CONFIG_ANDROID_BINDER_IPC_RUST=y`、`CONFIG_ANDROID_BINDER_DEVICES=""`、`CONFIG_GENDWARFKSYMS=y`、`CONFIG_DEBUG_INFO_DWARF5=y`）；Rust Binder 同时注册 `binder` 与 `binderfs` 兼容文件系统名，供 Droidloom 创建私有 Binder 设备。网络命名空间隔离所需的 `VETH`、`NF_TABLES`（含 `NETFILTER`）及 `SECCOMP_FILTER`、`DMA_SHARED_BUFFER`、`SYNC_FILE`、`DMABUF_HEAPS` 均已启用，`ip link add ... type veth` 实机创建成功。
- **内核配置**：已启用 `USER_NS`、`USERFAULTFD`、`FUSE_FS`、`DMABUF_HEAPS`（system/CMA）、`UDMABUF`、`NETFILTER`、`VETH`、`NF_TABLES`，并保留 Rust Binder、FDE 和 UFS inline crypto 配置。Droidloom 所需的 `NF_CONNTRACK`、`NF_NAT`、`NFT_CT`、`NFT_NAT`、`NFT_MASQ`、`EROFS_FS`（含 ZIP/LZ4）、`BPF_SYSCALL`、`CGROUP_BPF` 与 `BLK_DEV_LOOP_MIN_COUNT=256` 已启用。
- **Arch rootfs 启动**：initramfs 检测到 `/home/archroot` 后从大分区启动 Arch；原 Ubuntu rootfs 保留在 8.5G 根分区作为回退，根分区不覆盖。
- **Wi‑Fi/连接性**：Gen4m 驱动、重传去重补丁；ramdisk 保留 `wifi-start` 的 NVRAM 上传路径。Wi‑Fi 和蓝牙实机启动正常，2.4GHz 和 5GHz 均可连接；EMI 区间校验包含 bounds/APC 检查，BTIF/CCIF 已从 MT8192 infra CCF provider 获取并注册时钟 lookup。
- **USB**：`mtu3` 使用 CCF 时钟；`CONFIG_USB_CONFIGFS_MASS_STORAGE=y`。默认 ACM+UAC2 路径已实机验证；通过 DTB bootargs 传入 `cannon.usb_rndis=1` 时，ACM+RNDIS 绑定成功，主机 `rndis_host` 创建网卡、手机出现 `usb0`，同时保留 ACM 回退。
- **UFS**：`ufs-mediatek` 增加 MT6853 INFRACFG_AO 软件复位，DTS 补齐 UFS 时钟和固定供电建模；复位寄存器使用 W1S/W1C 按位写，新增 `prepare_hce` 在 HCE/DME 前准备，识别 pre-1.8 UniPro 并在 <=G3 请求时跳过不支持项。实机热重启后 root/home 正常挂载。标准 runtime PM、clk gating、`fs_encryption`/`blk_inline_encryption`/`SCSI_UFS_CRYPTO` 配置、inline crypto 与 WriteBooster 能力位、`ufs_sel`/`ufs_fde` 时钟和 clk scaling 已启用并验证基本读写及空闲挂起。
- **GPU/热**：Panfrost MFG 强制复位、完整 390–950 MHz OPP、`HW_ISSUE_TTRX_3076` reset 处理；GPU 温区绑定 devfreq cooling（75/85/95°C 限制 700/515/390 MHz）；增加 cooling 索引和 `freq_table` 保护。
- **电池/RTC/充电**：`cannon_gauge` 只读电量/电流；MT6359P RTC 经 PMIC 共享访问；`cannon_charge` 默认启用 guard，`thermal_guard` 默认开启并注册 `cannon-batt-charge` 温区和 `cannon-chg-inhibit` cooling。
- **电源键**：`cannon_keys` 对 PMIC 读失败清空消抖状态，非 s2idle 挂起被拒绝，模块加载和输入设备注册实机正常。
- **CPU idle**：DTS 只保留有固件交接依据的 `WFI`、`cpuoff_l`、`clusteroff_l`，保留正常 CPU/cluster idle。
- **CPU 调频**：`cannon_cpufreq` 两簇（CPU0–5 / CPU6–7）使用 schedutil，`transition_latency` 当前声明为 2 ms（schedutil 默认更新间隔 3 ms），避免 PMIC VPROC/VSRAM 调压路径在负载波动时被每秒调用上千次、`sugov` 线程长时间占用 CPU。

## #145 真机更新

- 启用 swap、LZ4 zram 和 PSI 内存压力统计。Arch 从 userdata 上的 archroot 启动时不再依赖旧 Ubuntu 的 ext4 UUID。已实测在原 Ubuntu 分区改作交换空间后重启 Arch 和 Droidloom。
- 测试机使用 3 GiB zram（优先级 150）和 8.5 GiB UFS swap（优先级 10）。分区选择和初始化由系统管理员处理，启动脚本不会把 super 自动格式化为 swap。仍安装 Android 的设备需要保留 super。
- 修改配置后需要重新构建全部模块，包括 Rust Binder 对应内核、Wi-Fi、蓝牙、音频、电量及随机数模块。使用独立的模块目录时，需在启动服务前挂载与当前内核匹配的版本。

## #144 真机更新

- Rust Binder 修正了当前 arm64 配置下空 `sched_statistics` 遗失的 64 字节对齐。更换工具链或配置后应复核 C 和 Rust 的 `task_struct` 布局。本次验证了 172 个字段，`mm` 偏移为 0x418。
- 只读 loop 挂载遇到 EBUSY 时，仅对底层只读设备兼容 Android APEX 的打开方式。开启 eBPF JIT、IPv4/IPv6 策略路由和 Panfrost 时间线同步。Arch 上已实测 Droidloom 报告 Android ready。
- Wi-Fi 地址通知先核对网卡操作表，避免把 Android 虚拟 wlan0 的私有数据当作实体网卡数据。两处启动模块副本均须更新，已验证 Android 启动后可新建 SSH 连接。
- `rng/` 提供 MT6853 固件随机数驱动及 #144 所需的外置 rng-core。按下述外置模块方式编译，先加载 `rng-core.ko default_quality=0`，再加载 `cannon_trng.ko`。此配置不给硬件源计入熵。内核已有 HW_RANDOM 时使用内核自带的核心。Android 的 ueventd 需在启动后收到设备通知才能创建 /dev/hw_random。
- DTB 对应该次 Wi-Fi 修正版的 ramdisk。重新打包时须按实际压缩长度更新 `linux,initrd-end`，即起始地址加字节数；具体见下文「ramdisk（initramfs）」。

## 内核（Kernel）

基础内核来自 Linux 7.4-rc6，使用 `kernel/cannon.patch`、`kernel/cannon.config` 和 `kernel/cannon-linux.dtb`，构建参数为 `ARCH=arm64 LLVM=1`。

将 `kernel/cannon.patch` 应用到 Linux 7.4-rc6 对应源码树，使用 `kernel/cannon.config` 作为配置，并编译 `kernel/cannon-linux.dts` 生成 DTB；按 `ARCH=arm64 LLVM=1` 构建 Image.gz 和树内模块。由于启用了 `CONFIG_RUST=y`，构建机需要 `rustc` 1.100、`bindgen` 0.73.2 和 `rust-src` 组件。

外置模块目录内附各自 Makefile，可针对同一内核构建树执行 `make ARCH=arm64 LLVM=1 M=<模块目录> modules`；带符号依赖的模块按各目录 Makefile 传入 `KBUILD_EXTRA_SYMBOLS`。修改 `kernel/cannon.config` 后必须 clean 重编全部树内/外置模块并同步 ramdisk 模块树，否则可能出现 `CONFIG_MODVERSIONS` 不匹配或结构布局不一致。

`cpufreq/cannon_cpufreq.c` 的 `transition_latency` 当前为 2 ms，schedutil 的 `rate_limit_us` 对应为 3 ms；改回较小值会让 `sugov` 在内核负载波动时明显升高。

无线移植基于 AOSP-on-Cannon 5750945，并依次应用 `wifi/port.patch`、`wifi/retry.patch`、`wifi/netdev.patch`、`wifi/ht24.patch`；厂商 Wi‑Fi 驱动、固件、WMT 符号、完整上游源码和手机根文件系统需自行准备。

Cannon 默认关闭 2.4 GHz 的 VHT 扩展，保留 5 GHz VHT。需要恢复原先的 2.4 GHz 扩展时，在驱动读取的 `wifi.cfg` 中设置 `VhtIeIn2G 1`，重新加载驱动后生效。可在 `/proc/net/wlan/cfg` 查看 `D:VhtIeIn2G`。

## ramdisk（initramfs）

`ramdisk/` 维护 initramfs 脚本（`init`、`usb-init`、`wifi-start`、`cannon-stage2`），initramfs 内的模块树来自内核和外置模块构建产物。它与内核分开构建：修改 `ramdisk/` 脚本或替换模块不需要重编内核，但修改内核配置/模块后必须重编并同步 ramdisk 中的对应 `.ko`。

启动时 `init` 挂载 devtmpfs/proc/sysfs/configfs，调用 `/usb-init` 创建 ACM+UAC2 gadget，加载基础、PMIC、GPU、输入和调频模块；检测到 Arch rootfs 后把 ramdisk 的 `/wifi13` 复制为 rootfs 的 `/cannon13`，再 `switch_root`。因此更新外置模块时，除 ramdisk 内的副本外，还要同步手机 rootfs 中的 `/cannon13/`、`/usr/lib/modules/<release>/extra/` 和 `/usr/local/lib/cannon-*` 对应副本。

ramdisk 是 gzip 压缩的 newc cpio。重新打包时，boot 镜像头里的 `ramdisk_size` 必须等于压缩后的实际字节数，内核使用的设备树 `linux,initrd-end` 必须等于 `0x47c80000 + ramdisk_size`。**只替换模块导致压缩长度变化时，不能只改 boot 镜像头**：实测 ramdisk 比旧版长 133 字节而 `linux,initrd-end` 仍是旧长度时，内核会截断压缩流末尾，最后被打包的 `wmt_drv.ko` 尾部被截断，`wifi-bringup` 报 `Invalid module format`，Wi‑Fi 和依赖网络的面板都无法启动。当前已验证的 boot 镜像 ramdisk 压缩长度为 `4,773,497` 字节，对应 `linux,initrd-end = 0x4810d679`（`0x47c80000 + 4,773,497`）；若替换模块后压缩长度变化，请重新压缩/补齐到约定长度，或同步更新 boot 镜像头和实际使用的设备树中的 `linux,initrd-end`。修改后重启可核对 `/cannon13/wmt_drv.ko` 能 `modinfo`，以及 `/sys/devices/system/cpu/cpufreq/schedutil/rate_limit_us` 是否为 `3000`。
