# Cannon 视频编解码

MT6853 已在真机上通过 FFmpeg 和 V4L2 M2M 完成 H.264 与 HEVC 硬件编解码。编码支持 IDR、P 帧和目标码率调节，H.264 解码支持受限的 Baseline、Main 和 High 码流。可同时注册编码和解码两个节点，每次执行一个任务。桌面 mpv 支持自动尝试 H.264 硬解，可选独立的 HEVC、VP8、VP9、MPEG-2、MPEG-4 Visual 和 H.263 硬解服务。尚未接入 Android MediaCodec。

## MPEG-2、MPEG-4 Visual 和 H.263 硬解

三个 V4L2 M2M 节点使用 MT6853 VLD 硬件，输出 NV12。每个 OUTPUT 缓冲区提交一张完整图像，最多 1047552 字节。码流和图像地址均由内核管理，应用不能传入寄存器指令。驱动检查头部、尺寸和缓冲区，等待中断及末宏块完成，复用参考帧前等待图像转换结束。各节点与其他编解码器共用设备锁，每次只运行一个任务，按需分配 23 MiB 的解码工作区。MDP 负责将 MM21 图像转换成 NV12，包含 QCIF。沿用已有的转换失败回退和停机保护。

| 节点 | 当前可提交的格式 | 真机短样片 |
| --- | --- | --- |
| MPEG2 | 逐行 4:2:0 帧图像，默认量化矩阵，每行一个切片，宽 160–1920、高 128–1088，均为 16 的倍数 | 320×240，4 帧 |
| MPEG4 | MPEG-4 Part 2 Simple 的矩形 VOL 子集，方形像素，首帧带 VOL，宽 160–1280、高 128–720，均为 16 的倍数 | 320×240，4 帧，另测 1280×720 单帧 |
| H263 | 基础短头模式，128×96、176×144、352×288、704×576、1408×1152 | 176×144，4 帧，另测 704×576 单帧 |

当前只接入 I/P 帧。切换尺寸要重新设置队列。未覆盖 B 帧、隔行视频、复杂 VOL、可选 H.263 工具和只有容器外带头部的输入。表中尺寸范围是驱动接受的范围，实测仅覆盖最后一列。短样片中每种格式的四帧均完整输出，FFmpeg 报告零解码错误。与参考像素的 PSNR 依次约为 68.9、49.1、49.7 dB。MDP 转换结果与相同硬解帧的线性拷贝结果一致。共享 DMA 域的限制仍然存在，仅用于可信码流。

用已配置的目标内核构建，再在手机已有 Cannon V4L2 桌面服务的基础上安装。保留现有的设备锁和桌面账号限制。以下构建命令在 video 目录运行，安装命令在手机上包含对应文件的目录以 root 执行。

```sh
make -C "$KDIR" M="$PWD" cannon_vcu_caps.ko cannon_mpeg2.ko cannon_mpeg4.ko cannon_h263.ko
```

```sh
install -d -m700 /opt/cannon-player/mpeg
install -m600 cannon_vcu_caps.ko cannon_mpeg2.ko cannon_mpeg4.ko cannon_h263.ko \
  hevc-broker.py /opt/cannon-player/mpeg/
install -m644 cannon-mpeg@.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable --now cannon-mpeg@mpeg2.service cannon-mpeg@mpeg4.service cannon-mpeg@h263.service
```

应用可根据 FourCC 选择设备，设备编号会随启动顺序变化。示例用直通时间戳保留裸流的每一帧。未修改 mpv 默认白名单。

```sh
ffmpeg -c:v mpeg2_v4l2m2m -f mpegvideo -i clip.m2v -fps_mode passthrough -f null -
ffmpeg -c:v mpeg4_v4l2m2m -f m4v -i clip.m4v -fps_mode passthrough -f null -
ffmpeg -c:v h263_v4l2m2m -f h263 -i clip.h263 -fps_mode passthrough -f null -
```

### HEIF 的 HEVC 单图载荷

原有 HEVC 编码节点可输出单张 IDR。本轮让 HEVC 解码节点识别同一硬件编码器产生的 32×32 CTU、底部裁切、IDR_W_RADL 码流。沿用 320×240、1280×720、1920×1080、3840×2160 四档参数集，受单帧输入上限约束。320×240 和 1280×720 的各一张合成图已通过硬编和硬解，解码像素与参考逐字节一致。现有 HEVC 服务空闲时，将同版 `cannon_vcu_caps.ko` 安装到 `/opt/cannon-player/hevc/` 供下次请求使用。

这里仅支持单图的硬件编解码。应用负责 HEIF 容器和 hvcC 转换，提交带匹配 VPS、SPS、PPS 的 Annex B 数据。未验证 HEIC 文件端到端读写，不支持任意相机 HEIC、网格拼图或多图序列。

```sh
ffmpeg -i input.png -vf 'scale=1280:720,format=nv12' -frames:v 1 \
  -c:v hevc_v4l2m2m -g 30 -bf 0 -b:v 4M -f hevc still.hevc
ffmpeg -c:v hevc_v4l2m2m -f hevc -i still.hevc -frames:v 1 -f null -
```

### 原厂接口范围

VCU 返回的 FourCC 也包含原厂软件库。Cannon 的 MPEG-4 和 H.263 编码入口使用 `MP4SwEnc` 和 `libmp4enc_sa.ca7.so`。WVC1 解码入口加载 `libvc1dec_sa.ca7.so` 的 `GetVC1DecoderAPI`，该库提供 `VC1SwDecDecode`。这三项未找到可复用的硬件提交路径，没有注册对应的硬件节点。

## AV1 软件编解码

Cannon 的 Arch 桌面使用 CPU 处理 AV1。FFmpeg 和 mpv 使用 dav1d 解码，FFmpeg 使用 libaom 编码。GStreamer 可用 `dav1ddec` 解码、`av1enc` 编码，也可交给 `decodebin` 自动选择解码器。保留 mpv 的硬解白名单 `h264,hevc,vp9,vp8`，不注册 AV1 硬件节点。应用需重启才能发现新增插件。

