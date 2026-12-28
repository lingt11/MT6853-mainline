# 用户态和启动环境

| 目录 | 用途 |
| --- | --- |
| [ramdisk](ramdisk/) | BusyBox init、USB gadget 和切换根文件系统 |
| [arch](arch/) | systemd 入口、电量跨重启保存和硬件随机数策略 |
| [cannon-support](cannon-support/) | Arch 软件包、WMT 启动、音频路由和 zram |
| [video](video/) | 需要原厂 vpud 的编解码路径 |
| [panvk](panvk/) | Steam 私有 PanVK 驱动的 libdisplay-info 兼容库 |
| [gnss](gnss/) | 原厂导航库桥接和 NMEA 串口 |
| [fm](fm/) | FM 收音机和 ALSA 路由 |

先准备 [Arch 启动环境](arch/)与同一版本的[内核模块](../kernel/)，再安装系统集成包和需要的服务。固件、校准数据、私有运行库和网络配置需自行提供。
