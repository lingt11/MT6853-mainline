# Cannon GNSS 实验驱动

当前实现 Linux GNSS 字符设备和 WMT/STP 通道。打开节点时启用 GPS，最后一个文件关闭时请求断电。真机观察到 VCN28 开关和 GPIO87 在 GPS_L1_ELNA_EN 与低电平间切换。8 秒只读测试和随后单独的版本查询均未收到数据。尚不能定位，也未配置 gpsd。

## 构建

使用同版本内核源码、输出目录及本项目移植的 MT6853 connectivity 源码。设备树需包含 consys 的三个 gps_lna 引脚状态。在原有 WMT 模块构建命令的 KCFLAGS 中追加 `-DCONFIG_MTK_COMBO_GPS_MODULE=1`，使 WMT 注册 GPS 操作。保持原厂 Android 字符设备关闭。同步替换 boot 早期加载和根文件系统的 wmt_drv.ko，勿在线卸载正在提供网络的 WMT。

当前内核未启用 CONFIG_GNSS，脚本从同一内核构建外置 GNSS 核心。进入本目录，导出以下绝对路径后执行 `sh build.sh`。

- KERNEL_SRC 和 KERNEL_OUT 分别指向 Linux 源码和构建目录
- VENDOR_SRC 指向含 drivers/misc/mediatek 的厂商源码根目录
- WMT_SYMVERS 指向 connectivity/common/Module.symvers
- LLVM_BIN 指向 clang 所在目录

将 gnss.ko 和 cannon_wmt_gnss.ko 安装至目标内核模块目录，运行 depmod -a。确认 WMT 已上线后以 root 执行

```sh
modprobe cannon_wmt_gnss allow_power=1
python3 check.py
```

模块注册不主动上电。首次打开和原始写入要求 CAP_SYS_RAWIO，请限制节点权限。测试只统计字节及报文特征，不输出原文。打开期间阻止系统休眠。STP 回调缺少同步注销接口，模块驻留至重启。

## DSP 实测

使用原厂 mnld 对应的型号字段 0x220 和芯片标识 0xffff6853。驱动只处理 STP，原厂 libmnl 在隔离目录中运行。打开设备后发送 116 字节初始化帧，收到 0xfe31 回复。之后原厂库生成 52 个 0xfe0c 分片，逐片收到匹配序号的 0xfe32 确认。发送后续命令后收到周期性 DSP 二进制报文。长度字段低 12 位表示长度，校验覆盖转义前的完整长度字段与载荷。

仅握手运行 `python3 handshake.py`。完整测试需要自行准备仅 root 可修改的独立 lab 目录，放入匹配的 Android arm64 linker64、libc.so、libm.so、libdl.so、libc++.so 和本机原厂 libmnl.so。不要放入系统数据或设备节点。编译和真机测试分别执行

```sh
sh build-bridge.sh /path/to/lab
python3 stream_test.py /path/to/lab
```

脚本固定原厂库摘要，校验分片序号、大小和校验和，完成后只接收 36 帧，输出类型统计，关闭设备。当前适配器只模拟必要的 Android 接口，未实现完整导航回调、时间和校准配置。没有验证 NMEA 或卫星定位，尚不可交给 gpsd。
