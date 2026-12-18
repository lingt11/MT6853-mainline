# Redmi Note 9 5G · MT6853 mainline

Xiaomi cannon · arm64 主线内核适配与 Arch Linux ARM 用户态配套。

## 仓库内容

- `kernel/`：内核补丁、配置、设备树。
- `audio/`、`backlight/`、`bt/`、`charge/`、`cpufreq/`、`display/`、`gauge/`、`gpu/`、`input/`、`rtc/`、`soc/`、`wifi/`：外置模块源码、设备树 overlay 和构建脚本。
- `ramdisk/`：initramfs 的 `init`、`usb-init`、`wifi-start`、`cannon-stage2`。
- `arch/`：Arch 启动补丁、加载脚本和根文件系统部署源文件。
- `cannon-support/`：Arch 用户态支持包源码（Wi-Fi、音频、USB 桥、zram、辅助工具和 UCM2）。

## 已完成适配

- **显示与背光**：DRM/DSI 面板、LM36273 背光、DPMS 与亮度控制。
- **音频**：MT8192 AFE、MT6359 codec、MT6359 audio MFD、cannon machine card、AW87519 扬声器和 MTKAIF；内置麦克风和 USB UAC2 路径。
- **蓝牙**：BlueZ HCI、MT6359 蓝牙音频、STP TX 和 HCI 重启流程。
- **Wi‑Fi**：Gen4m 驱动、WMT/STP 加载、NVRAM 校准、固定 MAC 和连接性；2.4 GHz VHT 默认关闭并支持配置覆盖。
- **USB**：ACM+UAC2 默认路径、UAC2 到内置扬声器桥接、可切换 RNDIS，以及 USB IRQ 调频优化。
- **电池/充电/RTC**：电量计、充电保护与温控、标准 RTC class 和早期校时。
- **CPU/GPU/热**：双簇 CPU 调频、Panfrost、GPU 温控、CPU idle 和电源键。
- **启动**：initramfs 检测 Arch 根文件系统并启动，保留旧根文件系统回退；Arch 用户态支持包覆盖音频 UCM2、Wi-Fi 启停、zram 和辅助工具，面板服务独立维护。

## 构建

- **内核**：准备对应主线内核源码，应用 `kernel/cannon.patch`，使用 `kernel/cannon.config`，按 ARM64、LLVM 构建 Image、模块和 `kernel/cannon-linux.dtb`。Rust/Binder 所需的工具链按内核源码要求准备。
- **外置模块**：按各目录 Makefile 针对同一内核树构建；带符号依赖的模块传入 `KBUILD_EXTRA_SYMBOLS`。修改 `kernel/cannon.config` 后必须 clean 重编全部树内/外置模块并同步 ramdisk 模块树。
- **Wi‑Fi**：厂商 Wi‑Fi 驱动、固件、完整上游源码和根文件系统需自行准备。按 `wifi/` 中补丁顺序应用后构建。需要恢复 2.4 GHz VHT 时，在驱动读取的 `wifi.cfg` 中设置 `VhtIeIn2G 1`，重新加载驱动后生效；可在 `/proc/net/wlan/cfg` 查看 `D:VhtIeIn2G`。
- **initramfs/boot**：`ramdisk/` 与内核分开构建；修改脚本或替换模块不重编内核，但更换内核模块必须同步 ramdisk 和根文件系统中的对应副本。重新打包时 boot 镜像头 `ramdisk_size` 必须等于压缩后的实际字节数，DTB `linux,initrd-end` 必须等于 initrd 起始地址加该长度；只改镜像头不改 DTB 会导致压缩流末尾被截断。保留上一版 boot、模块目录和加载脚本作为回退。

## 从源码到部署

1. 按上面的方式构建内核、外置模块和 DTB。
2. 将对应版本的模块树、`arch/load-gauge`、`arch/load-rng` 及校验文件放入根文件系统 `/usr/lib/cannon-<版本>/`，生成 `gauge.sha256`/`rng.sha256`。
3. 按 `arch/README.md` 部署 `cannon-boot`、`clock`、`mac`、`usb-irq` 和 unit 文件；构建并安装 `cannon-support/` 中的用户态支持包。
4. 用 `arch/render.sh` 生成当前版本的 Arch 启动补丁和加载脚本；将 `arch/modules.patch` 应用到 `ramdisk/init` 后重新打包 initramfs。
5. 现有打包脚本基于已验证的上一版 boot 镜像做增量替换，不是从零构建 boot/分区镜像；完整从零构建还需要 bootloader、分区布局和私有根文件系统。
6. 部署 boot 镜像或改 rootfs 启动路径前，确认目标分区、镜像校验值、回退 boot 和中断窗口。

详见 [Arch 部署说明](arch/README.md)、[用户态支持包](cannon-support/README.md)、`kernel/`、`ramdisk/` 和 `wifi/`。
