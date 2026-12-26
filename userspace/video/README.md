# VCU 原厂运行库

应用直接使用 [V4L2 M2M](../../kernel/video/)。只需要驱动内解码时可省略本目录。H.264 解码、H.264 和 HEVC 编码需要本机 ARM32 的 vpud。编码仅在准备工作区时启动 vpud，H.264 解码在首个有效输入到达后启动。

准备本机原厂 32 位运行库、设备树和兼容的 Android 工具链。将解包目录按 [runtime.py](runtime.py) 的路径组织到 stock/，在本目录执行下列命令。生成的 probe/ 仅供本机运行。

```sh
python3 runtime.py
python3 video_devinfo.py "$STOCK_FDT" probe
clang --target=armv7a-linux-androideabi30 -fPIC -Os -shared -nostdlib -fuse-ld=lld \
  -Wl,-soname,libcannon_event.so -o probe/vendor/lib/libcannon_event.so vpud_event.c
```

将 probe/ 放在仅 root 可访问的 /opt/cannon-player/vdec/ 下，父目录由 root 持有且禁止组和其他用户写入。probe/ 内程序、库和设备信息须允许 UID 65534 读取和遍历。私有运行库及设备信息留在本机。

在目标系统上安装 [vpud.py](vpud.py) 和 [cannon-vpud.service](cannon-vpud.service)。需要 Python 3、util-linux、ARM32 兼容内核和相应的 futex 支持。

```sh
install -Dm644 vpud.py /usr/lib/cannon/vpud.py
install -Dm644 cannon-vpud.service /etc/systemd/system/cannon-vpud.service
systemctl daemon-reload
systemctl enable --now cannon-vpud.service
```

升级前停用旧版各格式服务并移除旧模块的加载配置。会话由 cannon_video 互斥管理。服务阻塞等待 /dev/cannon-vpud 请求，在私有挂载、PID 和网络命名空间中运行原厂进程。/dev/cannon-vcu 仅供该进程使用。

## 桌面应用

需要开放桌面账号时，在首次加载模块前将 `options cannon_video desktop_uid=数字UID` 写入 /etc/modprobe.d/cannon-video.conf，替换为实际 UID，并授予对应视频节点的访问权限。该用户的所有进程均可提交码流。显示与视频仍共用 DMA 映射域，仅处理可信来源。

使用支持 V4L2 M2M 的 FFmpeg 或 GStreamer。mpv 的可选配置见 [cannon-mpv.conf](cannon-mpv.conf)。格式超出驱动能力或设备忙时，由播放器决定是否切换软件解码。
