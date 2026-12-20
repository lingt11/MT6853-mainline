# Cannon 主摄和前摄

当前提供阻塞式 V4L2 read 单帧采集。两个节点共享 CAMSV3 和 LARB13，串行工作，每次读取重新上电并在结束时释放。模块加载默认只识别。video=1 默认只输出传感器内置彩条，实景需要在加载时显式设置 scene=1。不要同时加载超广角诊断模块。未实现连续预览、自动对焦、自动曝光或闪光同步。

| 模组 | 总线与七位地址 | CSI 端口 | 分辨率 | DMA 行距 | V4L2 每行字节 |
| --- | --- | --- | --- | --- | --- |
| S5KGM1ST OFILM | I²C2 0x10 | 1 | 4000×3000 | 5056 | 5000 |
| S5K3L6 OFILM | I²C4 0x2d | 2 | 4208×3120 | 5312 | 5260 |

主摄使用原厂合并像素预览模式，关闭额外的 PDAF 数据。两路均使用四条数据线，双像素模式，CAMSV 打包器为 0x29。主摄和前摄的内置竖彩条均按 GRBG 解码。预设实景主摄 GRBG、前摄 GBRG，需用实景核对。曝光控制以行为单位，模拟增益单位为 1/32，默认 1600 行、3 倍，读取前可调。

## 构建和运行

需要与目标内核匹配的构建目录、CAM 测试电源域和 IOMMU 映射节点、内置 V4L2 核心、已应用 camsv.patch 的源码和电池模块符号。standby.h 来自原厂 GPL 驱动。可在本目录运行 `python3 extract.py /path/to/k6853v1_64_6360` 重新生成。脚本校验原始文件并剔除前摄预览表末尾自动启流序列。

在仓库根目录设置 KDIR 和 PMIC_DIR，沿用主内核编译环境。

```sh
for d in bus power rx samsung; do
    make -C "$KDIR" M="$PWD/camera/$d" KBUILD_EXTRA_SYMBOLS="$PMIC_DIR/Module.symvers" modules || exit 1
done
mkdir -p kit
cp camera/bus/cannon-camera-i2c.ko camera/power/cannon-cam-power.ko kit/
cp camera/rx/cannon-cam-cycle.ko camera/rx/cannon-map-test.ko kit/
cp "$KDIR/drivers/media/platform/cannon-camsv/mt6853-camsv-reset.ko" kit/
cp camera/samsung/cannon-dual-*.ko camera/samsung/camera.sh camera/samsung/capture.py kit/
(cd kit && sha256sum *.ko >SHA256SUMS)
```

在手机上进入对应套件目录。需管理员权限，确保没有其他相机模块占用总线。临时覆盖层中的 phandle 只适用于已核对的设备树。以下命令只采内置彩条。

```sh
sh camera.sh bars
python3 capture.py main >main.raw
python3 capture.py front >front.raw
sh camera.sh stop
```

使用实景前先确保镜头朝向合适，注意视频节点对其他进程的访问权限。显式加载 `sh camera.sh live` 后，对应命令为 `python3 capture.py main --live` 或 `python3 capture.py front --live`，需将标准输出重定向至私有文件。结束运行 `sh camera.sh stop`。当前仅支持一次读满一帧，输出是紧密排列的 V4L2 packed RAW10，不包含 DMA 补齐字节。若返回 DMA 排空失败并保留映射，不强制卸载，重启后检查。

实机两次通过节点采集的彩条 SHA-256 如下，每帧均核对过行数、保护区和八条色带。

- 主摄 `f57a06c6bfd9542280a6e88c692bc25714709743aa9d60f06e7c1a30e1aebb23`
- 前摄 `cee5b35b45230dd7778d40575902527519b95315eb9b03666220499994b532c5`
