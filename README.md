# Redmi Note 9 5G · MT6853 Linux

Redmi Note 9 5G（`cannon`）的主线 Linux 内核移植与 Arch Linux ARM 系统支持。硬件适配以该机型的板型和模组为准。

## 硬件支持

| 类别 | 功能 |
| --- | --- |
| 显示与输入 | 内屏、背光、Mali-G57（Panfrost）、触控、按键、红外发射 |
| 电源与存储 | 调频、温控、充电、电量计、RTC、通知灯、UFS、microSD 控制器 |
| 连接 | Wi-Fi、蓝牙、USB 网络与音频、[USB OTG](kernel/charge/OTG.md)、GNSS、FM |
| 音频与传感器 | 扬声器、听筒、麦克风、耳机、[环境光、接近、地磁、加速度、角速度与计步](kernel/sensors/) |
| 影像 | [四摄分时采集](kernel/camera/)、闪光灯、硬件 ISP、[V4L2 视频编解码、图像转换与 JPEG 编码](kernel/video/) |

## 内核与用户态

[内核驱动](kernel/)负责硬件初始化和资源管理。加载 `wlan_drv_gen4m` 时，驱动自动初始化 WMT、加载原厂固件和本机射频校准数据。Wi-Fi 连接与 DHCP 由 NetworkManager 管理。

[用户态文件](userspace/)面向 Arch Linux ARM，包含启动环境、音频路由和 zram 配置。GNSS、部分视频编解码功能依赖原厂运行库，可按需部署。固件、校准数据和私有运行库需自行提供。

## 构建与部署

1. [内核与驱动](kernel/README.md) · 准备 Linux 源码、LLVM、Rust 工具链和厂商驱动源码，在同一构建目录生成内核、设备树和配套模块。
2. [启动环境与用户态](userspace/README.md) · 准备设备固件和 Arch Linux ARM 根文件系统，配置 initramfs 与系统服务，确保启动镜像和根文件系统中的同名模块版本一致。
