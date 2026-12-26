# V4L2 媒体服务

桌面应用通过 V4L2 M2M 调用[内核编解码器](../../kernel/video/)。cannon-v4l2 注册前端，cannon-native 按需调度 AVC 解码与 H.264、HEVC 编码。其他解码服务共用会话锁。默认桌面账号为 qq，部署前按实际账号统一调整服务配置与代理程序。

## 运行库和基础服务

准备本机原厂 32 位运行库、设备树和兼容的 Android 工具链。将解包目录按 [runtime.py](runtime.py) 的路径组织到 stock/，在本目录执行下列命令。生成的 probe/ 仅供本机运行。

```sh
python3 runtime.py
python3 video_devinfo.py "$STOCK_FDT" probe
clang --target=armv7a-linux-androideabi30 -fPIC -Os -shared -nostdlib -fuse-ld=lld \
  -Wl,-soname,libcannon_event.so -o probe/vendor/lib/libcannon_event.so vpud_event.c
```

使用 root 所有、权限 0700 的 /opt/cannon-player/vdec。放入 probe/、cannon_venc.ko、cannon_vcu_caps.ko、v4l2-mem2mem.ko、logdw.py、avc-info.py、avc-count.py、ffmpeg-m2m.sh、v4l2_decode.py 和可执行的 ffmpeg。另在 /opt/cannon-player/usr 下准备带 V4L2 M2M 的发行版 FFmpeg、ffprobe、mpv 和依赖库。

关闭正在使用编解码设备的程序并停止相关服务后，在手机上从本目录执行 `MODULE_DIR=/path/to/modules bash install-media-services.sh`。MODULE_DIR 指向与目标模块一致的构建产物。安装脚本检查已有运行环境并安装单元和会话脚本。vcu-session.sh 通过独立挂载空间和受限身份运行 vpud，运行目录仅允许管理员写入。

## 可选解码服务

在 /opt/cannon-player 下建立对应的 root 私有目录。每个目录放入 hevc-broker.py、cannon_vcu_caps.ko 和表中的前端模块。安装对应的单元到 /etc/systemd/system 后执行 systemctl daemon-reload，按需启用服务。

| 子目录 | 前端 | 服务 |
| --- | --- | --- |
| hevc | cannon_hevc.ko | cannon-hevc.service |
| vp8 | cannon_vp8.ko | cannon-vp8.service |
| vp9 | cannon_vp9.ko | cannon-vp9.service |
| mpeg | cannon_mpeg2.ko、cannon_mpeg4.ko、cannon_h263.ko | cannon-mpeg@.service，实例为 mpeg2、mpeg4 或 h263 |

可将 [cannon-mpv.conf](cannon-mpv.conf) 合入用户的 mpv 配置。FFmpeg 使用 h264_v4l2m2m 或 hevc_v4l2m2m 编码，GStreamer 使用 v4l2h264enc 或 v4l2h265enc。仅向受信任的账号开放设备，避免提交未知来源的码流。
