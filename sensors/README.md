# Cannon 环境光、接近、地磁与惯性传感器

仅用于已核对的 Cannon 板型。部署前先按下文准备 BMI220 固件。GPIO99/100 原为 SCP I²C0。当前系统没有启动 SCP，使用开漏 GPIO 接管该总线。启用 SCP 或其他总线控制器前必须移除此配置并重启，禁止两个主机同时驱动这组引脚。

- 0x46 的产品 ID 为 0x51，按 STK3335 兼容器件接入 stk3310。提供 in_illuminance_raw 和 in_proximity_raw。接近值未经距离标定。驱动上电后持续开启两项测量，未配置中断。
- 0x0c 的标识为 48 0c，使用 ak8975 驱动的 AK09918 支持。提供 in_magn_{x,y,z}_raw。使用原有常供电和默认坐标矩阵，尚未校准机身方向和磁偏差。

当前内核未编入 IIO。运行 bash sensors/build.sh /path/to/linux 从同一份已编译内核源码构建外置模块。将 sensors/build 中的 ko 放到手机对应内核的 /usr/lib/modules/$(uname -r)/extra/cannon-sensors/，运行 depmod -a，安装 cannon-sensors.conf 到 /etc/modules-load.d/。立即加载可运行以下命令。

```sh
modprobe -a $(cat /etc/modules-load.d/cannon-sensors.conf)
grep . /sys/bus/iio/devices/iio:device*/in_*raw
```

设备编号由探测顺序决定。未来内核自带 IIO 时应改用内核配置构建与之匹配的驱动，不要混装两份 IIO 核心。

## BMI220 加速度计与陀螺仪

本机 GPIO24～27 对应 SCP SPI2 的 CLK、CS、MOSI、MISO。当前内核未启用 SPI，cannon-imu 使用 GPIO 实现模式 0 的寄存器传输，复用同一内核的 bmi270_core。不要与 SCP 或其他 SPI2 控制器同时使用。上电后先切换到 SPI，再连续核对两次芯片 ID 0x26。驱动使用独立的 BMI220 初始化文件，不能用 BMI260 文件替代。

在本机持有原厂 scp1 镜像的目录运行以下命令，将脚本路径替换为实际路径。脚本只支持已核对的固件布局，校验失败时不会写文件。生成的文件仅供本机安装，不加入仓库。

```sh
python3 /path/to/sensors/extract-bmi220.py /path/to/scp1
install -m644 cannon-bmi220.fw /usr/lib/firmware/
```

在手机上按上文安装模块。modprobe cannon-imu 自动加载 bmi270_core。按 name 为 bmi220 查找 IIO 节点。in_accel_{x,y,z}_raw 乘以 in_accel_scale 得到 m/s²，in_anglvel_{x,y,z}_raw 乘以 in_anglvel_scale 得到 rad/s。坐标为芯片坐标，未校准机身方向。已验证直接读取，未接入硬件数据就绪中断。
