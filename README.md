# Redmi Note 9 5G · MT6853 mainline

Xiaomi cannon · arm64 · Linux 7.4.0-rc6

本仓库只维护**内核侧**（`kernel/`、设备树/config/patch、外置内核模块源码）和 `ramdisk/`。手机用户态脚本、面板、Denial/NetworkManager/PipeWire 配置、发布打包工具及对应说明不在本仓库维护。

## 内核/ramdisk 内容

- `kernel/`：主线 Linux 7.4-rc6 的 MT6853 补丁、`cannon.config`、`cannon-linux.dts` 和 DTB。
- `audio/`、`backlight/`、`bt/`、`charge/`、`cpufreq/`、`display/`、`gauge/`、`gpu/`、`input/`、`rtc/`、`soc/`、`wifi/`、`gnss/`：外置内核模块源码与构建脚本。
- `ramdisk/`：initramfs 的 `init`、`usb-init`、`wifi-start`、`cannon-stage2` 脚本。
- 修改内核配置后必须 clean 重编全部树内/外置模块并同步 ramdisk 模块树，否则 `CONFIG_MODVERSIONS` 可能拒绝加载或按旧结构偏移导致 Oops。

## 内核侧已验证内容

- **显示**：`CONFIG_DRM_MEDIATEK` 接管内屏 1080×2340，补齐 mmsys/mutex、OVL/RDMA、DSI、MIPI D-PHY、SMI/LARB、M4U IOMMU、DIS 电源域、pinctrl 和 `j22_43_03_0b_vdo` 面板驱动；面板 ESD 周期检测已关闭。
- **背光/DPMS**：LM36273 注册标准 `/sys/class/backlight/cannon-bl`（parent 指向 GPU 设备）；J22 面板在 prepare/reset 前先关背光，DCS 点亮成功后开背光，并在 disable/unprepare 先关背光；DSI VM 命令增加 FIFO 长度边界检查。实机验证启动、锁屏 DPMS 关/开（`actual_brightness` 2047→0→2047）。
- **音频内核**：MT8192 AFE 时钟/电源域、MT6359 codec、MT6359 audio MFD / machine card、AW87519 扬声器 LINKOUT 路径和 MTKAIF 校准。
- **蓝牙内核**：BlueZ HCI 和 MT6359 蓝牙音频路径；STP TX 组帧、有限重试、关闭/清理和 HCI down/up 已实机验证；A2DP Sink 用户态部分不在本仓库。
- **Loom 内核 ABI**：启用 Rust Binder（`CONFIG_RUST=y`、`CONFIG_ANDROID_BINDER_IPC_RUST=y`、`CONFIG_ANDROID_BINDER_DEVICES`、`CONFIG_GENDWARFKSYMS=y`、`CONFIG_DEBUG_INFO_DWARF5=y`）；实机启动正常，`mount -t binder binder` 后 binderfs 中 `binder`、`hwbinder`、`vndbinder` 节点均存在。用户态 Android/Droidloom runtime 不在本仓库。
- **Wi‑Fi/EMI/时钟**：Gen4m 驱动、重传去重补丁；ramdisk 保留 `wifi-start` 的 NVRAM 上传路径（测试机当前由 rootfs 在 NetworkManager 前完成硬件/MAC 初始化）。EMI 区间校验改为核对 bounds/APC；BTIF/CCIF 从 MT8192 infra CCF provider 获取时钟；Wi‑Fi 和蓝牙实机启动正常。
- **USB**：`mtu3` 使用 CCF 时钟；`CONFIG_USB_CONFIGFS_MASS_STORAGE=y`；默认 ACM+UAC2 路径已实机验证，可选 `cannon.usb_rndis=1` 增加 ACM+RNDIS 并保留 ACM 回退。
- **UFS**：`ufs-mediatek` 增加 MT6853 INFRACFG_AO 软件复位，DTS 补 UFS 时钟和固定供电建模；复位寄存器改为 W1S/W1C 按位写，新增 `prepare_hce` 在 HCE/DME 前准备，识别 pre-1.8 UniPro 并在 <=G3 请求时跳过不支持的 `PA_NO_ADAPT`；实机热重启后 root/home 正常挂载，启动日志未再出现 `dme-set: attr-id 0x15d4`。
- **GPU/热**：Panfrost MFG 强制复位、完整 390–950 MHz OPP、`HW_ISSUE_TTRX_3076` reset 处理；GPU 温区绑定 devfreq cooling（75/85/95°C 限制 700/515/390 MHz）；增加 cooling 索引和 `freq_table` 保护，模块加载正常。
- **电池/RTC/充电**：`cannon_gauge` 只读电量/电流；MT6359P RTC 经 PMIC 共享访问；`cannon_charge` guard 在修改前后复核电源路径与采样，默认启用；可选 `thermal_guard=1` 注册 `cannon-batt-charge`/`cannon-chg-inhibit`，已验证温区注册。
- **电源键**：`cannon_keys` 对 PMIC 读失败清空消抖状态，非 s2idle 挂起被拒绝，模块加载和输入设备注册实机正常。
- **CPU idle**：DTS 移除无固件交接证据的 `MCUSYSOFF`/`S2IDLE` 声明；实机只暴露 `WFI`、`cpuoff_l`、`clusteroff_l`，保留正常 CPU/cluster idle。
- **GNSS 源码**：实验性 WMT/STP transport 源码和独立构建脚本已加入，主机 mock transport 测试及独立 `gnss.ko`/`cannon_wmt_gnss.ko` 构建通过；默认不启用。

