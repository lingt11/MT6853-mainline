# Cannon 内屏接管

在匹配的 Linux 构建树上运行 `make -C "$KERNEL" M="$PWD" ARCH=arm64 LLVM=1 modules`。启动时只加载 cannon_display.ko。cannon_scan.ko 是独立诊断模块，读取寄存器和两个屏幕像素，未打入镜像。

驱动检查电源、时钟、活动扫描线、前景图层地址和尺寸，并排除与系统 RAM 重叠的区域。仅在匹配本机 LK 显示布局时注册 SimpleDRM。失败时保留 USB 启动路径，检查 /run/display-init.log 和 dmesg。

## 真机验证

在 v13 上在线加载后，Panfrost 使用 renderD128，SimpleDRM 使用 card1 和 fb0。只在节点匹配且没有其他程序占用 DRM master 时运行测试。需要 Python 3、libdrm、GBM、EGL 和 GLES，使用默认 Python 断言设置。

- `python3 kms.py` 通过 DMA-BUF 共享线性缓冲，行距 4352 字节，画面为 1080×2340。显示紫底绿三角约 10 秒后恢复原帧。扫描显存实测角落为 0xff290a6b，中心为 0xff2effa1。
- `python3 show.py` 用 GPU 绘制蓝绿色背景和橙色三角形，再由 CPU 回读并覆盖 fb0。该图已在手机上目视确认。

应用使用 DMA-BUF 时无需整帧回读。SimpleDRM 仍会复制到 LK 显存。依赖开机时已开启的面板和背光，尚未接管亮度调节、触摸或休眠恢复。
