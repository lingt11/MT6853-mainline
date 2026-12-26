# Redmi Note 9 5G · MT6853 mainline

为 Redmi Note 9 5G（代号 `cannon`）提供 Linux 主线内核补丁、设备驱动和 Arch Linux ARM 启动支持。

## 仓库内容

- [kernel](kernel/) 提供内核补丁、配置和设备树。外置驱动按硬件类别存放在仓库根目录。
- [ramdisk](ramdisk/) 和 [arch](arch/) 提供早期启动脚本、根文件系统挂载和模块加载工具。
- [cannon-support](cannon-support/) 提供 Wi-Fi、音频、USB 桥接和 zram 等用户态支持。
- kbase分支兼容steam

## 已适配功能

- **显示与输入**　背光、内屏、触控、侧键已适配
- **通知灯**　[白色指示灯](charge/WHITE.md)支持三档亮度，已验证寄存器回读
- **红外**　支持 LIRC 红外发送和常用遥控协议，见 [红外说明](ir/README.md)
- **存储**　[MicroSD 控制器](sd/README.md)已注册，插卡读写待验证
- **网络与 USB**　Wi-Fi、蓝牙、USB 设备模式和 [USB OTG 主机控制](charge/OTG.md)
- **卫星定位**　[GNSS 实验驱动](gnss/)已验证供电和天线控制，支持标准 NMEA 串口输出，实地定位待验证
- **音频**　内置扬声器、麦克风和听筒路由已接入，[3.5 mm 耳机](audio/machine/README.md)已接入插拔检测与输出路由，待实物验证
- **FM 收音机**　[MT6631](fm/) 支持 V4L2 接收调谐和独立 ALSA 数字音频输入
- **电源管理**　调频、充电已适配
- **gpu**已适配
- **传感器**通过硬件 SPI 和 I²C 接入，支持环境光、接近检测、地磁、加速度和陀螺仪的 [IIO 原始读数](sensors/README.md)
- **视频**　[V4L2 M2M](video/) 支持 H.264、HEVC 连续硬编码和 H.264、HEVC、VP8、VP9、MPEG-2、MPEG-4 Visual、H.263 硬解码，另支持 [AV1 软件编解码](video/#av1-软件编解码)
- **摄像头**主摄、前摄、OV8856 超广角与 HI259 微距支持 V4L2 720p YUYV / NV12 分时采集，闪光灯已适配
- **因为手里的机器电池、wifi等元件老化，有部分特殊处理**

## 构建与部署

1. 自备主线内核源码、厂商 Wi-Fi 源码及固件和 Arch Linux ARM 根文件系统。
2. 应用 `kernel/cannon.patch`，使用 `kernel/cannon.config` 和 LLVM 构建 ARM64 内核及设备树。用同一内核构建目录编译所有外置模块。
3. 当前启动只支持 userdata 中的 Arch 根文件系统；按 [Arch 部署说明](arch/README.md) 生成启动脚本并安装模块，再安装[用户态支持包](cannon-support/README.md)。
4. 同步 initramfs 和根文件系统中的模块，打包 boot 镜像。压缩后的 initramfs 长度须与镜像头及设备树中的地址范围一致。
