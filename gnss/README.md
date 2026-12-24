# Cannon GNSS 实验驱动

手机上的原厂 MNL 库负责导航解算。内核节点 `/dev/gnss0` 传输 MTK 二进制报文，Linux 应用读取 `/run/cannon-gnss/nmea`。真机已输出校验通过的 GGA、GSA、RMC、VTG 和 GSV。GGA 质量为 0 或 RMC 状态为 V 时不能使用其中的坐标。

## 使用

等 Wi-Fi 和 WMT 上线后启动按需服务。服务不随系统自动启动。建议在开阔处测试冷启动。

```sh
sudo systemctl start cannon-gnss
sudo python3 /opt/cannon-gnss/fix_check.py --seconds 180
sudo systemctl stop cannon-gnss
```

需要给应用提供数据时保持服务运行，串口为原始模式，使用 CRLF 行尾和 NMEA XOR 校验。服务启动时创建串口，停止时移除并释放 GPS 电源。运行期间阻止系统休眠。端口默认只允许 root 访问。一次使用一个读者，多个程序会争抢字节。若装有 gpsd，可在退出检查程序后使用只读方式接入该端口。

`fix_check.py` 通过同一 UTC 秒的有效 GGA 与 RMC、参与解算的卫星数和坐标格式判断定位，成功返回 0，未定位返回 1。只输出计数和状态。应用读取的 NMEA 包含真实位置，请勿公开。没有联网辅助定位或位置历史记录。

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

## 导航服务部署

需要手机原厂 arm64 libmnl.so、兼容的 Android linker64、libc.so、libm.so、libdl.so、libdl_android.so 和 libc++.so。将它们放在仅 root 可写的独立 lab 目录。仓库不包含这些二进制文件。桥接程序依赖特定 MNL ABI，脚本固定库摘要和启动帧，不能直接更换型号。

```sh
sh build-bridge.sh lab
```

把构建后的 lab 目录以及 bootdsp.py、stream_test.py、fix_check.py 放入手机 /opt/cannon-gnss，安装 cannon-gnss.service 到 /etc/systemd/system 并执行 systemctl daemon-reload。

服务将原厂库放在独立根目录中，以非特权用户运行，禁用外部网络与物理设备访问。宿主程序独占原始 GNSS 接口，检查初始化报文、52 个固件分片和返回序号，按类型和长度筛选导航命令。MT6853 型号字段为 0x220，引脚为 GPIO87。当前采用本机原厂 GPS 配置中的 26 MHz、0xff 和 2000 回退值。单独运行 handshake.py 仅做最小握手，不要和导航服务同时运行。
