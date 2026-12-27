# Cannon NMEA 服务

## 导航服务部署

需要手机原厂 arm64 libmnl.so、兼容的 Android linker64、libc.so、libm.so、libdl.so、libdl_android.so 和 libc++.so。将它们放在仅 root 可写的独立 lab 目录。仓库不包含这些二进制文件。桥接程序依赖特定 MNL ABI，脚本固定库摘要和启动帧，不能直接更换型号。

```sh
sh build-bridge.sh lab
```

把构建后的 lab 目录以及 bootdsp.py、nmea.py 放入手机 /opt/cannon-gnss，安装 cannon-gnss.service 到 /etc/systemd/system 并执行 systemctl daemon-reload。

服务以非特权身份在独立根目录中加载原厂库。宿主程序独占原始 GNSS 接口。

## 使用

等 Wi-Fi 和 WMT 上线后启动按需服务。服务不随系统自动启动。

```sh
sudo systemctl start cannon-gnss
# 使用完毕后停止服务
sudo systemctl stop cannon-gnss
```

需要给应用提供数据时保持服务运行，串口 `/run/cannon-gnss/nmea` 为原始模式，使用 CRLF 行尾和 NMEA XOR 校验。服务启动时创建串口，停止时移除并释放 GPS 电源。运行期间阻止系统休眠。端口默认只允许 root 访问。一次使用一个读者，多个程序会争抢字节。若装有 gpsd，可使用只读方式接入该端口。

应用读取的 NMEA 包含真实位置，请勿公开。
