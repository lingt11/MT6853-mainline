# 白色通知灯

原厂设备树把 MT6360 ISNK1 命名为 white。使用背光模块提供的 leds 兼容类和充电模块的 I²C5 锁。先加载 cannon_bl，再加载带 guard=1 的 cannon_charge。背光模块缺失时仍可使用充电保护。两个模块需要一同更新到启动镜像及系统模块目录。

当前内核未启用 CONFIG_NEW_LEDS，不提供 LED trigger。仅在写入亮度后切换为软件控制，不自动绑定充电状态。0 为关，1 至 3 对应 2、4、6 mA 档。开灯后需要写 0 关闭。

```sh
cat /sys/class/leds/white/max_brightness
echo 1 | sudo tee /sys/class/leds/white/brightness
echo 0 | sudo tee /sys/class/leds/white/brightness
```

本机已验证 1、0、3、0 的寄存器回读，实物亮度和可见性待确认。
