# Ubuntu 配套文件

目标为原机 Ubuntu 24.04.3 和已安装的 cannon-boot。镜像不替换该文件。原机已部署用户态改动，无需重复操作。

- v24 的 /init 在切换根目录前初始化 ACM 与 UAC2、背光、RTC、CPU 和 GPU 温控。Ubuntu 启动脚本应检查 /sys/module，避免重复加载。usb-audio 是 v21 在线方案，重新绑定会中断 USB，v24 无需再执行。
- /etc/wifi-mac 由本机维护，格式为单行单播 MAC 地址。wifi/mac 更新 /lib/firmware/wifi.cfg 的 MacOverride 和 MacAddr，并在启动 wpa_supplicant 前检查地址。依赖原系统的 Python 3、ip、厂商固件与联网工具。
- rtc/clock 读取 /dev/rtc0。boot 模式只在系统年份早于 2025 且 RTC 有效时设置 UTC。校准需可信时间源，本机已校准。
- screen-set.patch 让旧脚本恢复上次非零亮度。背光驱动专用于 #28 未启用 LED 类及原生 I²C7 控制器的配置。亮度表来自 AOSP-on-Cannon 5750945 的 leds-lm36273.h 中 CONFIG_LED_MT6853 分支。
- 温控实验阈值为 75、85、95 °C，回差 5 °C。小核上限为 1500、1048、500 MHz，大核为 1837、1274、725 MHz，GPU 为 700、515、390 MHz。依赖原机校准，未验证高温触发。
- check_pcm.py 只针对独占的 Cannon UAC2 端点。手机参数为 phone，电脑参数为实际 ALSA 卡号，两端同时运行约四秒。测试发送低电平合成序列。

## 可选的 Chromium 面板

仅在本机 Chromium 156 和 Mesa 25.2.8 验证。ANGLE 使用 Panfrost 渲染，再由 CPU 回读到 Xorg fbdev。在手机上编译面板专用库，不替换系统 EGL。

```sh
mkdir -p /opt/kiosk/mali22
gcc -O2 -fPIC -shared -o /opt/kiosk/mali22/libEGL.so.1 kiosk/bridge.c -ldl -l:libX11.so.6
```

kiosk/kiosk.patch 和 screen-set.patch 针对旧版脚本，应用前请备份并用 patch --dry-run -p1 -d / 检查。面板亮屏且已启用本地调试接口时可运行 timeout 5 node kiosk/gpu.js，确认渲染器含 Mali 和 Panfrost。原 kiosk 以特权模式运行并关闭浏览器沙箱，只适合受控的本机面板，不要用于浏览外部网页。
