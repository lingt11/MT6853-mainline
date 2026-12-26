# 相机

标准 V4L2 节点提供主摄、前摄、超广角和微距的 1280×720 YUYV / NV12 分时采集。传感器与格式限制见 [采集驱动](samsung/)。后置灯由 [MT6360](../charge/FLASH.md) 管理。

## 构建

在基础内核补丁之上合入 cam-pm.patch、cam-smi.patch 和 camsv.patch，合并 media.config。整机设备树需纳入 CAM 电源域、CAMSV、SMI、控制总线以及 [rx/pm.dtsi](rx/pm.dtsi) 和 [rx/map.dtsi](rx/map.dtsi)。电源节点名和 compatible 字符串属于现有设备树接口，需与已部署的 DTB 保持一致。使用同一内核执行 `make Image modules`，生成 videobuf2 模块和 mt6853-camsv-reset.ko。

先按[内核说明](../)构建 PMIC，再从仓库根目录编译相机模块。

```sh
for d in bus power rx samsung; do
    make -C "$KDIR" ARCH=arm64 LLVM=1 M="$PWD/kernel/camera/$d" \
        KBUILD_EXTRA_SYMBOLS="$PWD/kernel/wifi/pmic/Module.symvers" modules || exit 1
done
```

将上述模块、videobuf2-common、videobuf2-memops、videobuf2-vmalloc、videobuf2-v4l2、mt6853-camsv-reset 和 [boot-camera.sh](../../userspace/camera/samsung/boot-camera.sh) 放入 initramfs 的 /camera。regmap-i2c 按启动脚本中的模块树路径提供。无需常驻相机服务。

[独立 OV8856 子设备](ov8856-ofilm/)需要单独的媒体图和供电描述，不能与这套采集驱动同时控制同一颗传感器。
