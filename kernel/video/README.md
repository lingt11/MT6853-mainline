# MT6853 视频编解码

V4L2 M2M 前端按应用请求创建硬件会话。编码输入为 NV12，解码输出为 NV12。MDP 负责 MM21 图像转换。一个编码会话和一个解码会话可以共存，初始化顺序见下文。独立 MDP 任务可在视频会话期间借用硬件，和解码转换串行访问 MDP。设备号由注册顺序决定，应用应按 FourCC 和队列类型选择节点。

`Cannon H264/HEVC Encoder` 在 OUTPUT 队列提供完整输入帧的只读裁剪区域。请求非预设尺寸时，先通过 `VIDIOC_TRY_FMT` 查询实际尺寸，另一队列已设置时沿用该尺寸。编码器通过 `VIDIOC_ENUM_FRAMEINTERVALS` 报告各档的标称 30 fps，实际吞吐取决于负载。解码器通过 `VIDIOC_G_SELECTION` 查询 CAPTURE 队列的可见区域。HEVC、VP8 和 VP9 的压缩输入格式带有 `V4L2_FMT_FLAG_DYN_RESOLUTION` 标志，收到分辨率变更事件后应重新查询画幅。

| 格式 | 方向 | 接口限制 |
| --- | --- | --- |
| H.264 | 编码和解码 | 编码为 Baseline，解码支持逐行 8 位 4:2:0 的部分 Baseline、Main 和 High 码流 |
| HEVC | 编码和解码 | Main 8 位，解码使用单层单切片 Annex B，支持受限的 I/P/B 帧结构 |
| VP8 | 解码 | 版本 0–3，320×240 至 1920×1080，宽高为偶数 |
| VP9 | 解码 | Profile 0 的子集，8 位 4:2:0，每帧最多 8 个 tile |
| MPEG-2 | 解码 | 逐行 I/P，默认量化矩阵，每行一片，160×128 至 1920×1088 |
| MPEG-4 Visual | 解码 | Simple 矩形 VOL 的 I/P 子集，首帧带 VOL，160×128 至 1280×720 |
| H.263 | 解码 | 基础短头 I/P，支持 sub-QCIF、QCIF、CIF、4CIF 和 16CIF |

编码支持 320×240、1280×720、1920×1080 和 3840×2160。两队列尺寸须相同，使用单平面 MMAP，编码输入另支持 DMA-BUF，支持 IDR、P 帧与目标码率调整。更换尺寸或格式时重新打开设备。[四摄 720p、主摄与前摄 1080p 以及主摄 4K 的 NV12 路径](../camera/) 可通过 MDP 直接填充相机导出的 DMA-BUF。编码器归还输入前，应用须持有该帧。

HEVC 和 VP9 解码宽度为 320–3840，步长 64，高度为 240–2160，步长 8。HEVC 在带参数集的 IDR 处切换分辨率。收到 SOURCE_CHANGE 和空 LAST 后重新配置 CAPTURE 队列，保持 OUTPUT 开启。MPEG-2 和 MPEG-4 的宽高须为 16 的倍数。支持的尺寸不保证实时帧率。AV1 使用应用软件编解码。

## 构建

在已合入[相机补丁](../camera/)与电源域的内核树上应用 mt6853-video.patch，合并 video.config，并将 mt6853-video.dtsi 纳入整机设备树。构建 Image 与 modules 后，在仓库根目录执行下列命令。

```sh
make -C "$KDIR" ARCH=arm64 LLVM=1 M="$PWD/kernel/video" modules
```

将 cannon_video.ko 和 v4l2-mem2mem、videobuf2 等依赖安装到模块树，运行 depmod。模块注册一个双格式视频编码节点、七个解码节点、一个 MDP 节点和一个 JPEG 编码节点。驱动在解码设置输入格式或编码分配队列时申请工作区，关闭文件后释放。仅查询格式不占用引擎。

HEVC、VP8、VP9、MPEG-2、MPEG-4 和 H.263 解码在驱动内完成。H.264 解码及两种视频编码还需要[原厂运行库桥接](../../userspace/video/)。默认只允许管理员打开编解码节点，可用 `desktop_uid` 授权一个可信用户。

