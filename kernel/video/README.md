# MT6853 视频编解码

V4L2 M2M 前端按应用请求创建硬件会话。编码输入为 NV12，解码输出为 NV12。MDP 负责 MM21 图像转换。多个前端可以同时注册，共用后端一次处理一个任务。设备号由注册顺序决定，应用应按 FourCC 和队列类型选择节点。

| 格式 | 方向 | 接口限制 |
| --- | --- | --- |
| H.264 | 编码和解码 | 编码为 Baseline，解码支持逐行 8 位 4:2:0 的部分 Baseline、Main 和 High 码流 |
| HEVC | 编码和解码 | Main 8 位，解码使用单层单切片 Annex B，支持受限的 I/P/B 帧结构 |
| VP8 | 解码 | 版本 0–3，320×240 至 1920×1080，宽高为偶数 |
| VP9 | 解码 | Profile 0 的子集，8 位 4:2:0，每帧最多 8 个 tile |
| MPEG-2 | 解码 | 逐行 I/P，默认量化矩阵，每行一片，160×128 至 1920×1088 |
| MPEG-4 Visual | 解码 | Simple 矩形 VOL 的 I/P 子集，首帧带 VOL，160×128 至 1280×720 |
| H.263 | 解码 | 基础短头 I/P，支持 sub-QCIF、QCIF、CIF、4CIF 和 16CIF |

编码支持 320×240、1280×720、1920×1080 和 3840×2160。两队列尺寸须相同，使用单平面 MMAP，支持 IDR、P 帧与目标码率调整。更换尺寸或格式时重新打开设备。

HEVC 和 VP9 解码宽度为 320–3840，步长 64，高度为 240–2160，步长 8。HEVC 在带参数集的 IDR 处切换分辨率。收到 SOURCE_CHANGE 和空 LAST 后重新配置 CAPTURE 队列，保持 OUTPUT 开启。MPEG-2 和 MPEG-4 的宽高须为 16 的倍数。支持的尺寸不保证实时帧率。AV1 使用应用软件编解码。

## 构建

在已合入[相机补丁](../camera/)与电源域的内核树上应用 mt6853-video.patch，合并 video.config，并将 mt6853-video.dtsi 纳入整机设备树。构建 Image 与 modules 后，在仓库根目录执行下列命令。

```sh
make -C "$KDIR" ARCH=arm64 LLVM=1 M="$PWD/kernel/video" modules
```

cannon_venc 提供双格式编码及 AVC 解码。其他解码器由同源的独立前端注册。cannon_vcu_caps 负责共享工作区、硬件会话及 /dev/cannon-vcu 接口。前端与[用户态服务](../../userspace/video/)须成套更新。

视频、相机和显示共用 DMA 映射域，仅处理可信媒体。驱动会检查提交参数和缓冲区边界。硬件无法停机时保留映射，禁止强制卸载。当前没有 Android MediaCodec 接口。
