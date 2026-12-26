# 相机加载和采集

[boot-camera.sh](boot-camera.sh) 由 initramfs 的 init 在切换根文件系统前加载，标准节点可直接通过 V4L2 使用。启动镜像已经加载模块时请勿重复加载。

在没有预载相机模块的系统上，将 [camera.sh](camera.sh) 与[配套模块](../../../kernel/camera/)及 SHA256SUMS 放在同一目录。使用 `sh camera.sh standard` 注册标准节点，或使用 `sh camera.sh live` 注册主摄和前摄的 RAW10 采集节点。定帧采集可指定 `live 帧数 front` 或 `live 帧数 main`。关闭使用相机的程序后，执行 `sh camera.sh stop` 卸载本工具加载的模块。
