# Redmi Note 9 5G · MT6853 mainline

[下载 v26 预发布构建](https://github.com/lingt11/MT6853-mainline/releases/tag/v26) · Xiaomi cannon · arm64 · Linux 7.4.0-rc6 #29

**仅供原测试机使用。v26 尚未刷机。** 本版重新编译内核和 23 个模块。Wi-Fi 去重与电池只读扩展在 #28 上分别热加载验证。#29 启动、休眠唤醒、离线校时和固定 MAC 跨重启保持均待验证。[上一版 v24](https://github.com/lingt11/MT6853-mainline/releases/tag/v24)

> 镜像依赖测试机的分区 UUID、LVTS 校准值、PMIC 和开机显示布局。需要已有 Ubuntu 根文件系统及可执行的 /usr/local/sbin/cannon-boot。请先保存原 boot 和数据备份。继承自 v21 的 /home/ubuntu.do-install 标志会在启动时用 /home/ubuntu-root.img 覆写根分区，正常启动前务必确认该标志不存在。/home/ubuntu.use-image 用于选择 loop 镜像。

## v26 变更

- 开启 suspend-to-idle。默认不自动休眠。电源键通过 PMIC 轮询，触摸轮询随系统冻结。首次手动测试可用 `sh tools/test-suspend.sh`，需在原机 Ubuntu 上用 root 执行。会中断服务并短暂熄屏。定时唤醒默认 15 秒，依赖内核计时和工作队列正常运行，测试时请留人配合恢复。
- 新增 [电池只读扩展](gauge/cannon_gauge.c)，提供 battery/status 和 battery/capacity。电流绝对值超过 100 mA 时不提供电压估算。保留原充电控制策略，估算值不参与控制。
- 集成 [Wi-Fi 重传去重](wifi/retry.patch)。原机 #28 在线测试中，手机到网关与电脑到手机分别 150 次 ping 均无丢包和重复，80 组 UDP 双向回显正常。更弱信号环境待测。

## 既有功能及验证范围

| 功能 | 实测范围和限制 |
|---|---|
| USB ACM + UAC2 | 同时提供串口和 48 kHz、双声道、16 bit 音频。手机与电脑双向实传约 4 秒，测试序列匹配。v26 在首次绑定时配置，初始化失败尝试回退 ACM。 |
| CPU 和 GPU 温控 | 先加载 CPUFreq，再加载带热降频的 cannon_soc，失败保留旧温度监测。GPU 使用 LVTS3-0 和 devfreq QoS。三档上限和恢复已验证，没有进行高温触发测试。 |
| 背光 | I²C7 LM36273，兼容 /sys/class/leds/lcd-backlight/brightness，范围 0–2047。已验证关灯和亮度回读，不切断面板供电。 |
| RTC | MT6359P 通过电池驱动共享 PMIC 访问。#29 未开启 RTC_CLASS，/dev/rtc0 提供读写时间 ioctl。已校准本机 RTC，启动时用 UTC 恢复未初始化的系统时间。 |
| Wi-Fi | 在启动驱动前读取本机 /etc/wifi-mac 配置 Gen4m，在关联前再次核对。实测重新关联、DHCP 和 SSH 通过。未打包个人网络配置。EMI 权限返回 -4 仍待查。 |
| 显示与输入 | [Panfrost 与 SimpleDRM](display/README.md) 支持内屏 1080×2340，[触摸和按键](input/README.md) 已验证。曾有扫描欠载和黑条，重启后恢复，原因未定。 |

[CPUFreq](cpufreq/README.md) 使用 schedutil，[GPU](gpu/README.md) 使用 simple_ondemand。CPUIdle 已开启，系统休眠待测。充电管理仍为实验实现。Ubuntu 的 Chromium GPU 面板需要独立的用户态组件，见 [Ubuntu 配套说明](ubuntu/README.md)。

## 下载和复核

将 Release 的七个附件放在同一目录，运行 `sha256sum -c SHA256SUMS`。cannon-v26.img 是完整 boot 镜像，Image.gz、ram26.gz 和两份设备树文件供单独检查。用本版本的 `python3 extract.py /path/to/cannon-v26.img` 可校验并提取前两项，会覆盖当前目录的同名文件。旧镜像使用对应 tag 的提取工具。

## 重打包

复现本次构建使用 Python 3.14、GNU cpio 和 dtc。使用已发布的 v26 作为基底，不依赖本地私有目录。工具校验输入、替换启动脚本、更新 linux,initrd-end 和内嵌 DTB，保留原有 Android DT 表并重新计算 boot 摘要。

```sh
python3 tools/pack.py /path/to/cannon-v26.img out
(cd out && sha256sum -c SHA256SUMS)
```

使用匹配的 Linux #29 构建树和电池模块符号表，可以重新编译并替换本版五个驱动。构建树需包含完整 Module.symvers。不同工具链可能改变产物哈希。

```sh
bash tools/build-modules.sh /path/to/kernel12 /path/to/pmic/Module.symvers modules26
python3 tools/pack.py /path/to/cannon-v26.img out --modules modules26
```

基础内核来自 Linux 7.4-rc6，使用 kernel/cannon.patch、kernel/cannon.config 和源码根目录的 cannon-linux.dtb，构建参数 ARCH=arm64 LLVM=1。无线移植基于 [AOSP-on-Cannon 5750945](https://github.com/AOSP-on-Cannon/kernel_xiaomi_cannon/tree/575094594b964272449ad3f33b56359f574426ce) 和按顺序应用的 wifi/port.patch、wifi/retry.patch。完整上游源码、厂商树、Ubuntu 系统和 Wi-Fi 固件需另备。打包工具复用基底镜像里的旧驱动和 BusyBox，不提供从空目录构建完整发行版的流程。
