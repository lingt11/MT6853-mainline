# Cannon USB 2.0 OTG

MTU3 通过 Linux USB role switch 切换数据角色，默认 peripheral。xHCI 与设备控制器复用一个 USB 2.0 端口。MT6360 由 cannon_charge 独占，USB 核心不直接开启 VBUS。只在明确请求时使用默认电流 Rp，支持单路 Rd 的无源转接头。没有实现 PD 协商、充电同时作为主机或 VCONN 供电。

在手机本地终端或 Wi-Fi SSH 中以 root 操作。先拔掉电脑线或充电线，只接无外部供电的 OTG 转接头和低功耗外设。不要使用带充电输入的分线器。使用前确认没有正在进行的 USB 音频、网络或存储传输。

```sh
port=/sys/devices/cannon_charge/otg
cat "$port"
echo 1 > "$port"
sleep 1
cat "$port"
ls /sys/bus/usb/devices/
```

- device 表示手机处于设备模式。USB 输入在线、供电状态不明确、电池状态异常等情况会拒绝开启。
- waiting 表示等待单路 Rd 持续至少 120 ms，30 秒后自动取消。尚未开启升压。
- host 表示数据角色已切换且芯片升压使能位已回读。只有 usb1 和 1-0:1.0 表示仅有根集线器，尚不能证明外设枚举成功。
- stopping 表示正在关断，请勿连接电脑或充电器。

外置存储须先卸载文件系统，再执行以下操作。确认回到 device 后再接电脑。拔出转接头会触发自动退出，仅拔出转接头上的外设可能保留 Rd。

```sh
echo 0 > /sys/devices/cannon_charge/otg
cat /sys/devices/cannon_charge/otg
```

5 V 升压使用原厂 500 mA 过流保护档。主机模式与充电、休眠、闪光灯互斥。软件轮询 CC，未实现硬件中断拔出处理。掉电、过流或总线故障后应先断开转接头，确认状态，避免频繁重试。默认包含 USB HID、USB 大容量存储、UAS、CDC ACM、常用 USB 网卡、VFAT 和 exFAT。启动镜像需要同时更新内核、内置设备树及两份 cannon_charge.ko。
