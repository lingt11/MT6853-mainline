# Redmi Note 9 5G · MT6853 Linux

本仓库维护 Redmi Note 9 5G（代号 `cannon`）的主线内核移植和 Arch Linux ARM 系统支持。硬件配置以本机板型和模组为准。

| 目录 | 内容 |
| --- | --- |
| [kernel](kernel/) | 内核补丁、配置、设备树、设备驱动和构建工具 |
| [userspace](userspace/) | initramfs、Arch 启动脚本、systemd 单元、设备服务和应用工具 |

## 硬件支持

- **显示与输入**　内屏、背光、触控、侧键、[Mali-G57 / Panfrost](kernel/gpu/)、[红外发射](kernel/ir/)
- **电源和存储**　调频、温控、RTC、[电量计](kernel/gauge/)、[充电](kernel/charge/)、[通知灯](kernel/charge/WHITE.md)、UFS 和 [microSD 控制器](kernel/sd/)
- **连接**　Wi-Fi、蓝牙、USB 音频与网络、[OTG](kernel/charge/OTG.md)、[GNSS](kernel/gnss/) 和 [FM](kernel/fm/)
- **音频和传感器**　[扬声器、听筒、麦克风与耳机](kernel/audio/machine/)，[光线、接近、地磁、加速度和陀螺仪](kernel/sensors/)
- **影像**　[主摄、前摄、超广角和微距](kernel/camera/)分时采集，[后置灯](kernel/charge/FLASH.md)和 [V4L2 视频编解码](kernel/video/)

[基带](kernel/modem/)仅解析启动交接信息，尚未提供蜂窝网络。独立的 [kbase 分支](https://github.com/lingt11/MT6853-mainline/tree/experiment/cannon-kbase) 包含另一套 GPU 支持。

## 构建顺序

1. 准备对应的 Linux 源码、LLVM 和 Rust 工具链、厂商连接驱动源码、本机固件及 Arch Linux ARM 根文件系统。
2. 按[内核说明](kernel/README.md)组合补丁和设备树，用同一构建目录生成内核与外置模块。
3. 按[用户态说明](userspace/README.md)准备启动文件、模块目录和所需服务。同步 initramfs 和根文件系统中的同名模块，按最终压缩长度设置内嵌设备树的 initrd 地址和 boot 镜像头。
