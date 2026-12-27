# 白色通知灯与 LCD 背光

启用 Linux LED Class 和 LED triggers。`cannon_charge` 在 guard=1 时注册 MT6360 ISNK1 通知灯 `white`，通过 I²C5 与充电管理共用互斥锁。它不依赖背光模块。默认不绑定触发器，可用 `timer` 或 `oneshot`。亮度 0 为关闭，1 至 3 对应 2、4、6 mA。向 brightness 写 0 也会取消触发器。

`cannon_bl` 注册 `lcd-backlight`，保留 `/sys/class/leds/lcd-backlight/{brightness,max_brightness,resume_brightness}`。亮度范围 0 至 2047。背光写入经 Linux backlight 接口传给 LM36273，和 `/sys/class/backlight/cannon-bl` 共用同一设备。

切换 LED 框架后应同步重编 cannon_bl、cannon_charge、cannon_battery、cannon_gauge 和 cannon_keys，更新 boot 和系统模块目录中的所有副本及电量模块校验清单。

```sh
cat /sys/class/leds/white/max_brightness
echo 1 | sudo tee /sys/class/leds/white/brightness
echo 0 | sudo tee /sys/class/leds/white/brightness
```
