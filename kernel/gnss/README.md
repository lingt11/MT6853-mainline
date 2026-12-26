# Cannon GNSS

内核通过 WMT/STP 接入 MT6853。/dev/gnss0 传输 MTK 二进制报文。应用使用[导航服务](../../userspace/gnss/)提供的 NMEA 串口。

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
```

模块注册时不上电。首次打开和原始写入要求 CAP_SYS_RAWIO，请限制节点权限。打开期间阻止系统休眠。STP 回调缺少同步注销接口，模块驻留至重启。