## 已知未完成项（内核/硬件）

- **其余内核配置**：`CONFIG_USER_NS`、`CONFIG_USERFAULTFD`、`CONFIG_DMABUF_HEAPS`、`CONFIG_UDMABUF`、`CONFIG_FUSE_FS` 仍未启用；这些不是当前 Loom 开发 cell 的必要项，后续按需再开。
- **麦克风/录音**：新增可选 `cannon_snd.capture=1` UL1/Capture_1 PCM，默认关闭；实测内置麦接在 **AIN3（右声道）**，需要手动设置 `PGA_R_Mux=AIN3`、`ADC_R_Mux=Right Preamplifier`、`UL1_CH2 ADDA_UL_CH2` 等路由；关闭 AIN3 时两声道全 0，开启后右声道有信号。自动 DAPM/UCM 采集路由尚未实现，默认启动仍只有播放 PCM。
- **摄像头、调制解调器、NFC**：尚未移植；移动数据、通话、摄像头和 NFC 不可用。
- **GNSS**：仅加入实验性 WMT/STP GNSS transport 内核源码，默认 `allow_power=0`，不启用硬件；主机 mock transport 测试通过，独立 upstream GNSS core + WMT ABI 模块构建通过；硬件定位、功耗和共存验证未完成。
- **USB RNDIS**：默认 ACM+UAC2 已通过实机验证；可选 `cannon.usb_rndis=1` 的 RNDIS+ACM 路径尚未完成主机端互操作验证（当前 bootloader 不采用 boot image header 的 cmdline）。
- **Wi‑Fi/连接性**：2.4G 连接正常；5G 频段校准后信号仍偏弱（约 -83 dBm），稳定性未解决。`WMT_SOC.cfg` 可选字段解析报错仍在；EMI region 26 仍返回 `-4`（已改为明确记录 `not firmware-confirmed`，并校验锁定区间的 bounds/APC），Wi‑Fi 和蓝牙仍能启动。
- **UFS**：标准 runtime PM/clk gating/MPHY/crypto/FDE/WB/MCQ 未补全；热重启已通过，长时间和更多重启压力场景仍待观察。
- **时钟/电源域/DTS**：`clk_ignore_unused` 仍保留；BTIF/CCIF 已改为从 MT8192 infra 时钟 provider 获取并注册 lookup，但其余 connsys/Wi‑Fi 仍有 raw/fake clocks，未全部纳入 CCF；MT6853 原生 topckgen/infracfg 时钟驱动和 connectivity DTS 主线化未完成。
- **显示**：启动早期 (约 0.2s) 仍有约 10 条 LK framebuffer 旧 IOVA 的显示 IOMMU fault；overlay 应用时有 `memory leak will occur if overlay removed` 警告（当前不卸载 overlay）。
- **电池/充电**：`cannon_charge` 默认 `guard=1`；可选 `thermal_guard=1` 注册 `cannon-batt-charge` 温区和 `cannon-chg-inhibit` cooling，并占用热抑制状态；实机已确认可选温区可注册，但未做高温触发验证。充电和电池热策略仍为实验实现。
- **系统休眠**：DTS 已移除未支持的 MCU/system idle 与 `S2IDLE` 声明；当前只保留 CPU/cluster idle，完整 suspend/s2idle 仍未验证。
- **GPU/热**：950 MHz 只做了约 2 分钟压力测试，未验证数小时高温/游戏场景；真实 `HW_ISSUE_TTRX_3076` fault 下的 reset 恢复未做真实故障验证。
- **存储**：`/dev/sdc59` (userdata) 启动时有 ext4 `bad block bitmap checksum` 警告，当前读写正常，尚未执行文件系统检查/修复。
- **音频外设**：3.5mm 耳机硬件路径尚未单独实测。
- **ACCDET/耳机检测**：原生 3.5mm 插拔检测和 ACCDET 配置尚未启用/验证；按当前计划暂不处理。

## 构建

基础内核来自 Linux 7.4-rc6，使用 `kernel/cannon.patch`、`kernel/cannon.config` 和 `kernel/cannon-linux.dtb`，构建参数 `ARCH=arm64 LLVM=1`。

将 `kernel/cannon.patch` 应用到 Linux 7.4-rc6 对应源码树，使用 `kernel/cannon.config` 作为配置，并编译 `kernel/cannon-linux.dts` 生成 DTB；按 `ARCH=arm64 LLVM=1` 构建 Image.gz 和树内模块。

外置模块目录内附各自 Makefile，可针对同一内核构建树执行 `make ARCH=arm64 LLVM=1 M=<模块目录> modules`；带符号依赖的模块按各目录 Makefile 传入 `KBUILD_EXTRA_SYMBOLS`。修改 `kernel/cannon.config` 后必须 clean 重编全部树内/外置模块并同步 ramdisk 模块树，否则可能出现 `CONFIG_MODVERSIONS` 不匹配或结构布局不一致。

无线移植基于 AOSP-on-Cannon 5750945，并依次应用 `wifi/port.patch`、`wifi/retry.patch`。GNSS 需要从 upstream `drivers/gnss/core.c` 生成独立 `gnss.ko`，构建方式见 `gnss/build.sh`；厂商 Wi‑Fi 驱动、固件、WMT 符号、完整上游源码和手机根文件系统需自行准备。本仓库不包含用户态启动脚本和发布镜像。
