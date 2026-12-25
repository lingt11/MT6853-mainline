# Cannon 主摄、前摄与超广角

## 标准三摄模式

Arch 启动镜像通过 ramdisk/init 中的可选入口加载 /camera/boot-camera.sh。它只执行一次，加载内核模块与设备树覆盖层，无需 systemd 相机服务。将配套的 camera/samsung/boot-camera.sh 和 kit 中的 11 个 .ko 放入 initramfs 的 /camera，保留原有 regmap-i2c 和电池模块。仅适配已核对的 Cannon 设备树与模组。

三颗摄像头各注册一个 V4L2 节点。按 /sys/class/video4linux/video*/name 区分 GM1ST 主摄、3L6 前摄与 OV8856 Wide 超广角，编号取决于注册顺序。三者均提供 1280×720、30 fps、BT.601 有限范围。默认 YUYV 每帧 1843200 字节。也可用 VIDIOC_S_FMT 选择单缓冲区 NV12，前 720 行为 Y，后 360 行为交错 UV，每行 1280 字节，每帧 1382400 字节。两种格式均直接从 RAW10 转换。切换格式前需停流并释放队列缓冲区。驱动对 Bayer 单元做简单插值和固定色彩增益，细节和色彩与完整 ISP 有差距。无需专用录像脚本。

OV8856 Wide 仅在标准模式注册，优先使用 /dev/video4，保留视频编解码节点编号。使用前须确认模组为 OV8856 和 FAN53870。驱动从 1632×1224 中垂直居中截取 918 行，按 Bayer 单元缩放至 720p。曝光和模拟增益需在启动采集前设置，未实现自动曝光。传感器目标帧率为 30 fps，复制期间遇到下一帧时会丢弃当前帧，连续 12 次超时则停止采集。

打开节点查询格式不启动传感器。STREAMON 或首次读取时上电，STREAMOFF 或关闭采集句柄时断电。三摄共用一条采集链，同时取流返回 EBUSY，切换前需先停流。应用来不及归还缓冲区时跳过该帧。标准模式按应用停流，旧的定帧数 RAW10 模式仍可单独加载。

未加载相机模块的开发系统可以用 `sh camera.sh standard-bars` 验证内置彩条，或用 `sh camera.sh standard` 注册实景节点。仅用 `sh camera.sh stop` 卸载由该工具加载的模块。已在启动镜像中启用时不要重复加载。

## 独立 RAW10 模式


提供阻塞式 V4L2 read 单帧采集和双摄分时 720p 连续采集。两个节点共享 CAMSV3 和 LARB13，串行工作，单帧模式每次读取重新上电，录像模式每次会话只上电一次。模块加载默认只识别。video=1 默认只输出传感器内置彩条，实景需要在加载时显式设置 scene=1。不要同时加载超广角诊断模块。录像模式支持自动曝光。未实现自动对焦或闪光同步。

| 模组 | 总线与七位地址 | CSI 端口 | 分辨率 | DMA 行距 | V4L2 每行字节 |
| --- | --- | --- | --- | --- | --- |
| S5KGM1ST OFILM | I²C2 0x10 | 1 | 4000×3000 | 5056 | 5000 |
| S5K3L6 OFILM | I²C4 0x2d | 2 | 4208×3120 | 5312 | 5260 |

主摄使用原厂合并像素预览模式，关闭额外的 PDAF 数据。两路均使用四条数据线，双像素模式，CAMSV 打包器为 0x29。主摄和前摄的内置竖彩条均按 GRBG 解码。预设实景主摄 GRBG、前摄 GBRG，需用实景核对。曝光控制以行为单位，模拟增益单位为 1/32，默认 1600 行、3 倍，读取前可调。

## 构建和运行

需要与目标内核匹配的构建目录、CAM 测试电源域和 IOMMU 映射节点、内置 V4L2 核心、已应用 camsv.patch 的源码和电池模块符号。standby.h 来自原厂 GPL 驱动。可在本目录运行 `python3 extract.py /path/to/k6853v1_64_6360` 重新生成。脚本校验原始文件并剔除前摄预览表末尾自动启流序列。

