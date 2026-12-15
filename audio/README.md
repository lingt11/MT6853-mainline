# Cannon 音频与蓝牙音频

这套组件是手机实际运行并验证过的版本（扬声器已确认出声，host→phone A2DP Sink 已验证）。

## 内核
- `kernel/cannon.patch` 末尾追加的改动：MT6359 codec 的 HPSPK（LoudSPK Playback）路径、MT6359 DT 缺省处理、MT8192 AFE reset 可选与 GPIO pinctrl 缺省兼容。
- `kernel/cannon.config` 开启 Bluetooth、SND_SOC、MT8192 AFE、MT6359 codec、MTK_PMIC_WRAP。
- `kernel/cannon-linux-v27.dts` / `kernel/cannon-linux.dtb`：增加 MT8192 时钟、AFE、scpsys audio 电源域、MT6359 audio MFD / machine 节点。

## 用户态
- 模块：`snd-soc-core`、`snd-soc-mtk-common`、`snd-soc-mt8192-afe`、`snd-soc-mt6359`、`cannon_mt6359_mfd`、`cannon_snd`、`cannon_audio_pinmux`、`cannon_audio_amp`。
- `/usr/local/sbin/cannon-audio`：加载音频模块，设置 HP Mux=LoudSPK Playback、Ext_Speaker_Amp=on、ADDA 混音和 Headset 音量。
- `/usr/local/sbin/cannon-bluetooth-audio`：启动 BlueALSA A2DP sink/source 与 `bluealsa-aplay -D hw:1,0`。
- `/usr/local/sbin/cannon-boot` 调用上面两个脚本。
- 直接 ALSA 测试：`python3 audio/playtest.py`；A2DP 需要先配对并启动 BlueALSA。

## 构建模块
```sh
bash audio/build-modules.sh /path/to/kernel12 modules-audio
```

参考 `bt/` 中的 STP BT HCI 源文件和 `cannon-bluetooth` 启动脚本。
