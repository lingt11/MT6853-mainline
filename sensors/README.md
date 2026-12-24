# Cannon 环境光、接近和地磁

仅用于已核对的 Cannon 板型。GPIO99/100 原为 SCP I²C0。当前系统没有启动 SCP，使用开漏 GPIO 接管该总线。启用 SCP 或其他总线控制器前必须移除此配置并重启，禁止两个主机同时驱动这组引脚。

- 0x46 的产品 ID 为 0x51，按 STK3335 兼容器件接入 stk3310。提供 in_illuminance_raw 和 in_proximity_raw。接近值未经距离标定。驱动上电后持续开启两项测量，未配置中断。
- 0x0c 的标识为 48 0c，使用 ak8975 驱动的 AK09918 支持。提供 in_magn_{x,y,z}_raw。使用原有常供电和默认坐标矩阵，尚未校准机身方向和磁偏差。

当前内核未编入 IIO。运行 bash sensors/build.sh /path/to/linux 从同一份已编译内核源码构建外置模块。将 sensors/build 中的 ko 放到手机对应内核的 /usr/lib/modules/$(uname -r)/extra/cannon-sensors/，运行 depmod -a，安装 cannon-sensors.conf 到 /etc/modules-load.d/。立即加载可运行以下命令。

```sh
modprobe -a $(cat /etc/modules-load.d/cannon-sensors.conf)
grep . /sys/bus/iio/devices/iio:device*/in_*raw
```

设备编号由探测顺序决定。未来内核自带 IIO 时应改用内核配置构建与之匹配的驱动，不要混装两份 IIO 核心。
