# Cannon 环境光、接近、地磁与惯性传感器

仅用于已核对的 Cannon 板型。部署前先按下文准备 BMI220 固件。GPIO99/100 原为 SCP I²C0。当前系统没有启动 SCP，使用硬件 I²C1 接管该总线。启用 SCP 或其他总线控制器前必须移除此配置并重启，禁止两个主机同时驱动这组引脚。

- STK3335 提供环境光和接近读数。接近值未经距离标定。
- AK09918 提供三轴地磁读数。原始值乘对应的 `scale` 得到高斯，乘 0.15 得到微特斯拉。未校准机身方向与磁偏差。

当目标内核未编入 IIO 时，使用以下外置构建方式。运行 bash kernel/sensors/build.sh /path/to/linux 从同一份已编译内核源码构建外置模块。将 kernel/sensors/build 中的 ko 放到手机对应内核的 /usr/lib/modules/$(uname -r)/extra/cannon-sensors/，运行 depmod -a。同步更新 kernel/audio/amp 下的 cannon_audio_amp.ko 到 extra 目录，再运行 depmod -a。请勿并行加载多个控制同一组引脚的覆盖层。

```sh
modprobe cannon-hw-bus
```

设备编号由探测顺序决定。未来内核自带 IIO 时应改用内核配置构建与之匹配的驱动，不要混装两份 IIO 核心。

## STK3335 阈值事件

在设备的 `events/` 下分别设置 `in_proximity_thresh_rising_value`、`in_proximity_thresh_falling_value`，再打开对应的 `_en`。环境光使用 `in_illuminance_thresh_*`。阈值为 0–65535 原始计数，改变增益和积分时间后需要重新选取。接近值不能直接当作厘米，环境光未做整机透光率校准。

应用通过 IIO 事件文件描述符读取事件。启用后每约 100 ms 读取已启用的通道，首样本或修改阈值后的首样本仅建立基线。上升和下降分别检测从阈值以下到达或超过阈值、从阈值以上降至或低于阈值。短于采样间隔的变化可能遗漏。事件默认关闭，应用退出前应关闭自己启用的事件。全部关闭后停止轮询。该路径不支持硬件唤醒。

## BMI220 加速度计与陀螺仪

启用 `CONFIG_SPI` 和 `CONFIG_SPI_MT65XX`。BMI220 独占 SPI2，不要与 SCP 同时使用。必须使用配套初始化文件。

在本机持有原厂 scp1 镜像的目录运行以下命令，将脚本路径替换为实际路径。脚本只支持已核对的固件布局，校验失败时不会写文件。生成的文件仅供本机安装，不加入仓库。

```sh
python3 /path/to/repo/kernel/sensors/extract-bmi220.py /path/to/scp1
install -m644 cannon-bmi220.fw /usr/lib/firmware/
```

在手机上按上文安装模块。modprobe cannon-bmi220 自动加载 bmi270_core。按 name 为 bmi220 查找 IIO 节点。in_accel_{x,y,z}_raw 乘以 in_accel_scale 得到 m/s²，in_anglvel_{x,y,z}_raw 乘以 in_anglvel_scale 得到 rad/s。坐标为芯片坐标，未校准机身方向。未接入硬件数据就绪中断。

未使用陀螺仪时关闭其测量，保留加速度计供计步使用。IIO 缓冲模式按 scan_elements 的选择配置硬件 FIFO。只选加速度轴时保持陀螺仪关闭，只选角速度轴时 FIFO 仅输出角速度。单组采样使用该组自己的采样率。两组同时启用时要求同频，默认 100 Hz，按加速度 XYZ、角速度 XYZ 排列，再由 IIO 提取所选轴。时间戳根据每批读取时间及采样间隔估算。

### 运动和静止事件

在 `events/` 下，`in_accel_{x,y,z}_mag_adaptive_rising_en` 分轴启用运动检测，`in_accel_x&y&z_roc_rising_en` 启用静止检测。修改阈值、持续时间、加速度量程和采样率前先关闭检测。阈值为原始计数，持续时间单位为秒，步长 0.02 秒。

内核按需读取硬件状态和加速度变化，通过 IIO 事件通知应用。建议采样率至少 50 Hz。关闭所有事件后停止轮询。该路径不支持休眠唤醒。

### 计步与 IIO 事件

`in_steps_en` 控制硬件计步，`in_steps_input` 返回无符号 16 位计数。先启用计步，再设置 `events/in_steps_change_value`（1–65535 步，默认 1），最后启用 `events/in_steps_change_en`。无 AP 中断时，驱动以启用时的计数为起点，每秒读取一次硬件计数，按 16 位回绕计算增量。一个周期内跨过多个阈值只发送一次 IIO CHANGE 通知，保留余数。应用需要精确增量时应读取计数。

修改步数间隔或清零计数前先关闭事件。关闭计步会同时停止事件采样，仅开启计步不轮询。不支持通过该路径唤醒系统。
