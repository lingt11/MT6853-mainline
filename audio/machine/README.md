# Cannon 3.5 mm 耳机

驱动在主编解码器完成 MTKAIF 校准后，使用已有的 MT6359 音频 regmap 配置 ACCDET EINT0。当前板级 MFD 未向音频驱动提供 PMIC 中断域，使用可冻结的内核延迟任务，每 250 ms 读取一次。两次一致的插入或拔出状态才通过 ALSA Headphone Jack 和 Linux 输入设备上报。未启用耳机话筒偏压或线控按键。提供独立 ACCDET 组件的设备树会跳过这套轮询逻辑。

从仓库根目录执行 `make -C "$KDIR" ARCH=arm64 LLVM=1 M="$PWD/audio/machine" modules`。将 cannon_snd.ko 安装到匹配的持久模块目录，运行 depmod，并同步 cannon-support/files/usr/share/alsa/ucm2/conf.d/cannon-mt6359/HiFi.conf。停用检测可设置模块参数 jack_detect=0，恢复仅扬声器的旧配置时同步恢复旧版 UCM。

UCM 的 Speaker 和 Headphones 共用播放 PCM，两个输出互斥。选择耳机时关闭外放开关和 I2S3 播放通道，HP Mux 切到 Audio Playback。保持既有扬声器节点名称供 USB 音频桥接使用。

空插孔下已确认设备注册、Headphone Jack 为 off、PipeWire 耳机端口不可用、扬声器为默认输出。实际插拔、自动切换、听感和声道尚需有线耳机验证。可用以下命令查看插拔状态。

```sh
amixer -c cannonmt6359 cget 'iface=CARD,name=Headphone Jack'
wpctl status
```
