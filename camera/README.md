# Cannon 相机开发

当前只构建媒体框架、CAMSV 采集桥和 OV8856 OFILM 子设备。没有启用相机节点，也没有可用的视频流。

## 构建

在已经应用本仓库内核补丁的内核源码根目录运行以下命令。环境变量 CANNON 指向本仓库的绝对路径。使用与主内核相同的 LLVM 和 Rust 环境。

```sh
export ARCH=arm64 LLVM=1
patch -p1 -F0 < "$CANNON/camera/camsv.patch"
scripts/kconfig/merge_config.sh -m "$CANNON/kernel/cannon.config" "$CANNON/camera/media.config"
make olddefconfig
make Image modules
make M="$CANNON/camera/ov8856-ofilm" modules
```

新增的媒体模块依赖 videobuf2，部署时需重新生成模块依赖并同步所有外置驱动。不要将新模块混入运行中的旧内核。camsv.dtsi 只记录已核对的寄存器和中断，全部节点默认禁用。

## 板级约束

- CAM2 可以装 OV8856 或 OV02B10。先区分供电芯片，再验证传感器 ID。EEPROM 厂商字节无法区分两种传感器。
- I²C9 上的 FAN53870 和 PM8008 分别使用不同的寄存器寻址格式。I²C8 上的 EEPROM 在原厂 cam_cal 表使用 0x50，在 OV8856 驱动使用 0x51。地址均为 7 位。
- identify 只适用于尚未注册 I²C8/9 的 Cannon。手动加载即触发固定地址读取，短暂开总线时钟。不得与系统 I²C 驱动并用或设置自动加载。
- GPIO82 是共用电源控制线。禁止在未知供电状态下单独切换。必须明确供电顺序、时钟、CSI 通道、接收端路由与 DMA 停止流程后才能启流。
