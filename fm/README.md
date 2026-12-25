# Cannon FM 接收

MT6631 使用 WMT/STP、原厂接收固件和 CONNSYS I²S。V4L2 节点只开放接收调谐与信号查询。应用保持调谐文件描述符打开时，可从 ALSA 的 FM Radio 设备读取音频。最后一个持有该描述符的进程关闭后关电。不会自动把声音送到扬声器。

## 构建

- 使用 AOSP-on-Cannon/kernel_xiaomi_cannon 提交 575094594b964272449ad3f33b56359f574426ce 的 drivers/misc/mediatek/connectivity/fmradio 源码和本项目已经移植的 common 目录。
- 在原 WMT 构建 KCFLAGS 中保留 GPS，追加 `-DCONFIG_MTK_FMRADIO_MODULE=1`。更新 boot 和根文件系统的 wmt_drv.ko。不要卸载运行中的 WMT。
- 导出绝对路径 KERNEL_OUT（内核构建目录）、WMT（含 Module.symvers 的 common 目录）、FM_SOURCE（原厂 fmradio 目录）、BUILD_DIR（新的可写目录）。运行 `sh build.sh`，将生成的 fmradio_drv.ko 及本项目 audio/machine 的 cannon_snd.ko 安装到对应内核的 extra 目录并运行 depmod。
- 手机需自备 fm_cust.cfg、mt6631_fm_v1_coeff.bin 和 mt6631_fm_v1_patch.bin。使用 Arch 部署的 cannon-wifi 和 cannon-audio 时，在 /etc/systemd/system 安装并启用 cannon-fm.service。避免用 modules-load.d 提前触发 WMT。

## 使用与限制

用 `v4l2-ctl -d /dev/radio0 --set-freq=98.1 --get-tuner` 检查接收机，退出即断电。频率范围 87.5–108 MHz，步进 100 kHz。信号为 RSSI 归一化估算。持续收听需保持同一调谐句柄，ALSA 选择 hw:cannonmt6359,5（按 /proc/asound/pcm 的 FM Radio 编号确认），48 kHz、双声道、S16_LE。插入有线耳机作为天线可改善接收。

真机已验证调谐、读取信号、独立 PCM 返回非零样本及断电。未确认特定电台内容或立体声分离。首次调谐后因 WMT 回调生命周期，模块保留至重启。未提供发射、任意寄存器操作、RDS 或自动搜台。
