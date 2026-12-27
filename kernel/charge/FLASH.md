# MT6360 后置灯

板级 FLED1 和充电控制共用 I²C5。在 cannon_charge 模块以 guard=1 启动时注册两个只写接口。充电监控、低电压和温度检查必须通过。默认保持关闭。使用期间避免直视灯。

- 向 `/sys/devices/cannon_charge/torch_ms` 写入 1 至 1000 的整数，按毫秒点亮 25 mA 低亮手电筒。
- 向 `/sys/devices/cannon_charge/flash` 写入 1，触发一次 50 mA 短闪，软件在 40 ms 后请求关灯，硬件超时设为 64 ms。

两者均阻塞到关灯回读，恢复此前的电流及超时设置。当前内核未启用标准 LED 框架，不支持持续常亮和相机曝光同步。

主摄还提供标准 V4L2 控件。将 `V4L2_CID_FLASH_LED_MODE` 从默认的 NONE 设为 FLASH 后，应用可以通过 `V4L2_CID_FLASH_STROBE` 发起一次相同的 40 ms 短闪。设置模式本身不会点亮灯。该操作同步等待关灯，受充电守护、温度、电压和 OTG 互斥限制。使用后将模式恢复到 NONE。