先按[相机构建步骤](../README.md#构建)合并 `camera/media.config`，用目标内核的配置执行 `make Image modules`。仅准备内核头文件不会生成套件所需的四个 videobuf2 模块和 `mt6853-camsv-reset.ko`。在仓库根目录设置 KDIR 和 PMIC_DIR，沿用主内核编译环境。以下示例要求 `kit` 尚不存在，避免混入旧模块。

```sh
for d in bus power rx samsung; do
    make -C "$KDIR" M="$PWD/camera/$d" KBUILD_EXTRA_SYMBOLS="$PMIC_DIR/Module.symvers" modules || exit 1
done
mkdir kit || exit 1
for v in common memops vmalloc v4l2; do
    cp "$KDIR/drivers/media/common/videobuf2/videobuf2-$v.ko" kit/ || exit 1
done
cp camera/bus/cannon-camera-i2c.ko camera/power/cannon-cam-power.ko kit/ || exit 1
cp camera/rx/cannon-cam-cycle.ko camera/rx/cannon-map-test.ko kit/ || exit 1
cp "$KDIR/drivers/media/platform/cannon-camsv/mt6853-camsv-reset.ko" kit/ || exit 1
cp camera/samsung/cannon-dual-overlay.ko camera/samsung/cannon-dual-id.ko kit/ || exit 1
cp camera/samsung/boot-camera.sh camera/samsung/camera.sh camera/samsung/capture.py camera/samsung/record.py kit/ || exit 1
clang --target=aarch64-linux-gnu -O3 -fuse-ld=lld -fPIC -shared -nostdlib camera/samsung/develop.c -o kit/develop.so || exit 1
(cd kit && sha256sum *.ko *.py *.so boot-camera.sh camera.sh >SHA256SUMS)
```

在手机上进入对应套件目录。需管理员权限，确保没有其他相机模块占用总线。临时覆盖层中的 phandle 只适用于已核对的设备树。以下命令只采内置彩条。

```sh
sh camera.sh bars
python3 capture.py main >main.raw
python3 capture.py front >front.raw
sh camera.sh stop
```

使用实景前先确保镜头朝向合适，注意视频节点对其他进程的访问权限。显式加载 `sh camera.sh live` 后，对应命令为 `python3 capture.py main --live` 或 `python3 capture.py front --live`，需将标准输出重定向至私有文件。结束运行 `sh camera.sh stop`。单帧模式一次读满一帧，输出是紧密排列的 V4L2 packed RAW10，不包含 DMA 补齐字节。若返回 DMA 排空失败并保留映射，不强制卸载，重启后检查。

实机两次通过节点采集的彩条 SHA-256 如下，每帧均核对过行数、保护区和八条色带。

- 主摄 `f57a06c6bfd9542280a6e88c692bc25714709743aa9d60f06e7c1a30e1aebb23`
- 前摄 `cee5b35b45230dd7778d40575902527519b95315eb9b03666220499994b532c5`

## 主摄和双摄分时 720p30 录像

在匹配的 Cannon 内核和设备树上使用套件。需要 Python 3 和 libturbojpeg.so.0。以下示例用四秒彩条验证，录像时只注册选中的一个节点，默认前摄。实景需要将两处 bars 都替换成 live，并确认前摄拍摄范围。请使用私有输出目录并预留空间。

```sh
umask 077
sh camera.sh bars 120
trap 'sh camera.sh stop' EXIT
python3 record.py bars front.avi
sh camera.sh stop
trap - EXIT
```

第二个参数是帧数，每次打开文件后从第一次读取开始采集，0 表示单帧照片模式。读取至 EOF 会等待最后一帧的停机检查。提前关闭会取消采集。录像支持 read 和 V4L2 MMAP 流式采集。首次读取或 STREAMON 启动硬件。每帧 1152000 字节，V4L2 紧密打包 RAW10。录像脚本在手机上完成去马赛克、简单白平衡、暗部提亮、相邻帧弱降噪和 MJPEG 编码。无音轨。使用传统 AVI 索引，避免单个文件达到 4 GiB。正式录制前应检查可用空间。长时间性能尚未验证。

前摄采用原厂高速模式的中央裁切和 2×2 合并，视角比拍照模式窄。帧长改为 3268 行，行长 4896，像素时钟 480 MHz。完成中断后在下一帧写入前将已验证的 DMA 区复制到 临时缓冲区，检查通过后打包到 videobuf2 队列。发生超时、队列溢出或跨帧覆盖时返回错误。实景自动曝光按绿通道采样，最多约 30 ms、16 倍模拟增益。每六帧更新一次，优先采用 10 ms 的整数倍。前摄实景录像可通过 V4L2 切换手动曝光。先在 `/sys/class/video4linux/video*/name` 中找到 `Cannon 3L6 live`，将下面命令中的 `/dev/videoN` 替换为对应路径，并用 `v4l2-ctl -d /dev/videoN --get-fmt-video` 核对 1280×720、`pGAA`（packed GBRG RAW10）。标准模式的同名节点使用 YUYV，不是这里的 RAW10 录像节点。手动曝光示例：`v4l2-ctl -d /dev/videoN --set-ctrl=auto_exposure=1,exposure=1600,analogue_gain=96`；恢复自动曝光：`v4l2-ctl -d /dev/videoN --set-ctrl=auto_exposure=0`。

真机验证 1280×720 实景连续拍摄 120 帧。硬件首末帧开始时间相隔 3967095 微秒，119 个间隔，最大间隔 33452 微秒。120 帧均完成，原生 AVI 解码 120 帧，时长 4 秒。低照度下保留噪点，未标定前摄色彩。

在上述前摄彩条模式加载后，先匹配 `Cannon 3L6 bars` 和 1280×720、`pgAA`（packed GRBG RAW10），不要选同名的标准 YUYV 节点。将 `/dev/videoN` 替换为已核对的节点，再用 `v4l2-ctl -d /dev/videoN --stream-mmap=8 --stream-count=120 --stream-to=/dev/null` 验证。请求帧数不应超过加载时的上限。已在真机彩条模式提前停止并重开，MMAP 和 AVI 各完成 120 帧。实景数据来自之前的 read 版本。

主摄使用同一套命令，将加载行改成 `sh camera.sh bars 120 main`，此时 MMAP 验证选用 `Cannon GM1ST bars`（仍为 1280×720、`pgAA`）。实景时使用 `sh camera.sh live 120 main` 和 `python3 record.py live main.avi`。切换摄像头前停止录像并执行 `sh camera.sh stop`。使用同一套件内的脚本和 develop.so，主摄实景选用 GRBG，前摄实景选用 GBRG。

主摄 GM1ST 使用原厂 slim_video 表，492 MHz、行长 2512、帧长 6529 行，自动曝光以 1959 行为约 10 ms。真机内置彩条 MMAP 和 AVI 分别完成 120 帧，首末帧间隔分别为 3967088 和 3967106 微秒。AVI 解码得到 1280×720 八色竖条。主摄实景曝光、颜色和长时间稳定性尚未验证。

### 主摄录像对焦

仅主摄实景录像启用 DW9800W。每次上电核对马达 ID，使用原厂初始化序列。默认在中心区域比较绿通道对比度，先粗调再细调，约两秒完成首次对焦。之后清晰度持续下降会重新搜索。低纹理、暗光或画面移动时可能误判。位置范围 320–800 是软件限制，未按单机 EEPROM 标定距离。

在加载主摄实景录像模式后，匹配 `Cannon GM1ST live` 和 1280×720、`pgAA`，将下面的 `/dev/videoN` 替换为已核对的 RAW10 录像节点。手动位置使用马达码值。

```sh
v4l2-ctl -d /dev/videoN --set-ctrl=focus_automatic_continuous=0,focus_absolute=500
v4l2-ctl -d /dev/videoN --set-ctrl=focus_automatic_continuous=1
```

主摄测光同时约束平均亮度和亮部，录像转换器压缩高光。已完成主摄实景自动对焦 120 帧，首末帧间隔 3967080 微秒，停流、归位和断电成功。手动位置和持续跟焦尚未单独验证。请配套更新总线模块、传感器模块和 develop.so。录像样片不随套件分发。

### HI259 OFILM 微距

标准模式按需注册 Cannon HI259 Macro，优先使用 /dev/video5。与其他相机共用采集锁和 CAMSV3。原厂 CAM3 配置使用端口 5、PHY A 第二半、单通道 784 Mbps。GPIO58 高电平复位，GPIO82 仅确认状态。上电后两次校验 0xe1，再装载 24 MHz 预览表。寄存器表取自 AOSP-on-Cannon/kernel_xiaomi_cannon 的 575094594b96，文件为 hi259ofilm_mipiraw_Sensor.c。

接收 1600×1200 RAW10，中心裁剪后转换为 1280×720 YUYV 或 NV12。曝光为 4–1446 行，模拟增益 64–512（64 为 1 倍），在开始采集时应用。传感器彩条已验证两种输出及切换回广角，尚未验证实景色彩和曝光。
