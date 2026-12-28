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

userspace目录下为适用archlinux的用户态临时/测试脚本,多数为早期方便测试的残留,内核对大部分（包含没什么卵用部分）的硬件进行了适配，按需使用。

## 构建与部署

1. [内核与驱动](kernel/README.md) · 准备 Linux 源码、LLVM、Rust 工具链和厂商驱动源码，在同一构建目录生成内核、设备树和配套模块。
2. [启动环境与用户态](userspace/README.md) · 准备设备固件和 Arch Linux ARM 根文件系统，配置 initramfs 与系统服务，确保启动镜像和根文件系统中的同名模块版本一致。
