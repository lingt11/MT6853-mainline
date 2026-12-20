# Cannon 上的 PanVK DRM 实验包

适用于本机 Arch Linux ARM64 的 Panfrost 内核。无需刷机、不启动 Kbase、不替换全局 Mesa。只在普通桌面用户的进程内选择实验 ICD，禁止用 root 执行应用。此驱动未通过 Vulkan 一致性认证。

解包后在目录内执行 `sha256sum -c SHA256SUMS`。使用 `./cannon-vk 程序名 参数` 启动单个程序。桌面亮屏时可运行 `./cannon-vk vkcube --wsi wayland --c 90`。可选的 `./cannon-vk ./triangle` 运行一次离屏读回。退出进程后环境变量自然失效。不要把 JSON 复制到系统 ICD 搜索目录。

本机 #150 测得 DRM renderD128、13b5:90930000、PanVK-G57 MC3。硬件着色器三角形通过 fence 和像素读回。Wayland 原生 vkcube 使用 linux-dmabuf，90 次挂接，首末间隔 1.479642 秒，退出码 0。熄屏时合成器可能暂停帧回调，第一次熄屏测试超时。未做肉眼颜色验收、压力测试或 Android 适配。窗口提交频率不等同于 GPU 性能跑分。

## 重建

沿用 build-panvk.sh 固定的 JimVulkan 源码、补丁、host-tools 和 ARM64 交叉配置。补充 Wayland client/server 开发文件、wayland-protocols 和主机 wayland-scanner。用同一环境执行 `bash gpu/native-kbase/build-wayland.sh /path/to/icd-build`。输出在 dist-drm。build-drm-wsi.py 仅在构建目录重新编译设备枚举单元并链接独立库，保留原 Kbase-only 成品。测试程序来自 cannon_vulkan_triangle.c，需用目标平台 Vulkan 头和 loader 编译。此包面向当前 Arch ABI，不能复制给 Bionic 使用。