视频、相机和显示共用 DMA 映射域，仅处理可信媒体。驱动会检查提交参数和缓冲区边界。硬件无法停机时保留映射，禁止强制卸载。当前没有 Android MediaCodec 接口。

## 图像处理

`Cannon MDP` 和 `Cannon JPEG Encoder` 使用 V4L2 M2M 单平面 MMAP 队列，沿用模块的访问权限，共用视频硬件资源。无需原厂运行库桥接。先设置 OUTPUT 的 NV12 或 NV21 输入，再设置 CAPTURE。输入宽度按 16 像素对齐，高度为偶数。

- JPEG 输出与输入等大，使用 `V4L2_PIX_FMT_JPEG` 和 `V4L2_CID_JPEG_COMPRESSION_QUALITY`，质量映射到四档。读取时使用 `bytesused`。不提供 JPEG 解码。
- MDP 可输出 NV12 或 NV21。通过 OUTPUT 的 `VIDIOC_S_SELECTION` 设置裁剪，左边界和宽度按 16 对齐，上边界和高度为偶数。通过 `V4L2_CID_ROTATE` 设置 0、90、180 或 270 度，转 90 或 270 度时交换输出宽高。裁剪、缩放、色度转换和旋转可以一次提交。驱动先缩放再旋转，中间帧保留在内核专用 DMA 缓冲区。
- 缩放输入和旋转前输出的宽度均不超过 3840，宽高需同时缩小或同时放大，每轴比例为 1/4 至 2。输出宽高应为偶数。

### DMA-BUF 共享

MDP 和 JPEG 通过 `VIDIOC_ENUM_FRAMESIZES` 枚举共用范围 64×64 至 4096×3072，宽度步长 16、高度步长 2。竖图高度可达 4096，总像素不超过 4096×3072。MDP 输出宽度也可按 2 对齐，具体尺寸用 `TRY_FMT` 查询。JPEG 输入裁剪区域固定为整帧，MDP 可查询输出合成区域。旋转和 JPEG 质量支持 V4L2 控件事件。

MDP 和 JPEG 的 OUTPUT 可使用单平面 `V4L2_MEMORY_DMABUF` 导入可 vmap 的线性 NV12/NV21，要求无额外行填充，数据从偏移 0 开始。CAPTURE 使用 MMAP，可用 `VIDIOC_EXPBUF` 导出。按 QUERYBUF 的长度映射，按 DQBUF 的 bytesused 读取有效数据。

硬件直连要求两端 IOVA 连续、地址对齐且位于 32 位寻址范围内。JPEG 输入高度还需按 16 行对齐。

### H.264 和 HEVC 共享输入

编码 OUTPUT 接受单平面线性 NV12 DMA-BUF，要求可 vmap，行距等于宽度，UV 紧接可见 Y 数据。设置 bytesused 为可见帧大小，length 使用实际分配长度。生产者完成后再提交，等待编码输入出队后复用。驱动等待已有写入栅栏，不代替应用管理缓冲区所有权。

编码直读要求连续的 32 位 IOVA、16 字节对齐，映射至少覆盖 `宽 × (高 + 对齐后的高 / 2)` 字节。H.264 高度向上对齐到 16 行，HEVC 对齐到 32 行。其他可访问的输入使用内部工作区。

### 解码输出直接用于编码

先设置编码器两端格式并分配 CAPTURE 队列，完成固件初始化。随后设置解码器 OUTPUT 格式，驱动将编码器的 DMA 分配记录和设备引用独立保存，解码器使用自己的工作区。两个会话可分别关闭。

先启动解码时，编码器需要匹配目标格式和尺寸的配置。配置不可用时可能返回 `EBUSY`。跨分辨率转码建议先初始化编码器。

解码器 CAPTURE 使用 MMAP，按 QUERYBUF 返回的实际长度映射。用 VIDIOC_EXPBUF 和 O_CLOEXEC 导出，等待解码出队后将同一 fd 交给编码 OUTPUT，输入归还后才可重新排队解码。尺寸须与编码预设匹配。NV12 有效长度不包含额外色度行。