[联发科天玑 800U 规格](https://i.mediatek.com/dimensity-800U)未列出 AV1。本机原厂 `media_codecs_c2.xml` 中的 AV1 组件为 `c2.android.av1.decoder`。用匹配本机的设备信息运行 `SIZES=1` 查询，VCU 返回下表。表中列的是原厂报告的格式，主线驱动已接入的子集见本文开头。

| 方向 | 原厂返回的 FourCC |
| --- | --- |
| 解码 | H264、H265、HEIF、MPG2、MPG4、H263、VP80、VP90、WVC1 |
| 编码 | H264、H265、HEIF、MPG4、H263 |

### 安装与使用

在完整的 Arch Linux ARM 上，可通过发行版的 `ffmpeg`、`mpv`、`gst-plugin-dav1d`、`gst-plugins-bad` 和 `gst-plugins-good` 提供上述功能。使用带 libaom 和 libdav1d 的发行版 FFmpeg。下文的精简版 FFmpeg 仅用于硬件测试。

已有 Cannon 私有运行环境时，保留原来的 FFmpeg 和 mpv。可从与手机 GStreamer 版本匹配且已验证发行版签名的 `gst-plugin-dav1d` 和 `gst-plugins-bad` 包分别提取 `usr/lib/gstreamer-1.0/libgstdav1d.so` 和 `usr/lib/gstreamer-1.0/libgstaom.so`。本机已有系统 `libdav1d.so.7`，libaom 仅在私有运行环境中提供。此时在构建目录中只改插件副本的依赖名，保留系统动态库搜索路径。

```sh
patchelf --replace-needed libaom.so.3 /opt/cannon-player/usr/lib/libaom.so.3 libgstaom.so
```

将两个插件以 root 所有、0644 权限装入手机 `/opt/cannon-player/gst/`，由 qq 在项目的 video 目录运行 `bash configure-player.sh`。该脚本保留已有用户插件，优先使用已安装的系统 AV1 插件。若已有自定义 mpv 配置，按提示手动合并。使用以下命令检查和转码。

```sh
bash check-av1.sh
ffmpeg -i input.mp4 -c:v libaom-av1 -usage realtime -cpu-used 8 -threads 4 \
  -row-mt 1 -lag-in-frames 0 -crf 36 -b:v 0 -pix_fmt yuv420p -c:a aac output-av1.mp4
mpv output-av1.mp4
```

真机简测采用 640×360、8 帧无声合成片。mpv 选择 libdav1d 播放至结尾，GStreamer 的 MP4 自动解码和 AV1 编码后解码均输出 8 帧 I420。未测长时间吞吐、10 位或 4K 实时性能。软件编码耗费 CPU，长时间录制优先选用下方硬编码。

## 桌面应用连续硬编码

安装匹配的 `cannon_venc.ko`、`cannon_vcu_caps.ko`、`native-broker.py` 和 `test-caps.sh`，沿用私有原厂环境与 `cannon-v4l2.service`、`cannon-native.service`。升级前先退出编解码应用，确认后端空闲，再停止这两个服务并更新文件。先启动前端，再启动按需服务。由服务指定的桌面账号 qq 直接调用，应用无需 root、临时输入文件或逐次启动服务。

以 16:9 视频为例，下面两条命令分别输出 HEVC 和 H.264，可任选其一。使用软件解码输入，避免同一进程同时占用硬解和硬编。输出为 720p30，音频按需转为 AAC。

```sh
ffmpeg -i input.mp4 -vf 'fps=30,scale=1280:720:out_color_matrix=bt709:out_range=tv,format=nv12' \
  -c:v hevc_v4l2m2m -b:v 6M -g 30 -bf 0 -c:a aac output-hevc.mp4
ffmpeg -i input.mp4 -vf 'fps=30,scale=1280:720:out_color_matrix=bt709:out_range=tv,format=nv12' \
  -c:v h264_v4l2m2m -b:v 6M -g 30 -bf 0 -c:a aac output-avc.mp4
```

GStreamer 可用 `v4l2h265enc` 或 `v4l2h264enc`。编码器由插件自动关联设备，无需设置 `device`。以下示例用合成画面输出 HEVC 裸流。

```sh
gst-launch-1.0 -q videotestsrc num-buffers=6 pattern=ball ! \
  video/x-raw,format=NV12,width=1920,height=1080,framerate=30/1,colorimetry=bt709 ! \
  v4l2h265enc output-io-mode=mmap capture-io-mode=mmap ! filesink location=demo.hevc
```

驱动按预设报告固定的 H.264 Baseline、HEVC Main 及对应 Level，HEVC 在 4K 使用 High Tier。更换分辨率时，驱动同步更新 V4L2 控件以匹配码流头。应用不能任意改变这些字段。

应用需要支持 V4L2 M2M 单平面 MMAP，并选择对应硬件编码器。节点沿用 `Cannon H264 Encoder` 名称，编号可能变化。设置 OUTPUT 为 NV12、CAPTURE 为 HEVC 或 H264，两个队列须使用相同尺寸。可选 320×240、1280×720、1920×1080、3840×2160。高清预设使用 BT.709 有限范围，240p 使用 BT.601 矩阵。只支持 8 位、30 Hz、IDR 与 P 帧，GOP 为 1–30，码率为近似目标。

格式查询和协商不启动硬件。首次申请缓冲区时按需准备独占工作区，每个队列最多 8 个缓冲区，通过 QBUF 和 DQBUF 循环使用，无需预报总帧数。结束时排空并关闭设备，关闭后释放后端。更换尺寸或编码格式需重新打开设备。与其他硬件编解码任务互斥，忙时应用可等待或选择软编。旧版管理员批处理的 60 帧限制仅适用于文件入口。共享 DMA 的限制见下节。

真机简测使用 qq 账号下的发行版 FFmpeg，以 720p30、6 Mbit/s、GOP 30 将合成动画直接写成 MP4。HEVC 和 H.264 均回读 65 帧，按相同色彩矩阵比较，最低逐帧 PSNR 分别为 44.84 和 47.06 dB。随后 H.264 硬解回读 65 帧，解码错误为零。

补齐档次控件后，GStreamer 直接编码 1080p，H.264 和 HEVC 各回读 6 帧。FFmpeg 另用 4K HEVC Main Level 5.1 编码 65 帧，MP4 包数为 65，软件解码通过。该次短片的内核首末帧处理跨度为 1.61 秒，包含启动及生成输入的 FFmpeg 总用时为 2.66 秒。输出文件标记为 30 fps，整次运行约 24 帧/秒，持续实时 4K30 尚未验证。

## 桌面播放器直连

qq 账号下的 mpv 打开普通文件即可尝试 v4l2m2m-copy。已取消路径限制和逐帧 SHA-256 核准。普通枚举不启动后端。设置 H.264 队列格式时，cannon-native.service 按请求编号和尺寸拉起后端。驱动仍检查帧头、尺寸和缓冲区。一次只运行一个任务，桌面 H.264 解码会话上限为 432000 帧或 6 小时。下文专用入口的 300 帧和 55 秒限制另计。

当前目标为逐行 8 位 4:2:0 H.264，桌面解码按会话协商偶数宽高，宽 320–3840、高 240–2160，编码仍用四档预设。该范围为驱动协商范围，新增尺寸未经实机播放。只接受宏块补齐后的右侧和底部裁剪，硬件行宽须按 16 对齐且不超过向上补齐到 64 的宽度。中途变更尺寸需重新打开。超过 1080p 像素数沿用高档电压及内存检查。参考帧、切片和 GOP 结构仍有限制。mpv 遇到解码错误时尝试软件回退。其他播放器需要支持 V4L2 M2M，自动选择和回退由客户端决定。可显式调用以下接口。

```sh
ffmpeg -c:v h264_v4l2m2m -i input.mp4 -f null -
gst-launch-1.0 filesrc location=input.mp4 ! qtdemux ! h264parse config-interval=-1 ! v4l2h264dec capture-io-mode=mmap output-io-mode=mmap ! fakesink
```

解码失败后停止提交、唤醒等待者并向客户端报告错误。关闭后检查模块引用和硬件空闲状态。无法确认停机时保留映射并暂停桌面入口，可能需要重启。显示、相机与编解码共用 M4U 组 0，qq 下的进程都可提交视频。异常 DMA 仍可能损坏内存或导致卡机，建议使用可信来源。

在已有 #152 专用运行环境上部署时，先退出播放器，停止 cannon-native 和 cannon-v4l2 并确认前后端模块均已卸载。将套件内的 cannon_venc.ko 和 cannon_vcu_caps.ko 安装到 /opt/cannon-player/vdec/，再由 root 运行 bash install-media-services.sh。由 qq 运行 bash configure-player.sh，已有 mpv 配置需手动合并全局设置并移除旧样片条件。套件不含厂商运行环境。

此前固定分辨率版真机简测中，mpv 自动硬解 720p 双切片样片，五参考帧样片回退软件播放到结尾，再开 720p 恢复硬解。GStreamer 显式硬解 18 帧均匹配参考结果。

## 发行版客户端与按需服务

当前手机使用 Arch Linux ARM 的 mpv.desktop 作为 MP4 默认项。普通打开使用上述 mpv 配置。/usr/local/bin 下的 mpv、ffmpeg 和 ffprobe 仅为发行版二进制定位依赖库。安装同名系统软件后优先调用 /usr/bin。原有 Cannon Player 仍可选。

cannon-v4l2.service 在匹配的 #152 至 #154 系统注册 V4L2 M2M 编解码节点，闲置时不加载 VCU 后端。按名称识别节点，编号可能改变。cannon-vdec.service 仅在需要时加载后端，独占单个会话。cannon-media@ 启动指定客户端，使用挂载命名空间隐藏相机节点，登记进程身份并降权为 qq。mpv 使用 wayland-1。客户端自行打开 V4L2 节点，不通过外部像素管道传画面。只用管理员确认的合成样片，仍依赖原厂服务及共享 DMA。不要为任意用户赋予模块或服务管理权限。

在 /opt/cannon-player/vdec 放入单一 root 所有、0644、无硬链接和符号链接的 input.mp4。每次只运行一个客户端，等后端退出再进行下一次。独立服务支持固定尺寸的受限 H.264，最多 300 帧，客户端上限 50 秒，后端 55 秒。不要将下文长片专用入口的能力套用于该服务。以下命令由管理员运行。

```sh
systemctl start cannon-media@mpv.service
systemctl start cannon-media@ffmpeg.service
systemctl start cannon-media@gst.service
systemctl start cannon-media@gst-check.service
journalctl -b -u cannon-vdec.service -n 12
```

mpv 选择 --vd=h264_v4l2m2m，mpv-check 为静音测试变体。FFmpeg 选择 -c:v h264_v4l2m2m 并写 distribution.framehash。gst 为隔离插件枚举，gst-check 使用 qtdemux、h264parse config-interval=-1、v4l2h264dec capture-io-mode=mmap output-io-mode=mmap 及 checksumsink。保留只读 DMA-BUF 导出限制。兼容 GStreamer 通用 AUD 和 PPS 后、IDR 前的单条编码器 SEI。验收时检查 VDEC_CLOSED 的帧数，服务启动成功本身不能证明硬解。

使用 6 秒合成片验证，mpv 的 VDEC 计数 150，同时有 PipeWire 和 GPU NV12 输出。发行版 FFmpeg 和 GStreamer 分别逐帧比对 150 帧成功。编码用 root 私有目录下 input.nv12，运行 `systemctl start cannon-venc@240.service` 得到 encoded.mp4。高度按预设选择，限 1 至 30 帧，输出会覆盖。320×240 六帧已验证。系统未重启验证。

install-media-services.sh 面向已有匹配私有运行环境的设备，需预先准备 /opt/cannon-player/usr/bin 的发行版客户端及配套库、gst 目录中的 libgstvideo4linux2.so 和 libgstisomp4.so、vdec 目录下的同版工具、模块及原厂环境。脚本不会下载这些依赖或切换桌面关联。停止使用时，待任务结束再执行 `systemctl disable --now cannon-v4l2.service`。

## 早期桌面入口和带音轨的管道播放

Cannon Player 作为备用入口保留。点击文件或从应用列表打开，未指定文件时弹出 Zenity 选择器。触摸使用 mpv 屏幕控制条。空格暂停或继续，左右键跳转 5 秒，上下键调节音量，M 静音，F 全屏，Q 退出。使用 PipeWire 音频时钟和 GPU 输出。桌面入口以普通用户打开本地文件，使用 mpv 自带解码器，不把任意文件传给特权 VDEC 服务。

实际部署使用 /opt/cannon-player 下的私有 Arch Linux ARM mpv 0.42.0 和 FFmpeg 9.1 依赖，签名包经 pacman 校验后解包，私有 mpv 的 /usr/lib/libmujs.so 依赖用 patchelf 改为 libmujs.so。包内不分发这些第三方二进制或原厂环境。已有发行版 mpv、zenity、xdg-utils 和 desktop-file-utils 的新环境可用 root 执行 bash install-player.sh 用户名。该脚本注册当前用户的 MP4 默认项，已有安装时退出。

专用入口在手机 /opt/cannon-player/vdec，需管理员选择可信固定帧率、零起点、含单一音轨的 input.mp4，文件本身需允许桌面用户通过继承的只读描述符读取，外层目录保持 root 0700。使用与当前内核匹配的模块。执行以下命令。

```sh
cd /opt/cannon-player/vdec
bash av-play.sh qq wayland-1
```

VDEC 通过逐帧管道给 mpv 提供 NV12，mpv 另从同一个 MP4 读取音轨并同步播放。该入口不走下节的直接显示路径。为限制内存消耗，向前缓存 96 MiB、向后缓存 64 MiB，跳转仅限缓存，长暂停受硬件会话超时约束。需要任意定位时用桌面入口。默认没有开机特权服务。

实测使用 av6.mp4，6 秒 320×240 25 fps H.264 和 48 kHz AAC，静音输出至 PipeWire。桌面关联和 VDEC 两条路径均在 1.16 秒暂停，跳至 2.40 秒，恢复后读到 3.40 秒。硬解收到 150 帧。播放及恢复时读到的绝对音视频差均小于 3 毫秒，仅为采样点。未实测扬声器响度或物理屏幕延迟。

## Wayland 直接导入 NV12

在下文的 root 私有 0700 工具目录中准备配套模块、原厂环境、私有 FFmpeg 和一个可信 input.mp4。工具包已附 ARM64 的 cannon-display。源码构建可在具备 wayland-client 开发库、wayland-protocols 和 wayland-scanner 的 ARM64 环境运行 `bash build-display.sh`，或指定 SYSROOT 交叉构建。按实际桌面用户名和套接字运行。

```sh
bash direct-avc.sh qq wayland-1
```

本入口处理单个固定尺寸的合成片。V4L2 客户端以只读方式导出 NV12，经私有 SOCK_SEQPACKET 套接字逐帧传递文件描述符。窗口程序降为桌面用户，使用 linux-dmabuf v3 和 xdg-shell，要求合成器声明支持线性 NV12。两个平面共用一个描述符，色度偏移为宽乘高。显示端没有传输整帧像素的管道。解码器内部仍有图块转换，默认播放不在 Python 端映射或读取输出像素，使用 --verify 时才读取并计算摘要，合成器内部是否复制取决于其实现。

额外分配一个 CAPTURE 槽位。提交下一帧后等待上一帧 wl_buffer.release 才允许复用上一槽位。最后提交空缓冲区并等待最后一帧归还。关闭窗口、断开连接或超时会终止本轮任务。缺少协议或格式支持时，另选下方 GStreamer 入口。在手机 #152 上以 720p25 双切片样片验证，18 帧全部提交并归还，NV12 逐帧摘要完全一致。归还事件不保证每帧已在物理屏幕上扫描输出。

### 长片与校验模式

直接显示和 player-stream.sh 对固定帧率、固定尺寸、非分片 MP4 单独放宽到 432000 帧。该值是工具输入上限，实测上限为 1800 帧。保留原有 VDEC 单帧等待、显示应答超时和硬件保护。超过 300 帧时总时限取 55 秒加两倍向上取整的片长，Wayland 端每次提交及归还后重设进度定时器。独立 systemd 客户端与旧的分段验证仍保持原有界限。整片播放前仍先生成压缩码流 check.h264 并检查帧头，需留足磁盘空间。无音频、定位、暂停或任意文件兼容保证。

真机 #152 实测 1080p30，未开启逐帧哈希。300 帧用时 10.132 秒，1800 帧同一会话用时 60.146 秒，提交和归还均为 1800，首帧 142.35 毫秒。统计自 V4L2 启流前开始，未包括整片解封装，不能作为屏幕实际显示帧率。复现方式如下，第一条在电脑上用构建目录中的样片生成新文件，把生成的 input.mp4 放入手机专用目录。其余命令在手机目录任选其一，验证模式额外读回输出像素。

```sh
ffmpeg -n -stream_loop 5 -i mp4-1080.mp4 -map 0:v -c copy -movflags faststart input.mp4
bash direct-avc.sh qq wayland-1
bash direct-avc.sh --verify qq wayland-1
```

### 即时输出给 mpv 或 FFmpeg

使用已配置的 SSH 主机别名和实际私有目录。管理员负责手机上已选定的可信样片，本地播放器不需要管理员权限。与下方分段导出不同，player-stream.sh 在硬解过程中逐帧写出 Y4M，不等待整段原始像素落盘。该路径需要 CPU 拆分色度和较高的传输带宽，手机本地优先用 direct-avc.sh。

```sh
set -o pipefail
ssh -T cannon 'cd /path/to/kit && bash player-stream.sh' | mpv --no-config --no-audio -
ssh -T cannon 'cd /path/to/kit && bash player-stream.sh' | ffmpeg -v error -i pipe:0 -f null -
```

240p25 12 帧合成片经电脑 mpv 空输出读到结尾，FFmpeg 转回 NV12 逐帧摘要均匹配。这里使用显式管道，未改动系统解码器优先级。

## 手机本地逐帧播放

在下文的 root 私有工具目录中准备配套模块、原厂环境、私有 FFmpeg 和可信样片。手机桌面需有 GStreamer 的 rawvideoparse、videoconvert 和 waylandsink。用实际桌面用户名和 Wayland 套接字名替换示例参数。由管理员选择输入文件，图形进程降权运行。

```sh
bash play-avc.sh qq wayland-1 input.mp4
bash play-avc.sh qq check parts/*.mp4 > received.txt
python3 -I decode-series.py --stream input.mp4 > frames.nv12
```

私有 FFmpeg 只做视频解封装，客户端为每个访问单元生成时间戳，用 V4L2 M2M 提交给 VDEC。前端允许以 O_RDONLY | O_CLOEXEC 导出单平面 CAPTURE 队列的 NV12 缓冲区。参考帧、寄存器、压缩输入队列都不对播放器导出。客户端在 DQBUF 后执行 DMA_BUF_IOCTL_SYNC 开始读，读完并写入管道后结束同步，再次 QBUF。渲染进程只读标准输入的像素，不持有设备、DMA-BUF 或原厂服务句柄。

该路径不写整段 NV12 临时文件，不进行 Python 色度拆分。驱动仍要转换硬件图块，管道仍复制数据，未实现显示端零拷贝。首帧之前仍需完成整段解封装和头部检查。各段同尺寸、同帧率，独立重启后端。无声音、拖动定位或无缝播放。实时输出若中途失败，前面已写出的帧无法撤回。低速消费者可能触发原有超时，失败时检查保留的 job-*/status.log。不要将工具设置为 setuid 或开放用户提供的任意码流。

真机用 GStreamer checksumsink 接收 720p25 双切片和严格 B 金字塔各 18 帧，36 个 NV12 摘要按顺序匹配。另用 waylandsink 运行一段 18 帧合成片，进程正常结束。未人工确认面板画质。请使用本包配套前端，旧模块没有 VIDIOC_EXPBUF。

## 多参考、切片和分段

720p25 High 真机对照包括双参考配 B 帧、三参考配 B 帧、三参考配每帧两个切片、受限严格 B 金字塔四种合成片。每种 18 帧，NV12 逐帧 SHA-256 均与软件解码一致。每帧允许至多 16 个按宏块起点递增的切片，画面标识和活动参考数必须一致。仅双切片做过实测。严格金字塔仅验证 x264 的 ref=1、bframes=2、b-adapt=0、b-pyramid=strict、direct=spatial 组合，按预定顺序处理参考 B 和短期参考释放。

电脑端用系统 FFmpeg 和 ffprobe 分割可信封闭 GOP 样片。仅复制视频轨。每段必须以可独立解码的 IDR 开始，单个 GOP 不能超过上限。关键帧标志不足以证明独立性，手机端仍逐段校验码流。

```sh
python3 -I split-avc.py input.mp4 parts --limit 300
```

把 parts 放到手机的私有工具目录，在该目录执行以下命令。每段重建硬件会话，保留每次 300 帧和 55 秒限制。摘要按显示顺序逐行输出，标准错误给出从零累加的时间和分段尺寸。允许段间切换尺寸。原始输出要求所有段同尺寸、同帧率。任何失败都需丢弃已输出的部分结果，错误目录会保留供排查。只在退出成功后使用结果。

```sh
python3 -I decode-series.py parts/*.mp4 > series.sha
python3 -I decode-series.py --raw parts/*.mp4 > series.nv12
```

真机将 24 帧 240p 样片按 12 帧分段，再串接两个 720p 样片，合计 60 帧逐帧匹配。分段模式独立于上面的单文件长片测试，段间不保证无缝。脚本不保留音轨、原始剪辑时间线或可变帧率。

## 用 mpv 或 FFmpeg 读取硬解输出

在有播放器的电脑上通过已配置的 SSH 主机别名连接。把下例中的 cannon 和目录换成已配置的主机名与手机私有工具目录。手机仅处理事先放好的可信合成样片。播放端以普通用户运行，不需要访问手机设备节点。

```sh
set -o pipefail
ssh -T cannon 'cd /path/to/kit && python3 -I decode-series.py --y4m parts/*.mp4' | mpv --no-config --no-audio -
```

也可以将管道末端改为 `ffmpeg -v error -i pipe:0 -f null -`。输出为逐行 8 位 YUV420，按源帧率播放，约定 4:2:0 左侧色度位置。无音轨、无随机定位、不保留色彩元数据。要求各段尺寸及帧率一致。每段完成解码和摘要检查后才开始送出，段间可能停顿。未压缩视频对带宽要求高，720p25 约需 34.6 MB/s。实测手机两段 240p25 共 24 帧，经电脑 mpv 空输出读到结尾，FFmpeg 转回 NV12 后全部摘要匹配。

## 使用 systemd 按需解码

在下文的 root 私有目录中准备同版脚本、原厂运行环境、私有 FFmpeg 和模块。将已验证的合成样片命名为 input.mp4，执行 `bash systemd-decode.sh`。脚本创建临时单元 cannon-vdec-job.service，收到就绪通知后通过隔离设备的 FFmpeg 客户端解码。成功后输出 framehash.txt。服务退出后可用 `journalctl -u cannon-vdec-job.service` 查看日志。没有安装开机服务，启动器仍需管理员权限，不要用于外部视频。使用启动时钟，客户端超时 50 秒，服务超时 55 秒，最多 300 帧。真机验证过 1080p30 合成视频 30 帧。

systemd-decode.sh 使用 decoder-client.py，必须配套 v5 接口的两个模块。启动器将固定的 FFmpeg 和 Arch 运行库放入私有 tmpfs，仅挂入只读的 input.mp4，目录外层仍为 root 0700，测试输入文件自身需在隔离目录内可读。启动器向后端登记自身的内核 PID 对象，清空附加组并切换至 UID/GID 65534，设置 no_new_privs 后执行 FFmpeg。登记仅对本轮受限解码会话有效。真机验证相同 UID 的另一进程打开设备返回 EPERM。该机制没有给桌面应用授权，也不能隔离错误 DMA。其它诊断入口仍使用管理员权限。

## 连续接收独立客户端

在下述私有环境中运行 `bash codec-job.sh serve 2` 可依次处理两个客户端。省略数量时循环等待，遇到超时或失败即停止。每轮看到新的 `VDEC_READY` 后再启动一个客户端，使用下节命令。前端节点保持注册，每轮重新加载后端并重新协商尺寸。每次仍限制 300 帧及 55 秒，等待客户端的时间也计入期限。不支持并发解码。真机同一节点依次完成 240p、1080p 各 30 帧，摘要全部匹配。

## 独立 FFmpeg 客户端

在下文的 root 私有环境中，可用两个终端执行一次解码。前后端模块需同版。第一终端运行 `bash codec-job.sh serve-once`，看到 `VDEC_READY` 后，在相同目录的第二终端运行下列命令。仅使用已独立验证的合成 MP4。该入口不会预检文件，不能用于不可信视频。

```bash
node=$(grep -lx 'Cannon H264 Decoder' /sys/class/video4linux/video*/name)
dev=/dev/$(basename "$(dirname "$node")")
bash ffmpeg-m2m.sh "$dev" -nofind_stream_info -c:v h264_v4l2m2m \
  -num_output_buffers 6 -num_capture_buffers 6 -i input.mp4 \
  -map 0:v:0 -fps_mode passthrough -pix_fmt nv12 -c:v rawvideo \
  -threads:v 1 -f framehash -hash sha256 - > hash.txt
```

ffmpeg-m2m.sh 仅隔离设备探测范围并执行目录内的 FFmpeg。服务不接收文件、尺寸或实际帧数。一次只支持一个已配置的解码客户端，最多 300 帧，服务超时 55 秒，使用启动时钟。首次有效提交才启动原厂服务。客户端关闭已设置格式的句柄后，驱动等待队列工作结束并发布 client_closed 信号。监督进程据此关闭原厂服务，成功时打印 VDEC_CLOSED 和交付帧数。只查询能力不会结束会话。超时或客户端仍持有设备时应核对模块状态，禁止强制卸载。此入口未安装系统服务，未验证系统播放器。

实测 1080p High 合成视频 30 帧，含 18 个 B 帧，逐帧摘要与软件解码一致。客户端和服务退出后两路电源均已关闭。

## 复用两个 V4L2 节点

`cannon_venc.ko persistent=1` 同时注册 `Cannon H264 Encoder` 与 `Cannon H264 Decoder`。按名称寻找设备，编号由内核分配。保留节点期间无需在两个方向之间卸载前端。空闲时可查询格式和四档尺寸，电源域关闭，原厂服务和 `cannon_vcu_caps` 均退出。此模式只在前端模块加载期间有效，不会自动安装开机服务。

管理员脚本预检 MP4 并选择允许的时钟档，加载后端。解码任务使用 `negotiate=1 lazy_decode=1`。前后端须配套使用。初始高度 240 仅供查询，TRY_FMT 不提交尺寸。FFmpeg 首次在 OUTPUT 队列用 S_FMT 设置 H.264 时，内核按请求选择四档尺寸之一，在此之前申请缓冲区返回 EAGAIN。一个后端会话内尺寸固定，改变尺寸需重新准备任务。脚本在结束时核对实际高度与 MP4 一致。真机已验证从默认值选到 1080p，含 18 个 B 帧的 30 帧样片全部匹配。格式探测和队列初始化期间仅准备控制结构及码流暂存区。首次提交通过切片头检查的访问单元后，驱动重新检查高频档供电条件，启动解码器并申请画面缓冲区。监督进程等到 `activated=1` 才启动原厂服务。激活失败时记录负错误码，同一任务不再重试。原有诊断模式默认保留提前分配流程。前端在打开时取得后端模块引用，停流并等待工作队列完成后释放。编码硬件无法确认停机时则保留电源、两个模块和 DMA 缓冲区。空闲或方向不匹配时，设置格式和申请缓冲区返回 `EAGAIN`，需要先配置任务再重新打开。未启用桌面按需服务时，单独运行 FFmpeg 不会启动原厂服务。两个节点可同时查询，处理任务时仍然独占，分辨率在每次任务开始时确定。

### 在手机私有目录运行

先按下文构建和真机复测章节准备所有依赖，包括匹配的 V4L2 M2M 模块及私有 FFmpeg。另放入 `codec-job.sh` 、`check-idle.py` 、`avc-count.py` 和 `avc-info.py`。使用 root 所有、权限为 0700 的独立目录，需要 flock。只处理本项目生成的可信合成输入。每次任务会覆盖同名输出和日志。单次调用可直接执行下列编码或解码命令，跳过 start、idle 和 stop。缺少依赖时脚本从当前私有目录加载同内核的 `v4l2-mem2mem.ko` 和 `cannon_venc.ko`，任务结束只卸载本次加载的模块。发现后端仍在运行时停止清理并报错。已在真机验证单次编解码及无效 GOP 参数的清理路径。

以下示例手动保留节点，需先加载 v4l2-mem2mem 依赖。使用 30 帧 1280×720 的 BT.709 有限范围 NV12。

```sh
bash codec-job.sh start
GOP=10 bash codec-job.sh encode 720
cp encoded.mp4 input.mp4
SAVE_NV12=1 bash codec-job.sh decode
bash codec-job.sh idle
bash codec-job.sh stop
```

- `start` 和 `stop` 只管理前端，依赖模块由调用者管理。各任务在私有挂载命名空间按需加载后端，仅向 FFmpeg 暴露所选节点。原厂服务在编码命令表生成或解码成功后由本次任务的监督进程结束，保留超时兜底。失败时先核对内核日志、工作区和电源状态，禁止强制卸载。
- `encode HEIGHT` 读取 `input.nv12`，支持 240、720、1080、2160 四档。缺省 GOP 为 30，可使用下文的 BITRATE、QMIN、QMAX、KEYFRAME_AT。输出 `v4l2.h264` 和 `encoded.mp4`，时间基按 30 FPS，无音频。封装只复制压缩码流。
- `CAMERA_NV12=1 GOP=10 bash codec-job.sh encode 720` 读取相机格式的 `input.nv12`，管道入口同样支持此选项。两颗相机的 NV12 都是 BT.601 有限范围，720p 编码器使用 BT.709，所以仍需要转换色彩矩阵。普通 BT.709 NV12 输入不要设置此标志。不能与 YUYV 同时启用。此入口只处理已提供的帧，不打开相机。
- `YUYV=1 GOP=10 bash codec-job.sh encode 720` 读取 `input.yuyv`。这条路径对应前后摄的像素格式，FFmpeg 在 CPU 上将 BT.601 有限范围 YUYV 转为 BT.709 有限范围 NV12，随后交给 VENC 硬编码。测试不打开摄像头。
- `cat input.yuyv | YUYV=1 GOP=10 bash codec-job.sh pipe 720 30` 使用管道，生产者需准确供给指定帧数，支持 1 到 30 帧。去掉 YUYV 可送 NV12。此路径省去原始输入落盘，仍需在编码完成后封装。时间戳按固定帧率生成，未处理采集丢帧和音画同步。
- `decode` 自动读取非分片 MP4 的单一 avc1 视频轨，检查尺寸、固定采样间隔和帧数，随后用 avc-count.py 按首切片统计画面并交叉检查帧数。FFmpeg MP4 路径允许省略 AUD，存在时检查其与切片类型一致。去除 AUD 的 1080p High 样片已在真机通过 30 帧比对。直接使用 v4l2_decode.py 时仍需 AUD。显式指定 `decode HEIGHT FRAMES` 时，参数必须和容器一致。仅用于本项目合成样片，容器检查无法保证任意码流安全。脚本读取 `input.mp4`，支持 1 到 300 帧，使用本项目的受限 H.264 输入。脚本从同一个 MP4 提取裸流核对帧类型，不需要额外提供同名裸流。2160 档使用下文的固定供电检查和 546 MHz 预设。成功后查看 `framehash.txt`、`v4l2.sha` 和 `decoder.log`。指定 `SAVE_NV12=1` 另存 `decoded.nv12`，逐帧核对文件长度和摘要后才发布。与软件解码的独立比对仍需使用对应样片的参考值。

### 复用节点的实测结果

同一次加载前端后，先后完成下列任务。每次后端退出均确认两个电源域关闭，解码时钟恢复至 218.4 MHz。空闲检查同时保持两个节点打开，核对方向和尺寸，验证空闲状态拒绝设置格式及申请缓冲区。

| 合成输入 | 实测结果 |
| --- | --- |
| 320×240 NV12 | 编码 30 帧，与旧样片逐字节一致。解码旧 MP4 逐帧匹配 |
| 1920×1080 NV12 | 编码和 MP4 封装共 1.71 秒，回读和摘要共 1.96 秒，30 帧全部匹配 |
| 3840×2160 High MP4 | 300 帧全部匹配，含 100 个 P 和 193 个 B。含服务、提取、解码及摘要共 27.95 秒 |
| 1280×720 YUYV | 30 帧，GOP 10。管道及文件输出的 MP4 完全一致。硬解得到 41472000 字节 NV12，与电脑软件解码逐帧匹配，PSNR 为 48.48 dB |

管道使用合成数据按 30 FPS 送帧。一次 1 秒实验无法判定真实采集的持续帧率。原厂库仍会输出 linker 配置和芯片名警告，ARM32 等待使用兼容库。判断结果时应同时检查驱动名、内核错误、完成计数、时间戳及软件参考摘要。

## FFmpeg 真机结果

手机使用上游 FFmpeg 9.1 的精简构建，启用 V4L2 M2M 的 H.264 编解码器，关闭 H.264 软件解码器。FFmpeg 从 MP4 读入视频，驱动通过 V4L2 输出逐行 NV12。两段 High 画面各 10 秒，30 FPS，7 个 IDR、100 个 P 帧和 193 个 B 帧。电脑用 libx264 生成素材，软件解码生成参考摘要。

| 解码输入 | 时钟 | 逐帧 SHA-256 | PTS（1/30 秒） | FFmpeg 含摘要 | FFmpeg 空输出 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1920×1080 | 218.4 MHz | 300/300 | 0–299 | 7.77 秒 | 未测 |
| 3840×2160 | 546 MHz | 300/300 | 0–299 | 26.58 秒 | 9.15 秒 |

两段均为零解码错误，P 帧和 B 帧的参考地址及运动矢量检查全部通过。空输出仍包含 MP4 解封装、硬解、MT21 转 NV12 和 FFmpeg 取帧，省去逐帧打包与校验。4K 约 32.8 FPS。使用 Python 直接操作 V4L2 并计算 SHA-256，4K 同一段码流曾跑到 5.321 秒。客户端、摘要实现、调度及负载不同，这些观测值不能直接换算成带显示的持续帧率。

### HEVC 硬编码

HEVC Main、8 位 NV12 输入，支持 320×240、1280×720、1920×1080、3840×2160 四档。输出为每秒 30 帧的时间基，支持 IDR、P 帧和 1–30 帧的 GOP。默认 GOP 为 30。按编码字节数调节下一帧的量化参数，码率为近似目标。暂不支持 B 帧、Main 10 或手动指定 HEVC QP。

桌面应用可按本文开头的命令直接编码。以下为保留的管理员文件入口。原厂服务在独立环境中生成 HEVC 参数，内核核对配置与 DMA 缓冲区。关闭原厂进程后，FFmpeg 通过 `hevc_v4l2m2m` 送帧。任务完成后释放后端。

部署需要配套更新 `cannon_venc.ko`、`cannon_vcu_caps.ko`、`test-caps.sh` 和 `codec-job.sh`，并安装 `cannon-henc@.service`。依赖现有的私有原厂运行环境、已运行的 `cannon-v4l2.service` 和带 HEVC V4L2 M2M 编码支持的 FFmpeg。以 root 将 1–60 帧无行填充的 NV12 放入 `/opt/cannon-player/vdec/input.nv12`，按高度选择服务实例。以下命令使用 1280×720 输入。

```sh
systemctl start cannon-henc@720.service
```

输出为同一目录中的 `v4l2.hevc` 与 `encoded-hevc.mp4`，再次运行会覆盖同名文件。H.264 原有的 `encoded.mp4` 保留。此批处理入口使用文件输入，现有 `pipe` 子命令仍为 H.264。

真机简测使用合成动画，软件解码 MP4 后逐帧与原始 NV12 比较。720p 的顺序为 IDR、P、P、P、IDR。另用 3 帧复测 H.264 编码。样片较短，未测持续吞吐或长期码率。

| 尺寸 | 帧数 | 最低逐帧 PSNR |
| --- | ---: | ---: |
| 320×240 | 3 | 43.00 dB |
| 1280×720 | 5 | 44.84 dB |
| 1920×1080 | 3 | 45.19 dB |
| 3840×2160 | 3 | 44.76 dB |

### H.264 硬编码

以下各组是 FFmpeg 将 30 帧合成 NV12 动画交给 V4L2 的结果。每段恰好 1 秒，码率按裸码流总字节数计算。GOP 表示相邻 IDR 的帧间隔。PSNR 比较软件解码画面与原始 NV12，HD 输入和输出均使用 BT.709 矩阵。

| 尺寸 | GOP | 目标 Mbps | 实测 Mbps | H.264 字节数 | PSNR | FFmpeg 用时 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 320×240 | 30 | 1 | 1.008 | 125964 | 51.82 dB | 0.02 秒 |
| 1280×720 | 10 | 6 | 6.031 | 753828 | 49.05 dB | 0.23 秒 |
| 1920×1080 | 15 | 12 | 12.070 | 1508712 | 49.13 dB | 0.47 秒 |
| 3840×2160 | 30 | 50 | 49.887 | 6235890 | 47.95 dB | 0.99 秒 |

4K 驱动处理跨度为 941.941 ms，其中硬件等待合计 743.900 ms。短片没有覆盖长期温控、相机采集、声音同步和持续写盘。早期 4K 全 IDR 对照为 22411573 字节，保持旧量化设置只改成 IDR + P 时为 19332874 字节。最终减小约 72.2%，主要来自量化控制。画质与文件大小存在取舍。

- FFmpeg 编码的 1080p 和 4K 文件经电脑无损封装为 MP4，再由手机 FFmpeg 硬解。共 60 帧，时间戳连续，逐帧 NV12 摘要与电脑软件解码一致。此前四种尺寸的 IDR + P 直接 V4L2 回读也全部通过，共 120 帧。
- 在 320×240 上固定 QP 为 26，检查所有切片均为 26。相同 QP 下，全 IDR 为 166594 字节，GOP 30 为 63994 字节。另以 500 kbps、GOP 15 请求在第 7 帧插入关键帧，实测 IDR 位于 0、7、22，实际码率 506 kbps。
- 按原厂连续编码命令核对参考画面、运动信息区和帧号后，内核从已验证的地址表生成每帧配置。编码期间无需原厂服务常驻。每次重新启流、收到强制关键帧请求或达到 GOP 长度时，从 IDR 重新开始。
- 硬件执行每帧量化和编码。驱动在 30 Hz 下根据编码字节数与目标预算的差值调整下一帧 QP，累计偏差最多按四帧计算。这是近似平均码率，无法保证恒定码率或每帧大小上限。QP 上下限相等时固定量化。设置极端码率或遇到不同复杂度的画面时，可能偏离目标。
- 早期 HD 画质脚本未标记原始 NV12 的矩阵，混入了颜色转换误差。使用相同矩阵重新计算后，旧全 IDR 样片在 720p、1080p、4K 分别为 55.60、55.36、61.31 dB。样片本身未变。

### 码流范围

MP4 解码入口识别 24、25、30、50、60 FPS 及 24000/1001、30000/1001、60000/1001 固定帧率。avc-info.py 第三列为每帧的秒数。按该时间基校验 FFmpeg 输出，硬件编码仍为 30 FPS。帧率识别不保证实时吞吐。真机新增验证为 720p High、30000/1001 FPS，12 帧含 7 个 B 帧，保留 x264 编码器信息且无 AUD，逐帧摘要和时间戳通过。

帧间模式允许在 SPS 前忽略一个未插入防竞争字节的 user_data_unregistered SEI，负载长度 16 至 4096 字节，仅接受单消息并校验尾部。其他 SEI 继续拒绝。

`INTER=1` 使用 vdec_headers.h 解析 SPS、PPS 和各切片头，按 [H.264 语法](https://www.itu.int/rec/T-REC-H.264/en) 检查尺寸、裁剪、帧号、参考关系、量化及去块参数。支持逐行 8 位 4:2:0，参数集编号 0，尺寸固定，封闭 GOP。每个 IDR 需携带相同的 SPS 和 PPS。Baseline 使用 CAVLC，Main 和 High 可用 CABAC，High 支持 8×8 变换。

- 本机固定参数头的 Baseline 使用 POC 类型 0，每帧递增 2。只在精确匹配参数头并且 P 切片明确只启用一个参考时接受该模式。
- 其他 I/P 模式使用 POC 类型 2，允许一至三个短期参考。双参考使用默认滑动窗口，PPS 默认 L0 两项，首个 P 必须覆盖为一项。使用三个既有画面区轮换，提交前核对两个参考画面的亮度和色度地址。真机 720p25 High 合成运动画面共 12 帧，11 个 P 帧中 10 个通过第二参考检查（second_ref_ok），全部画面与软件解码匹配。三参考与显式加权组合已通过 720p25 High 渐暗片 12 帧比对，11 个 P 帧均使用亮度与色度加权，第三参考使用率为 0.1%。另用 1080p Main、High 各 60 帧通过逐帧比对。
- 含 B 帧时使用 POC 类型 0，常规模式保留两个或三个短期参考。P 帧 L0 最多三项，B 帧 L0 最多两项、L1 一项。两个参考画面之间最多有两个非参考 B 帧，只支持空间直接预测。V4L2 按编码顺序接收数据，暂存未来的 P 帧，按显示顺序交付画面及对应时间戳。
- 三参考 I/P 使用四个已有画面区轮换，PPS 默认 L0 三项，前两个 P 帧依次选择一个和两个参考。每次检查写入区与保留画面互不重叠。720p25 High 合成片共 12 帧，三个参考位置的硬件地址检查依次通过 11、10、9 次，逐帧匹配软件解码。该项 I/P 测试采用 POC 类型 2 和默认滑动窗口。
- Main/High 允许 P 帧显式加权和双向 B 帧隐式加权。驱动检查权重分母及亮度、色度权重和偏移的范围，原码流交给硬件解码。真机用 720p25 High 渐暗合成片验证，4 个 P 帧、7 个 B 帧和 1 个 IDR 全部匹配软件解码。码流启用隐式 B 加权，未单独验证所有时间距离和权重组合。
- 不接受 B 帧显式加权、P 帧超过三个活动参考、通用 B 金字塔、任意列表重排、额外 SEI、自定义缩放矩阵或会话内动态分辨率。码流头部检查无法验证全部宏块或保证陌生码流安全。

## 直接使用 V4L2 连续解码

V4L2 解码支持按需提交访问单元。模块参数 `m2m_decode=1 frames=0` 时无需预报帧数，内核始终使用一块压缩码流暂存区、四个 DMA 画面区和对应的运动矢量区。测试客户端按文件长度取帧，不含 B 帧时使用至多三对 MMAP 缓冲区，含 B 帧时至多四对。脚本中的 FRAMES 只指定本次 V4L2 客户端取多少帧，旧整批导出入口仍限 30 帧。累计完成数到达 INT_MAX 后停止接收，测试会话还受原厂服务运行时间限制。

以下两段 30 FPS 合成视频各长 10 秒，量化参数 29，关键帧间隔 45，每段包含 7 个 IDR 和 293 个 P 帧。原厂服务和设备节点在每段测试前启动，客户端从 STREAMON 计时至最后一个 NV12 摘要算完。解码以最快速度运行，无播放限速或显示。

| 画面 | 解码时钟 | 首帧 | 300 帧含校验 | 吞吐量 | 逐帧一致 | 参考地址正确 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1920×1080 | 218.4 MHz | 49.73 ms | 2.130 s | 140.83 FPS | 300/300 | 293/293 |
| 3840×2160 | 546 MHz | 192.14 ms | 4.767 s | 62.94 FPS | 300/300 | 293/293 |

这两轮覆盖帧号回绕、跨 IDR 重建参考和第 256 帧后的缓冲区标识复用。计时不包括加载模块、解析文件中的访问单元边界、准备队列及屏幕输出。持续 4K60 播放能力和长时间温控表现尚未验证。

## 单参考 P 帧的短片测试

电脑用 libx264 生成 30 帧 Constrained Baseline 合成画面。手机 V4L2 解码返回 NV12，检查时间戳、队列序号、画面类型和可见尺寸。四个分辨率的逐帧 SHA-256 均与电脑 FFmpeg 解码一致。该组样片的编码由电脑完成。

| 可见尺寸 | 帧组长度 | IDR + P | 参考地址核对 | 首帧 | 30 帧含校验 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 320×240 | 15 | 2 + 28 | 28/28 | 31.59 ms | 62 ms |
| 1280×720 | 10 | 3 + 27 | 27/27 | 52.69 ms | 378 ms |
| 1920×1080 | 30 | 1 + 29 | 29/29 | 80.01 ms | 396 ms |
| 3840×2160 | 15 | 2 + 28 | 28/28 | 147.02 ms | 620 ms |

上表记录早期每段 30 帧的测试。320×240 使用早期固定帧组实现，后续版本从码流识别 IDR 和 P 帧。1080p 覆盖了四位帧号从 15 回到 0，原厂上报的 1088 行编码画面按预设裁去末尾 8 行。720p 和 4K 还验证了跨 IDR 更新参考帧。4K 两轮从 STREAMON 到最后一帧计算完摘要分别为 721 ms 和 620 ms，使用 546 MHz 档位，其余尺寸沿用启动频率。测试不含模块加载、预分配、服务启动和显示。短片吞吐量无法证明持续播放性能。

每次帧间解码前核对 MC 列表首项的亮度和色度地址，P 帧须指向前一参考帧，B 帧须分别指向前后两个参考帧。每个输出区有独立的运动矢量写入区。参考帧状态在成功交付后更新，重新启流时必须从 IDR 开始。V4L2 输入为完整 Annex B 访问单元，随附测试客户端用 AUD 划分帧。

## 全 IDR 编解码测试

以下记录早期使用 v4l2-ctl 和 Python 客户端的测试，FFmpeg 测量范围见文首。

同一段 30 帧 4K 动画按序输出。编码文件 22411573 字节，按修正后的脚本重算 PSNR 61.31 dB。全 IDR 的实际码率约 179 Mbps，50 Mbps 是传给原厂库的配置目标。新驱动的对照结果见文首。

| 路径 | 30 帧用时 | 测量范围 |
| --- | ---: | --- |
| V4L2 编码 | 851.419 ms | 首次提交到末帧输出，含队列间隔，硬件等待合计 660.182 ms |
| 编码完整命令 | 1474 ms | v4l2-ctl 进程，含文件读写及队列建立和收尾 |
| 整批解码 218.4 MHz | 1537.887 ms | 首帧提交到末帧交付 |
| 整批解码 416 MHz | 1084.937 ms | 同上，启用异步复制 |
| 整批解码 546 MHz | 977.580 ms | 同上，启用异步复制 |
| V4L2 解码 546 MHz | 985.626 ms | 驱动首次处理到最后一帧 NV12 转换完成，含原厂解析及解码等待 |
| V4L2 解码客户端 | 995 ms | 从 STREAMON 到 30 帧 SHA-256 全部计算完成，含队列周转和格式转换 |

整批解码计时不含导出、去平铺和校验。V4L2 客户端计时不含模块加载、服务启动、缓冲区预分配和播放。最后一轮在模块加载阶段预留 DMA 缓冲区耗时 9.361 ms，STREAMON 后 186.04 ms 收到首帧，后续 29 个间隔平均 36.26 帧/秒。包含首帧和校验的一秒样片约 30.15 帧/秒。转换和解码可并行，各阶段耗时有重叠。

三档整批硬解与最终的 V4L2 解码均逐帧比对通过，覆盖 373248000 个可见 NV12 采样。1 秒样片无法证明持续实时播放或录制。320×240 回归样片 PSNR 44.69 dB，硬解 3456000 个采样与 FFmpeg 相同。

## 构建

在已应用 Cannon 相机和电源补丁的内核上应用 mt6853-video.patch，合并 video.config 并纳入 mt6853-video.dtsi。内核与外置模块需来自同一构建树。启用 COMPAT 后需同步部署启动镜像及根文件系统模块，并更新校验文件。video.config 为下次构建启用 COMPAT_32BIT_TIME。无论是否支持旧 futex，在线硬解都需要下述兼容库来配置运动矢量和输出布局。

原厂库、设备信息和测试镜像均不随仓库提供。runtime.py 从已解包的 stock 目录收集 32 位依赖。以 video 为工作目录，另备本机原厂运行时设备树。请勿使用其他手机的数据。

```sh
make -C "$KDIR" M="$PWD" ARCH=arm64 LLVM=1 modules
python3 runtime.py
python3 video_devinfo.py "$STOCK_FDT" probe
clang --target=armv7a-linux-androideabi30 -fPIC -Os -shared -nostdlib -fuse-ld=lld \
  -Wl,-soname,libcannon_event.so -o probe/vendor/lib/libcannon_event.so vpud_event.c
ffmpeg -v error -f lavfi -i 'testsrc2=s=3840x2160:r=30' -frames:v 30 \
  -vf 'scale=in_color_matrix=bt601:out_color_matrix=bt709,format=nv12' -f rawvideo input.nv12
```

video_devinfo.py 校验库版本、SoC 和字段布局，只在私有目录生成视频库所需的最小字段，拒绝覆盖已有文件。不向内核写入设备树或 eFuse。原厂库缺少该字段时，实测 H.264 编解码均报告 1920×1088。补齐后编码报告 3840×2176，解码报告 4096×2176。可通过 SIZES=1 查询尺寸。这些是对齐后能力边界。能力查询模式仅采集本轮格式记录，按编解码方向核对回报数量。日志缺行时会报错，不能用截断的日志判定格式缺失。

## 真机复测

只在可信的专用 Cannon 上，以管理员权限从临时目录运行。显示、相机与视频共享 IOMMU 地址空间，私有目录不能防止错误 DMA。不要持久加载后端诊断模块 cannon_vcu_caps、开放给普通应用或全局设置 LD_PRELOAD。仅使用本项目生成的可信合成码流。

将 probe、test-caps.sh、logdw.py、v4l2_decode.py、decode_motion.py、cannon_vcu_caps.ko、cannon_venc.ko、input.nv12 放到手机私有目录。需要 Python 3、v4l2-ctl、unshare、内核日志访问权限、PID 命名空间及同一内核的 v4l2-mem2mem、videobuf2-vmalloc 依赖。整批测试保留输入和输出副本，需预留磁盘与内存。

### FFmpeg 客户端

使用 [FFmpeg 发布页](https://ffmpeg.org/download.html) 的 9.1 源码包和对应签名。验证通过后解压，在空构建目录运行 `bash /path/to/video/build-ffmpeg.sh /path/to/ffmpeg-9.1`。可在 AArch64 Linux 上原生构建。交叉编译时将 CANNON_CC 设为带目标 sysroot 的 AArch64 Linux 编译器包装脚本绝对路径，另需 LLVM 工具和主机 clang。手机临时目录中放入生成的 ffmpeg、ffmpeg-m2m.sh 及上文依赖。这个 FFmpeg 只用于测试，保留系统 FFmpeg。

在电脑空目录中生成 4K High 测试流和参考值。

```sh
python3 make_ip.py 2160 v4l2.h264 --profile high --bframes 2 --keyint 45 \
  --frames 300 --qp 29 --mp4 input.mp4 > reference.sha
```

将 input.mp4、v4l2.h264、reference.sha 放在手机私有测试目录。FFmpeg 从 MP4 读取时间戳，裸流用于独立统计帧类型。先加载匹配的内核依赖，随后在手机执行。

```sh
VPUD_PRELOAD=/vendor/lib/libcannon_event.so VPUD_SECONDS=55 HEIGHT=2160 INIT_H264=1 TRACE_FRAME=1 \
  LIVE=1 DECODE=1 FRAMES=300 INTER=1 V4L2_DEC=1 FFMPEG_DEC=1 STOCK_CLOCK=1 UHD_CLOCK=1 \
  unshare -m --propagation private bash test-caps.sh && cmp reference.sha v4l2.sha
```

脚本在单独的挂载命名空间里仅向 FFmpeg 暴露本次编解码节点，避免探测相机。使用 -nofind_stream_info 避免重复解码探测帧。检查 framehash.txt 和 ffmpeg.log，服务时限需覆盖整段校验时间。1080p 使用 HEIGHT=1080 并去掉两个 CLOCK 变量。仅测吞吐量时增加 FFMPEG_BENCH=1，跳过 cmp 和逐帧校验，以本次日志中的 300 帧和零错误为准。每次测试会覆盖同名日志和输出。

编码时按下文全 IDR 命令增加 FFMPEG_ENC=1，查看 controls.log 和 ffmpeg.log。可用下文封装命令将已验证的 v4l2.h264 写成 input.mp4，再按上面的解码命令去掉 INTER、把 FRAMES 改成 30。此时用 `python3 decode_motion.py v4l2.h264 --hashes v4l2.sha` 在电脑上核对手机编码结果的解码画面。不可复用 High 参考摘要。

### IDR + P 硬编码及 MP4 回读

以 4K 为例。准备上文生成的 30 帧 input.nv12，在手机专用目录执行。

```sh
VPUD_PRELOAD=/vendor/lib/libcannon_event.so HEIGHT=2160 INIT_H264=1 CONFIGURE=1 TRACE_FRAME=1 \
  V4L2_ENC=1 FFMPEG_ENC=1 GOP=30 BITRATE=50000000 \
  unshare -m --propagation private bash test-caps.sh
```

- GOP 可取 1–30，默认为 1，逐帧独立编码。BITRATE 单位为 bit/s，可取 64000–100000000，默认随分辨率选用上表目标。QMIN、QMAX 可取 0–51，默认 2 和 51。固定量化示例为 `QMIN=26 QMAX=26`。
- FFmpeg 模式可增加 `KEYFRAME_AT=7` 指定一个额外 IDR，帧号从 0 开始。直接使用 v4l2-ctl 时省略 FFMPEG_ENC 和 KEYFRAME_AT。标准控制项包括 GOP_SIZE、FORCE_KEY_FRAME、BITRATE、H264_MIN_QP 和 H264_MAX_QP。驱动在输入缓冲区排队时保存这组参数。
- 对外输出 Annex B，每帧有 AUD，IDR 带 SPS、PPS。只支持无 B 帧的 Baseline 编码。FFmpeg 的控制请求和输出统计见 ffmpeg.log，运行前控制值见 controls.log。

将 v4l2.h264 取回电脑，与相同 input.nv12 在空目录中运行下列命令。保留同一版 check_motion.py。

```sh
python3 check_motion.py input.nv12 v4l2.h264 --write-hashes reference.sha
ffmpeg -v error -r 30 -i v4l2.h264 -c copy \
  -bsf:v 'setts=pts=N:dts=N:duration=1:time_base=1/30' -video_track_timescale 90000 -movflags +faststart input.mp4
```

将 input.mp4 和 reference.sha 放回手机，保留同一段 v4l2.h264。使用上面的 FFmpeg 解码命令，保留 INTER=1，把 FRAMES 改成 30。解码成功后检查 `cmp reference.sha v4l2.sha`。分辨率变化需重新加载匹配的预设。回读只支持单帧未超过下文缓冲区限制的样片。

### 单参考 P 帧

电脑端在空目录中生成指定分辨率的样片及 FFmpeg 参考摘要。以下示例复现 4K 连续解码。复测 1080p 时将两条命令中的高度改成 1080。运行时须能找到 make_ip.py。

```sh
python3 make_ip.py 2160 v4l2.h264 --keyint 45 --frames 300 --qp 29 > reference.sha
```

将 v4l2.h264 和 reference.sha 放在手机测试目录。此项不需要 input.nv12。加载依赖后直接运行以下命令。低于 4K 时修改 HEIGHT 并移除 STOCK_CLOCK 和 UHD_CLOCK 两项。高频选项仅适用于下文所述固定供电内核。

```sh
VPUD_PRELOAD=/vendor/lib/libcannon_event.so VPUD_SECONDS=17 HEIGHT=2160 INIT_H264=1 TRACE_FRAME=1 \
  LIVE=1 DECODE=1 FRAMES=300 INTER=1 V4L2_DEC=1 STOCK_CLOCK=1 UHD_CLOCK=1 \
  unshare -m --propagation private bash test-caps.sh && cmp reference.sha v4l2.sha
```

检查 completed、delivered、mv_ok 均为 300，reference_ok 为 293，模块的 frames 参数为 0。测试完成后脚本等待限时服务退出，再卸载模块。服务退出码 124 或 137 可能来自 timeout，需结合客户端返回值、逐帧比对、计数器和内核日志判断结果。最后确认时钟及电源恢复。复测短片时将 --frames 和 FRAMES 均改为 30，--qp 改为 24，并使用短片表中的帧组长度。

### 全 IDR 硬编码

手机端加载依赖后执行。测试脚本会准备工作区、创建临时节点、通过 v4l2-ctl 提交输入并卸载两个 Cannon 模块。

```sh
VPUD_PRELOAD=/vendor/lib/libcannon_event.so HEIGHT=2160 INIT_H264=1 CONFIGURE=1 TRACE_FRAME=1 V4L2_ENC=1 \
  unshare -m --propagation private bash test-caps.sh
```

将 v4l2.h264 取回电脑检查。仅使用整批诊断入口时需要执行下方的 --pack。裸码流没有帧率标记，MP4 示例把 30 帧封装成一秒，不重新编码。

```sh
python3 check_motion.py input.nv12 v4l2.h264
python3 decode_motion.py v4l2.h264 --pack stream.bin
ffmpeg -v error -r 30 -i v4l2.h264 -c copy \
  -bsf:v 'setts=pts=N:dts=N:duration=1:time_base=1/30' -video_track_timescale 90000 -movflags +faststart sample.mp4
```

以下两种硬解测试仅适用于固定 VCORE 的 Cannon 测试内核。默认省略 STOCK_CLOCK 和 UHD_CLOCK 会沿用启动频率。仅设置 STOCK_CLOCK=1 选用 416 MHz，同时设置两项选用 546 MHz。选频需要匹配的 MT6359P、电压回读和时钟树，不改供电或 PLL。

### V4L2 全 IDR 逐帧解码

在手机私有目录保留已检查的 v4l2.h264，加载与编码相同的依赖。脚本启动限时运行的 vpud，加载解码节点并使用 64 位 Python 客户端。客户端按 AUD 切分码流，一次提交一个访问单元，检查输出长度、两条队列的序号和时间戳传递，在复用缓冲区前计算每帧摘要。

```sh
VPUD_PRELOAD=/vendor/lib/libcannon_event.so VPUD_SECONDS=8 HEIGHT=2160 INIT_H264=1 TRACE_FRAME=1 \
  LIVE=1 DECODE=1 FRAMES=30 STOCK_CLOCK=1 UHD_CLOCK=1 V4L2_DEC=1 \
  unshare -m --propagation private bash test-caps.sh
```

取回 v4l2.sha，在电脑运行 `python3 decode_motion.py v4l2.h264 --hashes v4l2.sha` 与 FFmpeg 对照。还应确认 completed、delivered、mv_ok 均为 30，内核没有新增硬件故障，模块已卸载，电源域和时钟均恢复。

### 全 IDR 整批解码诊断

把 stream.bin 放回手机同一目录。

```sh
VPUD_PRELOAD=/vendor/lib/libcannon_event.so VPUD_SECONDS=4 HEIGHT=2160 INIT_H264=1 TRACE_FRAME=1 \
  LIVE=1 DECODE=1 FRAMES=30 STOCK_CLOCK=1 UHD_CLOCK=1 \
  unshare -m --propagation private bash test-caps.sh
python3 -I decode_motion.py v4l2.h264 --hash-tiled decoded.raw > frames.sha
```

电脑端运行 `python3 decode_motion.py v4l2.h264 --hashes frames.sha` 检查取回的逐帧摘要。也可以取回完整 decoded.raw，改用 `--compare decoded.raw` 逐字节比较。确认两路电源关闭并恢复原时钟。只卸载测试前未加载且无其他使用者的依赖。若出现 IOMMU 故障或硬件忙，停止测试，不强制卸载或复用缓冲区。

## 实现与限制

- 原厂 32 位 vpud 运行在私有目录及独立 PID 命名空间。兼容库处理旧 futex 缺失时的等待，脚本在测试后限时终止常驻服务。返回码本身不能判定成功。
- 早期 H.264 诊断模式下，`Cannon H264 Encoder` 仅供管理员单会话使用。OUTPUT 为 NV12，CAPTURE 为 H264，单平面 MMAP。每帧复位编码核心，P 帧通过两组专用缓冲区保留参考。内核核对命令模板、缓冲区归属及长度，保留原厂初始化的 36 KiB 工作区。2160p 参数头使用 Level 5.1 以容纳 30 Hz 时的宏块率。
- `cannon_venc.ko decoder=1` 注册 `Cannon H264 Decoder`。仅限管理员单会话，单平面 MMAP，OUTPUT 为 H264，CAPTURE 为连续 NV12。默认接收指定尺寸、固定 SPS/PPS、单个 IDR 的可信样片，开头可带本机编码器的 AUD。INTER=1 切换到上文的受限帧间测试流。头部检查不能保证任意码流安全。关闭并重新打开节点不会重置累计计数，重新启流需要 IDR。
- 解码节点将输入复制到单个私有缓冲区，在内核中去除 MT21 分块和底部填充。最多只有一帧正在转换，下一帧可在另一块 DMA 缓冲区同时解码。停流和关闭前等待转换完成。无需为整段视频保留解码副本。
- 解码仅向原厂服务映射四页寄存器。兼容库请求普通 MT21 输出，内核单独配置运动矢量缓冲区并检查回读。4K 图像按 3840×2176 存放，亮度块 16×32，色度块 16×16。含 B 帧时，前两个区保存参考画面，其余两个区存放 B 帧。复用前等待复制完成。UFO 压缩布局不在支持范围内。
- 编解码均轮询硬件完成位。gce 目录的通道测试独立于这条路径。高频选项受原厂频率档与电压模式约束，遇到不匹配会拒绝启动。尚未接入系统级动态调压与带宽管理。
- 默认 HEIGHT=240。旧的 ENCODE=1 诊断入口仅适用于 320×240，单帧使用 verify.py。V4L2 编码测试支持 1 至 60 帧，整批导出解码上限 30 帧。码流缓冲区为 64 KiB 或 1 MiB（高清预设），尾部预留 256 字节。三字节 IDR 起始码可补齐为四字节，补齐后仍须满足长度上限。

## VP8 硬解

`cannon-vp8.service` 注册独立的 V4L2 M2M 节点 `Cannon VP8 Decoder`，设备号由系统分配。FFmpeg 使用 `-c:v vp8_v4l2m2m`。桌面账号 qq 的 mpv 在现有 `hwdec-codecs` 列表中追加 `vp8` 即可，其他选项见 `cannon-mpv.conf`。不支持的码流交给播放器尝试软解回退。

支持 VP8 版本 0–3、8 位 4:2:0。支持四个分段各自的量化与环路滤波参数，按帧头标志分别更新参数和宏块分区图。宽 320–1920，高 240–1080，宽高均为偶数。硬件按 16 像素补齐行宽，输出仅保留可见画面。每个 OUTPUT 缓冲区提交一帧，最多 1047552 字节，首分区连同未压缩帧头须小于 512 KiB。驱动解析最多 8 个系数分区，维护 LAST、GOLDEN、ALTREF 三个参考帧。隐藏帧只更新解码状态。宽度为 16 的倍数且高度为 8 的倍数时优先用 MDP 将 MM21 转成 NV12。其他尺寸由 CPU 完成格式转换和裁剪，压缩数据仍由 VDEC 解码。

后端与其他解码器共用独占锁，按需分配 19 MiB 的码流、参考帧及辅助缓冲区。寄存器由内核操作。沿用现有共享 M4U 组和硬件空闲检查。部署需要已有的 `cannon-v4l2.service` 和匹配的内核。用下列命令构建，将两个模块、`hevc-broker.py` 和 `cannon-vp8.service` 送到手机后以 root 安装。升级时先退出播放器并停止 VP8 服务。

```sh
# 构建端
make -C "$KDIR" M="$PWD" cannon_vcu_caps.ko cannon_vp8.ko

# 手机端
install -d -o root -g root -m700 /opt/cannon-player/vp8
install -o root -g root -m600 cannon_vcu_caps.ko cannon_vp8.ko hevc-broker.py /opt/cannon-player/vp8/
install -m644 cannon-vp8.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable --now cannon-vp8.service
```

真机简测使用 320×240 和 1920×1080 合成片，各 4 帧。FFmpeg 硬解输出的 NV12 逐帧校验值均与软解一致。1080p 的 4 帧均使用 MDP，mpv 以空视频输出确认选择了 `v4l2m2m-copy`。未测长片、持续帧率及全部编码选项。

分段简测用 libvpx 的 ROI 功能生成 640×384 样片，版本 0–3 各 5 帧。第 1、4 帧更新分区图，其他帧复用。20 帧均使用 MDP。另测 854×480、四个系数分区的 4 帧，使用 CPU 转换。全部 24 帧经 `vp8_v4l2m2m` 输出的 NV12 均与 `ffmpeg -c:v libvpx` 逐帧一致。版本 0 和 1 的分段样片在 FFmpeg 9.1 内置 `vp8` 与 libvpx 两种软解之间存在像素差异，复测时请明确指定参考解码器。

## VP9 硬解

`cannon-vp9.service` 注册独立的 V4L2 M2M 节点。FFmpeg 可用 `-c:v vp9_v4l2m2m`，mpv 可用 `hwdec=v4l2m2m-copy`、`hwdec-codecs=h264,hevc,vp9,vp8` 和 `hwdec-software-fallback=1`。设备号由系统分配。服务沿用 HEVC 的按需加载脚本和桌面账号限制。设置格式时获取与 AVC、HEVC 共用的硬件锁，关闭后检查空闲并释放后端。使用内核私有缓冲区和寄存器，不依赖原厂用户态服务。共享 IOMMU 域的限制仍然存在。

支持 VP9 Profile 0、8 位 4:2:0 的一部分码流，输出 NV12。宽 320–3840，步长 64，高 240–2160，步长 8。每个 OUTPUT 缓冲区最多 1047552 字节，每帧最多 8 个 tile。MDP 将 MM21 转成 NV12，不可用时由 CPU 转换。超过 1080p 时沿用 HEVC 的电压检查与原厂时钟策略。解码后端活动时，码流、运动矢量和 9 个图像槽共预留约 116 MiB，另需 V4L2 队列空间。

- 支持单帧和带索引的 Superframe，每包最多 8 个子帧。先核对长度和参考关系，再按顺序硬解。每包最多显示一帧，显示帧必须在末尾。单独送入的隐藏帧仅更新参考状态，不消耗 CAPTURE 缓冲区。
- 支持隐藏关键帧、隐藏帧间预测帧、`show_existing_frame`、单参考和复合预测，以及帧并行模式的概率更新。显示已有帧时直接读取目标参考槽。复合预测统计计入固定复合及按块选择两种模式。
- 暂不支持隐藏的非关键 intra-only 帧、同包多张显示帧、缩放参考、分段、反向概率更新、无损、容错模式及高位深。建议保留 mpv 的软解回退。显式指定 FFmpeg 硬解时，应用需要自行处理错误。未验证长片持续帧率、动态分辨率切换和 Android MediaCodec。

前后端需要配套更新。升级前先关闭 VP9 播放器并停止 `cannon-vp9.service`，同时替换两个模块后重新启动。

在配置好交叉编译环境的 video 目录构建。仓库已包含概率表，只有更新内核默认概率时才需要运行生成脚本。

```sh
make -C "$KDIR" M="$PWD" cannon_vcu_caps.ko cannon_vp9.ko
# 可选，核对 Linux 的默认概率表
python3 pack-vp9.py "$KDIR/drivers/media/v4l2-core/v4l2-vp9.c" | cmp - vp9_probs.h
```

手机端需先安装现有 cannon-v4l2 服务。将这两个模块、`hevc-broker.py` 和 `cannon-vp9.service` 放到手机上的临时目录，在该目录以 root 安装。更新已有服务前先关闭使用该节点的应用并停止该服务。

```sh
install -d -o root -g root -m700 /opt/cannon-player/vp9
install -o root -g root -m600 cannon_vcu_caps.ko cannon_vp9.ko hevc-broker.py /opt/cannon-player/vp9/
install -m644 cannon-vp9.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable --now cannon-vp9.service
```

真机通过 FFmpeg 的 `vp9_v4l2m2m` 解码合成短片，640×384 的 32 帧与 3840×2160 的 16 帧逐帧匹配软解 NV12 校验值。4K 片含 2 个 Superframe 和 2 帧隐藏参考帧，13 帧使用复合或按块选择模式。单独提交隐藏帧和重显已有帧的 3 张输出同样匹配软解。此前桌面 mpv 对 720p 样片使用硬解，对 480×270 样片回退软解。

复测可用下面两条命令比较输出，留意硬解日志中的 `cannon-vp9`。

```sh
ffmpeg -c:v vp9_v4l2m2m -i sample.ivf -pix_fmt nv12 -f framemd5 -
ffmpeg -c:v vp9 -i sample.ivf -pix_fmt nv12 -f framemd5 -
```

## HEVC 动态尺寸和帧间解码

已在 Cannon 真机通过 FFmpeg 的 `hevc_v4l2m2m` 解码带时间戳的 720p MPEG-TS 合成短片。12 帧 NV12 与软件解码完整输出一致。另在同一 V4L2 文件描述符上验证 320×240 → 1280×720 → 320×240，两个方向都收到了 `V4L2_EVENT_SOURCE_CHANGE` 并保留了新尺寸的首帧。应用应在收到事件和空 LAST 后停止 CAPTURE、释放旧缓冲区、读取新格式并重新分配和启动 CAPTURE。OUTPUT 保持开启。

独立测试节点只允许管理员打开，按需服务另允许指定桌面账号。只接受与测试参数集匹配的 8 位 Main 单层单切片 Annex B，每个 OUTPUT 缓冲区一帧，可带一个七字节 AUD。帧间路径支持低延迟 IDR/P，或两个锚帧之间固定一或两张非参考 B 帧。B 帧使用双向预测，先解码未来 P 帧，输出 B 帧后再交付暂存的 P 帧。活动 L0、L1 各限一张，帧间路径不支持 WPP、加权预测、连续三张及以上 B 帧、B 金字塔或 POC 回绕。宽 320 至 3840，步长 64，高 240 至 2160，步长 8。单帧上限 1047936 字节。分辨率只能在带参数集的 IDR 处切换。其他 SPS/PPS、裁剪、Main10、通用多参考和长片尚不支持。每帧仍重新启用解码电源域，短片结果不能保证实时性能。

在已配置交叉编译环境的 video 目录构建。为与已安装的 H.264 前端区分，单独构建同源的 HEVC 前端。

```sh
make -C "$KDIR" M="$PWD" cannon_vcu_caps.ko
front=$(mktemp -d)
cp ./*.h "$front/"
cp cannon_venc.c "$front/cannon_hevc.c"
echo 'obj-m += cannon_hevc.o' > "$front/Makefile"
make -C "$KDIR" M="$front" cannon_hevc.ko
```

手机端先取得现有解码服务的互斥锁，确认没有活动 VCU 会话。在独立目录加载 `cannon_vcu_caps.ko hevc_stream=1`，再加载 `cannon_hevc.ko decoder=1 hevc=1`。用 `ffmpeg -c:v hevc_v4l2m2m -i test.ts -pix_fmt nv12 -f rawvideo - | sha256sum` 对照软解结果。确认日志中的驱动为 `cannon-hevc`。裸流没有时间戳时使用 `-fps_mode passthrough`。结束后先卸载前端，检查后端的 `dec_idle=1` 再卸载后端。故障后停止提交，勿强制卸载。

### HEVC 1080p 和 B 帧

用 `python3 hevc_video.py --bframes-ts > test.ts` 生成带时间戳的 1920×1080 Main 8-bit 测试片，含 1 张 IDR、3 张 P 和 3 张 B。用上面的 FFmpeg 命令解码，去掉 `-c:v hevc_v4l2m2m` 可取得软解对照。真机实测 7 帧输出顺序及 NV12 校验值与软件解码一致。原有不带参数的生成命令仍输出编译用测试头文件。

HEVC 帧模式采用独立的 81.75 MiB DMA 区，包含四组参考图、一个非参考 B 帧槽、运动矢量、取码区和保护区。1080p 参考图按 1920×1088 分配。CPU 回退时，宽度不小于 960 的图像按 MM21 行边界分为四块并行转换，只交付可见区域。该优化只作用于运行时 HEVC 节点。持续帧率及长时间温控尚未验证。

### 4K、双 B 帧和桌面接入

`python3 hevc_video.py --uhd-ts > four.ts` 生成 3840×2160 Main 8-bit 测试片，含 1 张 IDR、2 张 P 和 4 张 B。参考图按 3840×2176 分配。按显示顺序交付两张 B 帧后再交付未来锚帧。NV12 转换可以与下一帧提交重叠，复用同一槽和切换分辨率前等待转换完成。真机短片的 7 帧校验值及顺序与软解一致。新版驱动的无显示吞吐见下文。

桌面接入依赖已有的 `cannon-v4l2.service` 和 `/opt/cannon-player/vdec` 目录锁。将上述两个模块及 `hevc-broker.py` 放入 root 所有、权限 0700 的 `/opt/cannon-player/hevc`。将 `cannon-hevc.service` 放入系统单元目录，重载 systemd 后启用该服务。将 `cannon-mpv.conf` 的三项合并到桌面账号的 mpv 配置。仅用与运行内核匹配的模块。不要与独立测试节点同时加载。

服务常驻前端。桌面账号 qq 请求 HEVC 格式时，代理与 H.264 共用互斥锁，按需装载后端，关闭后确认空闲再卸载。硬件忙或不支持时交由 mpv 软件解码。真机已用无窗口 mpv 验证支持的双 B 帧片源和不支持的三 B 帧片源。该授权覆盖账号下所有进程，视频与显示共用 DMA 域，异常码流仍可能造成内存损坏或卡机。仅对可信内容启用。停用时先关闭播放器，执行 `systemctl disable --now cannon-hevc.service` 并将 mpv 的 `hwdec-codecs` 恢复为 `h264`。

### H.264 和 HEVC 的 MDP 硬件转换

两个 V4L2 解码节点共用 `vdec_mdp.h`。RDMA0 每条读取至多 512 列，按各自解码器提供的输入行距及色度偏移读取 MM21 分块图像，并裁掉底部填充。WROT0 直接写入 V4L2 CAPTURE 页，输出原尺寸的 8 位 NV12。H.264 采用原厂服务确认的 32 行对齐布局，HEVC 的色度起点按 64 行对齐。宽度未对齐到 16 像素或高度未对齐到 8 行的画面保留 CPU 转换。

V4L2 在压缩数据和元数据消费完毕后立即归还 OUTPUT 缓冲区，CAPTURE 仍等待转换完成并按显示顺序交付。这使只用一个输入缓冲区的客户端也能在转换期间提交下一帧。HEVC 双 B 帧中的第一张复用已退出参考列表的槽位，第二张使用独立槽位。复用槽位前等待上次转换完成，分辨率变化时等待全部转换完成。

- 在视频服务空闲时同步更新两个前端及后端。`/opt/cannon-player/vdec/` 使用 `cannon_venc.ko`，`/opt/cannon-player/hevc/` 使用 `cannon_hevc.ko`，两处使用同一份 `cannon_vcu_caps.ko`。需重新加载常驻前端，代理和播放器配置不变。无需独立 MDP 服务。
- 默认启用 MDP，单独加载后端时可用 `mdp=0` 强制 CPU 转换。超过 1920×1080 像素的 HEVC 流在电压满足要求时使用原厂 416 MHz 解码时钟，`hevc_fast=0` 可保留启动频率。H.264 继续沿用已有时钟策略。只在解码器断电时切换时钟源，不修改电压或 PLL。
- 要求 MDPSYS 空闲、LARB2 读写端口启用地址翻译，并与解码器共享同一 M4U 地址域。每次只为当前输出缓冲区和保护页建立映射，逐段确认 IOVA 连续。保护页无法提供独立 DMA 域的隔离。
- 转换条件不满足时回退 CPU。若转换超时，先复位并检查空闲。无法确认停机时保留模块、映射和电源，停止后续提交，此时应重启，勿强制卸载。
- 后端加载时可读取 `/sys/module/cannon_vcu_caps/parameters/` 下的 `mdp_frames`、`mdp_fallbacks`、`mdp_us` 和 `mdp_map_us`。卸载后查看 `dmesg | grep -E 'cannon-mdp|span_us='`。解码日志中 `span_us` 从首个任务开始计到最后一帧转换完成，`first_us` 为其中首帧用时。转换和下一帧解码可重叠，两项耗时不能直接相加。

#### 4K 短片实测

两段 3840×2160 的 7 帧合成片均含双 B 帧，硬解输出的整段 NV12 摘要分别与软解一致。另用 FFmpeg 的 `h264_v4l2m2m` 和 `hevc_v4l2m2m` 解码各 31 帧至 `-f null -`。下表按 31 帧除以驱动处理跨度计算，包含首帧，不含显示、音频同步和模块加载。

| 格式 | 驱动处理跨度 | 其中首帧 | 折算吞吐 | MDP 成功 | CPU 回退 |
|---|---:|---:|---:|---:|---:|
| H.264 | 772.0 ms | 176.3 ms | 40.2 帧/秒 | 31 | 0 |
| HEVC | 667.3 ms | 34.1 ms | 46.5 帧/秒 | 31 | 0 |

短片结果不能证明长时间带显示播放能稳定达到 4K30。

### HEVC 离线样本和真机诊断

真机已完成 320×240、8 位 Main 合成彩条的硬件解码。同一 IDR 重复解码 30 次，去除 MM21 填充并转换为 NV12 后，逐次核对可见区域的 CRC32，Y 为 822e16a9，UV 为 32621f60，与 FFmpeg 软件解码一致。每帧之间通过运行时电源管理重新初始化解码器。扩展测试中的 13 个独立 IDR 均通过软硬解对照。测试需独占解码器，在独立测试目录运行，勿替换常驻服务的库。

- `hevc_fetch=1` 单独加载诊断模块，硬件从内核专用缓冲区取码。读取模块参数 `fetch_result`，0 表示 IDR 的 526 字节全部匹配。确认 `dec_idle=1` 后再卸载。该模式不运行 vpud。
- `hevc_fetch=1 hevc_frame=1 hevc_repeat=30` 按帧解析码流长度、量化参数和波前并行编码（WPP）配置，使用内核专用的 81.75 MiB 缓冲区。重复次数可选 1 至 30。成功时 `fetch_result=0` 且 `completed` 等于请求次数。卸载前同样确认 `dec_idle=1`。若忙则保留模块，停止测试。
- `HEVC_PROBE=1` 使用原厂服务和影子寄存器。测试库模拟固定样本的移位读取，不能用于真实解码。脚本核对 MM21 布局、两组参考帧和运动矢量基址。基址检查不覆盖整个 DMA 写入范围。

在 video 源码目录构建 ARM32 测试库，将产物放入测试目录的 probe/vendor/lib/ 后，在测试目录运行第二条命令。

```sh
clang --target=armv7a-linux-androideabi30 -fPIC -Os -shared -nostdlib -fuse-ld=lld -Wl,-soname,libhevc_fixture.so -o libhevc_fixture.so hevc_fixture.c
VPUD_PRELOAD=/vendor/lib/libhevc_fixture.so HEVC_PROBE=1 INIT_H264=1 TRACE_FRAME=1 DECODE=1 bash test-caps.sh
```

### 可选的 HEVC 多样本测试

默认构建只含原彩条。运行下列命令可临时增加 6 组不同内容和压缩等级的合成画面，每组分别使用 WPP 开、关两种编码。生成器用 FFmpeg 软件解码得到每帧的 NV12 参考校验值。仅支持与内置样本参数集匹配的 320×240 单切片 Main IDR。不同版本的 libx265 可能生成不兼容的参数集，此时驱动拒绝提交。

在 video 目录使用已配置的内核构建树和原交叉编译环境执行。临时头文件只传给诊断模块。

```sh
set -e
tmpdir=$(mktemp -d)
python3 hevc_set.py > "$tmpdir/hevc_set.h"
make -C "$KDIR" M="$PWD" "CFLAGS_cannon_vcu_caps.o=-include $tmpdir/hevc_set.h" cannon_vcu_caps.ko
```

使用上面的单帧测试参数，将 `hevc_repeat` 设为 13。检查 `completed=13`、`fetch_result=0` 和 `dec_idle=1`。未编入扩展样本时相同参数会重复原彩条，可先用 `nm cannon_vcu_caps.ko` 确认存在 `hevc_clip_0` 至 `hevc_clip_11`。


使用 `hevc_video.py` 代替 `hevc_set.py` 生成连续视频测试头文件，设置 `hevc_repeat=17`。测试集含原彩条和 320×240、1280×720、640×384 三段合成视频。真机 17 帧全部通过软解逐平面校验。参考帧只在同一序列内复用。
