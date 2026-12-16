# Redmi Note 9 5G · MT6853 mainline

[下载 v26 预发布构建](https://github.com/lingt11/MT6853-mainline/releases/tag/v26) · Xiaomi cannon · arm64 · Linux 7.4.0-rc6 #35

**v27 本地整合构建（尚未发布）已刷入测试机并验证启动、内置扬声器和蓝牙配对/A2DP Sink。** [上一版 v26](https://github.com/lingt11/MT6853-mainline/releases/tag/v26)

## v27 变更

- 集成 MT8192 AFE 时钟和电源域、MT6359 codec 以及 MT6359 audio MFD / machine card，内置扬声器经 LINEOUT L 驱动 AW87519。
- 移植 vendor 的 MT6359 HPSPK（LoudSPK Playback）路径，并补齐 MTKAIF 校准、VAUD18（MT6359P `0x1c9a`）和 ADDA 混音开关。
- 启用 BlueZ HCI/蓝牙核心支持，验证与主机配对；BlueALSA 提供 A2DP Sink，主机音频可经蓝牙输出到手机扬声器。
- 内屏改由主线 `CONFIG_DRM_MEDIATEK`（`mediatek-drm`）接管，替代 SimpleDRM + `cannon_display.ko`：新增 mmsys/mutex、`clk-mt6853-mm`、OVL/RDMA、DSI、MIPI D-PHY（含 lane 控制）、j22_43_03_0b_vdo 面板驱动与显示 DTS 节点；已在本机实测进入桌面。
- 显示底层补齐：MT6853 SMI common/LARB、M4U IOMMU 与显示 `iommus`、DIS 电源域（含 `DISP_SEL`/SMI 时钟）、`pinctrl-mt6853`、面板 reset/bias 控制与 LM36273 bias 导出、MT6853 视频模式 VM-command 与面板 DCS 初始化；实测电源键灭屏/唤醒后桌面正常恢复。
- 修复 UFS 热重启与资源清理：`ufs-mediatek` 增加 MT6853 INFRACFG_AO 的 UFSHCI/UniPro/UFSCPT 软件复位；UFS DTS 补上 `ufs-clk`/`ufs-unipro-clk`/`ufs-mp-clk`/`ufs-crypto-clk` 并删除 probe 里的 raw 门控 hack；UFS 节点的 `vdd-hba/vcc/vccq/vccq2` 供电用 `regulator-fixed` 建模（3.0V/1.2V/1.8V，always-on），`reboot` 与 `fastboot reboot` 后可正常挂载 rootfs/home 进入 Ubuntu，不再需要断电冷启动。
- 修复外置模块加载异常：`CONFIG_MODVERSIONS` 下启用 `CONFIG_DMA_CMA=y` 会改变 `struct device` 结构布局，旧模块会 CRC 不匹配或按旧偏移 Oops；已重新编译全部外置模块并同步 ramdisk 模块树。
- 重编并同步树内 sound/bluetooth 模块及 audio/bt 外置模块；Bluetooth 启动脚本改为直接 `modprobe` 当前模块且不再依赖 wlan0。
- USB 的 `mtu3` 节点显式引用并启用 CCF 时钟（`infracfg` SSUSB/XHCI、`topckgen` USB mux），避免仅靠 raw 门控写；`pd_ignore_unused` 已从 bootargs 移除并验证，Wi-Fi/connsys 等仍有未认领时钟，因此当前仍保留 `clk_ignore_unused`。
- 面板 ESD 周期检测代码保留但**已关闭**（原实现每 5 秒停视频读 DCS `0x0A`，避免周期性中断视频；如需可恢复）。
- GPU 稳定性：Panfrost 上电前对 MFG 域执行下电/上电复位；检测到 Mali-G57 的 `HW_ISSUE_TTRX_3076` GPU fault 时立即调度 GPU reset。GPU OPP 已恢复完整 390–950 MHz 表，simple_ondemand 调频；950 MHz 下 2 分钟 GLES 压力测试无 GPU fault/timeout。运行时自动断电默认关闭（`pd_off=false`），避免空闲后 MFG 域重新上电导致 `AS_ACTIVE bit stuck` / 长时间运行后黑屏，上电前的强制复位仍保留。
- 温控：启用 `CONFIG_DEVFREQ_THERMAL`，GPU 节点加 `#cooling-cells`，Panfrost 注册标准 devfreq cooling device 并绑定到 `cannon-gpu` 温区（75/85/95°C 分别限制 700/515/390 MHz）；移除外置重复的 `cannon-mali` cooling；`consys` 增加 `#thermal-sensor-cells` 和 `wifi-thermal` 温区，WMT 热区注册成功。
- Wi‑Fi 校准恢复：设备原始校准在 `nvdata` 分区（`/dev/sdc10`）的 `/APCFG/APRDEB/WIFI`；Ubuntu 的 initramfs `wifi-start` 在加载 `wlan_drv_gen4m` 后、加载 `cannon_wifion` 触发 `wlanProbe` 前，通过 `/dev/wmtWifi` 的 `WR-BUF:NVRAM` 写入本机校准文件，恢复 TX/RX 功率、国家码和 MAC 等参数；校准文件按设备保存在 ramdisk，不进入仓库。
- 自动锁屏背光：`cannon_bl` 在保留 LED 兼容接口的同时注册标准 backlight 设备 `/sys/class/backlight/cannon-bl` 并关联 GPU 设备；`mtk_dsi` 在 bridge atomic disable/enable 时调用 `cannon_lm36273_backlight_set(0/1)`，DPMS 熄屏/唤醒会在内核显示路径同步关/开背光；`cannon-init.sh` 的 `backlight_guard` 仍作为回退。Denial 启动日志确认 `Denial brightness registered the kernel backlight provider outputs=1`。
- USB 复合设备：`CONFIG_USB_CONFIGFS_MASS_STORAGE=y`，`usb-mode.sh disk` 现在以 `acm.usb0 + mass_storage.0` 复合方式提供 USB 磁盘并保留 ACM 串口；USB 耳机模式由 `usb-audio-bridge` 把 UAC2 capture 路由到 cannonmt6359 扬声器。
- 用户态网络/音频：WiFi 改由 NetworkManager + 标准 `wpa_supplicant.service` 管理，只保留硬件、NVRAM 校准和 MAC 上电脚本；root 会话的 PipeWire/WirePlumber/pipewire-pulse 在 Denial 启动前拉起，修复 Denial 音频输出设备不可用。
- 详见 [audio/README.md](audio/README.md)。3.5mm 耳机未单独实测；典型手机→蓝牙耳机 A2DP Source 未单独实测。

## 已知未完成项

### 内核/硬件

- **Android 应用兼容（Droidloom）**：内核未启用 `CONFIG_ANDROID_BINDER_IPC` 和 `CONFIG_ANDROID_BINDERFS`（无 `/dev/binderfs`）；当前也未启用 `CONFIG_USER_NS`、`CONFIG_USERFAULTFD`、`CONFIG_DMABUF_HEAPS`、`CONFIG_UDMABUF`、`CONFIG_FUSE_FS`。Droidloom 官方预览包只有 Ubuntu/Debian/Fedora x86_64 和 Arch Linux ARM aarch64，本机 Ubuntu aarch64 未安装；Denial Mobile 官方设备列表也暂无 `cannon`。
- **麦克风/录音**：MT6359 的 ADC/DMIC 只有 mixer 控件，尚未注册 capture PCM，内置麦克风无法录音；手机麦克风→主机的 UAC2 反向桥接也未实现。
- **摄像头、调制解调器、NFC**：尚未移植；移动数据、通话、摄像头和 NFC 不可用。
- **USB 网络（RNDIS）**：内核配置和 USB 网络模式脚本已就绪，但尚未做主机端端到端实测；USB 磁盘和 UAC2 耳机已验证。
- **Wi‑Fi/连接性**：2.4G 连接正常；5G 频段校准后信号仍偏弱（约 -83 dBm），稳定性未解决。`WMT_SOC.cfg` 缺可选字段（`coex_wmt_antsel_invert_support`、`coex_wmt_epa_elna`、`wifi_config`）的解析报错和 `cannon-emi region 26 -> -4` 日志仍在。
- **UFS**：仍有 `dme-set: attr-id 0x15d4 val 0x3 failed` 的无害告警；标准 reset/PHY/MPHY 和 runtime PM/clk gating/crypto/FDE/WB/MCQ 未补全。
- **时钟/电源域/DTS**：`clk_ignore_unused` 仍保留；connsys/Wi‑Fi 使用 raw/fake clocks，未全部纳入 CCF；MT6853 原生 topckgen/infracfg 时钟驱动、connectivity DTS 主线化未完成。
- **显示**：启动早期 (约 0.2s) 仍有约 10 条 LK framebuffer 旧 IOVA 的显示 IOMMU fault；overlay 应用时仍有 `memory leak will occur if overlay removed` 警告（当前不卸载 overlay，无实际泄漏）。面板 ESD 周期检测关闭。
- **电池/充电**：电池温区只有温度上报，没有 trip/cooling；充电/电池热策略仍为实验实现。
- **系统休眠**：suspend/s2idle 在显示/GPU/UFS 改动后未验证。
- **GPU/热**：950MHz 只做了约 2 分钟压力测试，尚未验证数小时高温/游戏场景；真实 `HW_ISSUE_TTRX_3076` fault 下的 reset 恢复未做真实故障验证。
- **存储**：`/dev/sdc59` (userdata) 启动时有 ext4 `bad block bitmap checksum` 警告，当前读写正常，尚未执行文件系统检查/修复。

### 音频/外设验证缺口

- 3.5mm 耳机未单独实测。
- 手机→蓝牙耳机 A2DP Source 未单独实测（A2DP Sink 已验证）。

> 镜像依赖测试机的分区 UUID、LVTS 校准值、PMIC 和开机显示布局。需要已有 Ubuntu 根文件系统及可执行的 /usr/local/sbin/cannon-boot。请先保存原 boot 和数据备份。继承自 v21 的 /home/ubuntu.do-install 标志会在启动时用 /home/ubuntu-root.img 覆写根分区，正常启动前务必确认该标志不存在。/home/ubuntu.use-image 用于选择 loop 镜像。

## v26 变更

- 开启 suspend-to-idle。默认不自动休眠。电源键通过 PMIC 轮询，触摸轮询随系统冻结。首次手动测试可用 `sh tools/test-suspend.sh`，需在原机 Ubuntu 上用 root 执行。会中断服务并短暂熄屏。定时唤醒默认 15 秒，依赖内核计时和工作队列正常运行，测试时请留人配合恢复。
- 新增 [电池只读扩展](gauge/cannon_gauge.c)，提供 battery/status 和 battery/capacity。电流绝对值超过 100 mA 时不提供电压估算。保留原充电控制策略，估算值不参与控制。
- 集成 [Wi-Fi 重传去重](wifi/retry.patch)。gen4m 必须以 `WIFI_IP_SET=3` 编译，才能匹配本机 `WIFI_RAM_CODE_soc2_0_3c_1.bin` 固件（默认 `1` 会加载错固件并卡在 `wlanSetChipEcoInfo`/`TOP_HVR`）。原机 #28 在线测试中，手机到网关与电脑到手机分别 150 次 ping 均无丢包和重复，80 组 UDP 双向回显正常。更弱信号环境待测。

## 既有功能及验证范围

| 功能 | 实测范围和限制 |
|---|---|
| USB ACM + UAC2 | 同时提供串口和 48 kHz、双声道、16 bit 音频。手机与电脑双向实传约 4 秒，测试序列匹配。v26 在首次绑定时配置，初始化失败尝试回退 ACM。 |
| CPU 和 GPU 温控 | 先加载 CPUFreq，再加载带热降频的 cannon_soc，失败保留旧温度监测。GPU 使用 LVTS3-0 和 devfreq QoS。三档上限和恢复已验证，没有进行高温触发测试。 |
| 背光 | I²C7 LM36273，兼容 /sys/class/leds/lcd-backlight/brightness，同时注册标准 /sys/class/backlight/cannon-bl（parent=13000000.gpu），范围 0–2047。`CONFIG_BACKLIGHT_CLASS_DEVICE=y`，Denial 亮度 provider 可识别（outputs=1），锁屏/DPMS 可控制背光；已验证关灯和亮度回读，不切断面板供电。 |
| RTC | MT6359P 通过电池驱动共享 PMIC 访问。#29 未开启 RTC_CLASS，/dev/rtc0 提供读写时间 ioctl。已校准本机 RTC，启动时用 UTC 恢复未初始化的系统时间。 |
| Wi-Fi | 在启动驱动前读取本机 /etc/wifi-mac 配置 Gen4m，在关联前再次核对。实测重新关联、DHCP 和 SSH 通过。未打包个人网络配置。EMI 权限返回 -4 仍待查。 |
| 显示与输入 | [主线 mtk-drm](display/README.md) 接管内屏 1080×2340（DSI 固定 1200 Mbps，SMI/IOMMU/pm-domain/pinctrl/面板休眠唤醒已补齐），[触摸和按键](input/README.md) 已验证。 |
| 音频 | v27 集成 MT8192 AFE + MT6359 + AW87519，扬声器已实机确认；3.5mm 耳机未单独实测。用户态模块和启动脚本见 [audio/README.md](audio/README.md)。 |
| 蓝牙 | BlueZ 5.72/HCI 开机自启；与主机配对已验证；BlueALSA A2DP Sink（host→phone）已验证。典型 phone→蓝牙耳机 A2DP Source 未单独实测。 |

[CPUFreq](cpufreq/README.md) 使用 schedutil，[GPU](gpu/README.md) 使用 simple_ondemand。CPUIdle 已开启，系统休眠待测。充电管理仍为实验实现。Ubuntu 的 Chromium GPU 面板需要独立的用户态组件，见 [Ubuntu 配套说明](ubuntu/README.md)。

## 下载和复核

将 Release 的七个附件放在同一目录，运行 `sha256sum -c SHA256SUMS`。cannon-v26.img 是完整 boot 镜像，Image.gz、ram26.gz 和两份设备树文件供单独检查。用本版本的 `python3 extract.py /path/to/cannon-v26.img` 可校验并提取前两项，会覆盖当前目录的同名文件。旧镜像使用对应 tag 的提取工具。

## 重打包

复现本次构建使用 Python 3.14、GNU cpio 和 dtc。使用已发布的 v26 作为基底，不依赖本地私有目录。工具校验输入、替换启动脚本、更新 linux,initrd-end 和内嵌 DTB，保留原有 Android DT 表并重新计算 boot 摘要。

```sh
python3 tools/pack.py /path/to/cannon-v26.img out
(cd out && sha256sum -c SHA256SUMS)
```

使用匹配的 Linux #29 构建树和电池模块符号表，可以重新编译并替换本版五个驱动。构建树需包含完整 Module.symvers。不同工具链可能改变产物哈希。

```sh
bash tools/build-modules.sh /path/to/kernel12 /path/to/pmic/Module.symvers modules26
python3 tools/pack.py /path/to/cannon-v26.img out --modules modules26
```

基础内核来自 Linux 7.4-rc6，使用 kernel/cannon.patch、kernel/cannon.config 和源码根目录的 cannon-linux.dtb，构建参数 ARCH=arm64 LLVM=1。修改 `kernel/cannon.config`（尤其是会改变结构体布局的选项，如 `CONFIG_DMA_CMA`）后，必须 clean 重编全部外置模块并同步 ramdisk 模块树，否则 `CONFIG_MODVERSIONS` 会拒绝加载或旧结构偏移导致 kernel Oops。无线移植基于 [AOSP-on-Cannon 5750945](https://github.com/AOSP-on-Cannon/kernel_xiaomi_cannon/tree/575094594b964272449ad3f33b56359f574426ce) 和按顺序应用的 wifi/port.patch、wifi/retry.patch。完整上游源码、厂商树、Ubuntu 系统和 Wi-Fi 固件需另备。打包工具复用基底镜像里的旧驱动和 BusyBox，不提供从空目录构建完整发行版的流程。

在本地 workspace（同时含 `codex/work/kernel12`、`codex/work/vendor12` 和本仓库）中，可用 `tools/rebuild-all.sh` 一次完成：编译 DTB、clean 重建 Image.gz 和树内模块、`modules_install`、clean 重编全部外置/音频/蓝牙/Wi-Fi 模块并同步 staging 与 ramdisk 模块树、depmod。该脚本会覆盖 `kernel/cannon-linux.dtb` 和 staging 模块树；不要在校验过的镜像上直接重跑，除非准备重新打包刷机。
