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

## 继续调试

原厂 stp_chrdev_gps.c 的 ioctl 8 读取 WMT 芯片信息，不能证明 GPS 数据通道应答。原厂 libmnl 的 GFNS 发送路径包含 MCU 确认处理。下一步核对 mnld 与 libmnl 启动时的 STP 和 FWCTL 交互，区分用户态初始化缺失和 STP 接收问题。尚未确认固件直接输出 NMEA。

## DSP 握手

在上述设备上运行 `python3 handshake.py`。脚本核对 WMT 标识，只发送一次 116 字节的原厂 BootDSP 初始化请求。真机回复 20 字节，类型 0xfe31，校验通过。脚本不会下发 DSP 代码。

隔离运行的原厂 libmnl 接收该回复后发出 0xfe0c 分片。首片序号 1，线上 1419 字节，解转义后 1412 字节。未转交分片时观察到相同序号三次。帧体中的 AA 编码为 DE DF，DE 编码为 DE E0。长度和累加校验均基于转义前的数据。下一步需核对板级初始化参数、固件来源和分片确认，再测试完整启动。当前不能用 gpsd 读取定位。
