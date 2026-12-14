# Cannon 触摸屏与按键

## 触摸屏（FocalTech FT8719 / SPI4）

- 硬件：SPI4（0x11018000），MI=GPIO12、MO=GPIO13、CLK=GPIO97、CSB=GPIO98；
  复位 GPIO15，触摸中断 GPIO14。触摸供电 VTP（MT6360 LDO2）默认已使能。
- FT8719 使用 SPI mode 1（CPOL=0、CPHA=1）。每条 FocalTech 消息先发首字节，
  延时 30us，再发其余数据；本驱动把 CSB 作为 GPIO 手动保持低电平。
- 该机触摸芯片需要每次启动通过 SPI 下载 RAM 固件（ROM-boot 协议：
  0x55 进入 boot、0x90 读 boot ID、0xAE 写 PRAM、0x08 启动应用）。
  固件来源为厂商源码的 `firmware/focaltech_ts_fw_xinli.bin.ihex`，转换后放在
  本目录的 `focaltech_ts_fw_xinli.bin`（59576 字节）；`build-modules.sh` 用
  `xxd -i` 生成 `focaltech_fw.inc` 编入 `cannon_touch.ko`。
- 固件启动后通过寄存器 0xA3 验证芯片 ID（0x87）。触摸数据用 DATA_PACKAGE
  (0x3F) 读取 90 字节 + CRC16/Kermit 校验，解析 10 点 MT 协议 B 坐标，
  注册输入设备 `cannon-touch`。
- 当前用 4ms 的 delayed_work 轮询 GPIO14 低电平后读一帧触摸数据；后续休眠
  适配时可改为 EINT/中断唤醒。`debug=1` 模块参数可打印帧和坐标调试信息。

## 按键（音量 + / -，电源）

本机只有音量加、音量减和电源键：

- 音量键：MTK keypad 控制器（0x10010000），`KP_MEM1` bit0/bit1（按下为 0），
  对应厂商 DTBO 的 KEY_VOLUMEUP / KEY_VOLUMEDOWN。硬件已由 LK 使能
  （KP_EN=1，KP_SEL=0x1c70，debounce=0x400），驱动只补写 debounce。
- 电源键：MT6359P PMIC `TOPSTATUS`（0x2a）bit1（0=按下，1=松开），通过
  `cannon_battery.ko` 导出的 `cannon_pmic_read16` 读取；因此 ramdisk 中必须
  先加载电池模块再加载按键模块。
- 输入设备 `cannon-keys`，注册 KEY_VOLUMEUP、KEY_VOLUMEDOWN、KEY_POWER，
  10ms 轮询去抖（3 次一致才上报）。`debug=1` 可打印按键状态变化。

## 构建

```bash
bash build-modules.sh /path/to/matched-built-kernel
```

`cannon_touch.ko` 和 `cannon_keys.ko` 放入 initramfs 根目录，由 `/init` 在电池
模块之后加载。内核需开启 `CONFIG_INPUT_EVDEV`（`kernel/cannon.config` 已开启）。

## 真机验证（v20）

- `/dev/input/event0` = cannon-keys，`/dev/input/event1` = cannon-touch。
- 触摸：手指点击/滑动产生 ABS_MT_POSITION_X/Y、ABS_MT_TRACKING_ID、BTN_TOUCH
  事件，坐标随滑动连续变化，抬起后 tracking_id=-1/BTN_TOUCH=0。
- 按键：音量减 114、音量加 115、电源 116 均产生按下/松开事件。
