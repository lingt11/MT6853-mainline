# Cannon 耳机与外置功放

驱动在主编解码器完成 MTKAIF 校准后，使用已有的 MT6359 音频 regmap 配置 ACCDET EINT0。电源键驱动负责 MT6359P 的 EINT118，音频驱动在同一线程中仅确认 ACCDET EINT0，再交给可冻结工作队列处理插拔。稳定时每 2 秒复查一次，状态变化后间隔 50 毫秒确认第二次采样，再通过 ALSA Headphone Jack 和 Linux 输入设备上报。未加载按键模块、共享中断被屏蔽或启用失败时每 250 毫秒轮询。未启用耳机话筒偏压或线控按键。提供独立 ACCDET 组件的设备树会跳过这套检测。

先加载 `cannon_keys`，再加载 `cannon_snd`。音频模块参数 `jack_irq` 表示插拔中断已配置，`jack_events` 为已接收的插拔中断次数，`jack_polls` 为检查次数。卸载时先释放声卡，再卸载按键驱动。

从仓库根目录执行 `make -C "$KDIR" ARCH=arm64 LLVM=1 M="$PWD/kernel/audio/machine" modules`。将 cannon_snd.ko 安装到匹配的持久模块目录，运行 depmod，并同步 userspace/cannon-support/files/usr/share/alsa/ucm2/conf.d/cannon-mt6359/HiFi.conf。停用检测可设置模块参数 jack_detect=0。

UCM 的 Speaker 和 Headphones 共用播放 PCM，两个输出互斥。选择耳机时关闭外放开关和 I2S3 播放通道，HP Mux 切到 Audio Playback。保持既有扬声器节点名称供 USB 音频桥接使用。

可用以下命令查看插拔状态。

```sh
amixer -c cannonmt6359 cget 'iface=CARD,name=Headphone Jack'
wpctl status
```

## 内置麦克风与听筒

启用传感器硬件总线时，功放使用 I²C6，加载前需先注册该适配器。使用配套的 cannon_snd.ko、cannon_audio_amp.ko 和 HiFi.conf。声卡默认开启 capture=1，使用 UL1 采集 PCM 3，AIN3 路由复制到双声道。UCM Mic 使用 48 kHz，桌面可选择 Internal Microphone，USB 音频输入单独保留。capture=0 的安装应同时去掉 Mic 段。

UCM Handset 先关闭外放、I2S3 和 HP，再切换 AW87359 接收模式及 MT6359 Voice Playback。初始 Handset Volume 使用最低档。退出时先断开模拟通道再恢复功放的扬声器模式。请通过声卡配置切换，避免单独改变功放控件。WirePlumber 下可选择 HiFi (Handset, Mic)，恢复外放选择 HiFi (Mic, Speaker)。


## 外置功放

先加载 `cannon_snd`，再加载配套的 `cannon_audio_amp`。声卡通过 ALSA DAPM 的 Ext_Speaker_Amp 和 Ext_Receiver_Amp 事件分别管理 AW87519 和 AW87359。扬声器路径关闭时拉低复位引脚，听筒路径关闭时清除芯片使能。两路关闭时保留耳机检测共用的 VAUD18。听筒模式在路径关闭时只缓存选择，开启时再应用对应的原厂参数。
