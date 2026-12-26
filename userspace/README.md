# 用户态和启动环境

| 目录 | 用途 |
| --- | --- |
| [ramdisk](ramdisk/) | BusyBox init、USB gadget 和切换根文件系统 |
| [arch](arch/) | 启动补丁模板、模块加载器、电量状态保存和 systemd 入口 |
| [cannon-support](cannon-support/) | Arch 软件包、网络、音频、UCM2、zram、RTC 与 USB IRQ |
| [camera/samsung](camera/samsung/) | initramfs 相机加载器和可选的 RAW 采集工具 |
| [video](video/) | V4L2 会话管理、原厂运行库适配、播放器和编码入口 |
| [gnss](gnss/) | 导航库桥接和 NMEA 串口 |
| [fm](fm/)、[sd](sd/)、[ir](ir/)、[sensors](sensors/) | systemd 服务与模块加载配置 |

先将 [Arch 启动文件](arch/)装入目标根文件系统，按版本绑定 [kernel](../kernel/) 生成的模块。再安装 [cannon-support](cannon-support/) 和需要的设备服务。手机端的绝对安装路径独立于仓库目录。固件、校准数据、私有运行库和网络配置需自行提供。
