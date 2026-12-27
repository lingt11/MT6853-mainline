# Cannon 环境光、接近、地磁与惯性传感器

仅用于已核对的 Cannon 板型。部署前先按下文准备 BMI220 固件。GPIO99/100 原为 SCP I²C0。当前系统没有启动 SCP，使用硬件 I²C1 接管该总线。启用 SCP 或其他总线控制器前必须移除此配置并重启，禁止两个主机同时驱动这组引脚。

- 0x46 的产品 ID 为 0x51，按 STK3335 兼容器件接入 stk3310。提供 in_illuminance_raw 和 in_proximity_raw。接近值未经距离标定。驱动上电后持续开启两项测量。通过 IIO 的 `label=stk3335` 识别。未配置硬件中断时，内核按需采样并通过 IIO 事件接口上报阈值穿越。
- 0x0c 的标识为 48 0c，使用 ak8975 驱动的 AK09918 支持。保留原有总线名称，使用 IIO 的 `label=ak09918` 识别。三轴 `in_magn_{x,y,z}_raw` 乘对应的 `scale` 得到高斯，乘 0.15 得到微特斯拉。芯片内部已调整灵敏度，跳过 AK09912 的熔丝校正。缓冲采样连续读取至 ST2，丢弃磁场溢出样本。使用原有常供电和默认坐标矩阵，尚未校准机身方向和磁偏差。

当目标内核未编入 IIO 时，使用以下外置构建方式。运行 bash kernel/sensors/build.sh /path/to/linux 从同一份已编译内核源码构建外置模块。将 kernel/sensors/build 中的 ko 放到手机对应内核的 /usr/lib/modules/$(uname -r)/extra/cannon-sensors/，运行 depmod -a。同步更新 kernel/audio/amp 下的 cannon_audio_amp.ko 到 extra 目录，再运行 depmod -a。请勿并行加载多个控制同一组引脚的覆盖层。

```sh
modprobe cannon-hw-bus
grep . /sys/bus/iio/devices/iio:device*/in_*raw
```

设备编号由探测顺序决定。未来内核自带 IIO 时应改用内核配置构建与之匹配的驱动，不要混装两份 IIO 核心。

## STK3335 阈值事件

在设备的 `events/` 下分别设置 `in_proximity_thresh_rising_value`、`in_proximity_thresh_falling_value`，再打开对应的 `_en`。环境光使用 `in_illuminance_thresh_*`。阈值为 0–65535 原始计数，改变增益和积分时间后需要重新选取。接近值不能直接当作厘米，环境光未做整机透光率校准。

应用通过 IIO 事件文件描述符读取事件。启用后每约 100 ms 读取已启用的通道，首样本或修改阈值后的首样本仅建立基线。上升和下降分别检测从阈值以下到达或超过阈值、从阈值以上降至或低于阈值。短于采样间隔的变化可能遗漏。事件默认关闭，应用退出前应关闭自己启用的事件。全部关闭后停止轮询。该路径不支持硬件唤醒。

## BMI220 加速度计与陀螺仪

本机 GPIO24～27 对应 SCP SPI2 的 CLK、CS、MOSI、MISO。开启 CONFIG_SPI 和 CONFIG_SPI_MT65XX 后，cannon-bmi220 使用 MT6765 兼容的 SPI2 硬件控制器，模式 0，时钟上限 2 MHz，复用同一内核的 bmi270_core。不要与 SCP 或其他 SPI2 控制器同时使用。上电后先切换到 SPI，再连续核对两次芯片 ID 0x26。驱动使用独立的 BMI220 初始化文件，不能用 BMI260 文件替代。

在本机持有原厂 scp1 镜像的目录运行以下命令，将脚本路径替换为实际路径。脚本只支持已核对的固件布局，校验失败时不会写文件。生成的文件仅供本机安装，不加入仓库。

```sh
python3 /path/to/repo/kernel/sensors/extract-bmi220.py /path/to/scp1
install -m644 cannon-bmi220.fw /usr/lib/firmware/
```

在手机上按上文安装模块。modprobe cannon-bmi220 自动加载 bmi270_core。按 name 为 bmi220 查找 IIO 节点。in_accel_{x,y,z}_raw 乘以 in_accel_scale 得到 m/s²，in_anglvel_{x,y,z}_raw 乘以 in_anglvel_scale 得到 rad/s。坐标为芯片坐标，未校准机身方向。未接入硬件数据就绪中断。

未使用陀螺仪时关闭其测量，保留加速度计供计步使用。IIO 缓冲模式按 scan_elements 的选择配置硬件 FIFO。只选加速度轴时保持陀螺仪关闭，只选角速度轴时 FIFO 仅输出角速度。单组采样使用该组自己的采样率。两组同时启用时要求同频，默认 100 Hz，按加速度 XYZ、角速度 XYZ 排列，再由 IIO 提取所选轴。时间戳根据每批读取时间及采样间隔估算。

### 运动和静止事件

Cannon 固件的运动参数位于功能页 2 的 0x30/0x32，静止参数使用同页 0x34/0x36。通过 `events/in_accel_{x,y,z}_mag_adaptive_rising_en` 分轴启用运动检测，静止检测使用 `events/in_accel_x&y&z_roc_rising_en`（在 shell 中请引用含 & 的路径）。先设置对应的 `in_accel_mag_adaptive_rising_{value,period}` 或 `in_accel_roc_rising_{value,period}`，再启用。阈值为加速度原始计数，持续时间单位秒，步长 0.02 秒。修改参数、加速度量程或采样率前关闭所有运动和静止事件。

无 AP 中断时，内核约每 20 ms 读取硬件状态和三轴加速度。芯片状态置位可直接触发，未置位时用相邻读数的差值判断。运动要求所选轴中至少一轴变化超过阈值，静止要求全部轴变化不超过阈值，持续满足各自设定时间后通过 IIO 事件文件通知一次，条件解除后重新布防。两组条件独立，阈值重叠时可能同时报告。建议加速度采样率至少 50 Hz。全部关闭后停止轮询。该路径不提供休眠唤醒，也不识别具体手势。

### 计步与 IIO 事件

`in_steps_en` 控制硬件计步，`in_steps_input` 返回无符号 16 位计数。先启用计步，再设置 `events/in_steps_change_value`（1–65535 步，默认 1），最后启用 `events/in_steps_change_en`。无 AP 中断时，驱动以启用时的计数为起点，每秒读取一次硬件计数，按 16 位回绕计算增量。一个周期内跨过多个阈值只发送一次 IIO CHANGE 通知，保留余数。应用需要精确增量时应读取计数。

修改步数间隔或清零计数前先关闭事件。关闭计步会同时停止事件采样，仅开启计步不轮询。不支持通过该路径唤醒系统。

## 硬件总线

- SPI2 位于 0x11012000。BMI220 初始化数据分块装入控制器 FIFO，保持同一条 SPI 消息。消息结束中断由 spi-mt65xx 处理。Linux 的 spi0.0 编号可能随注册顺序变化。
- cannon-i2c1 使用两个专用适配器，按设备地址限制传输。I²C1 使用 GPIO99/100，I²C6 使用 GPIO109/110 接入 AW87519 和 AW87359。两条总线的时序均由硬件产生，CPU 轮询 FIFO，不使用 DMA。
