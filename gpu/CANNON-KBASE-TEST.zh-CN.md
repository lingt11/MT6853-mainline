# Cannon Mali-G57：原生 Linux Vulkan 实机试用

一份补丁，应用在仓库 main `79baa0e1eb179790240fbe1974e8acb168515df6`。
目标机为国行 Redmi Note 9 5G M2007J22C / cannon。补丁包含专用 Kbase 测试内核、
原生 glibc PanVK 构建和驱动验收程序，不需要 Android、Bionic、原厂 EGL/HAL，
不替换系统 Vulkan ICD。默认 main 的 Panfrost 保持不变。
**没有 Cannon 实机通过记录；不能把编译、节点或软件测试当成硬件加速。**

## 1. 生成可测试的内核和 boot

1. 单独工作树执行 `git apply --check -- /path/to/Cannon-Kbase-Linux-79baa0e.patch` 后应用。
   目标内核使用干净的 Linux `292ac9b693fa0ccb541abb54c60a8507507ce364`。
   沿用项目的 LLVM/Rust 环境，使用新 O 目录：

   ```sh
   JOBS=8 bash kernel/build-cannon-kbase.sh build /path/to/clean/linux /path/to/kbase-out
   ```

2. 用同一个 O 和 `Module.symvers` 重编 `wifi/pmic/cannon_battery.ko`、
   initramfs 和 rootfs 使用的其余外置模块，不混用旧内核模块。
   新 `cannon_power.ko`、`cannon_bind.ko`、`cannon_battery.ko` 放进 initramfs 根目录；
   使用补丁后的 `ramdisk/init`，Arch 仍按仓库原流程应用 `arch/modules.patch`。
3. 准备新的压缩 initramfs 并把实际长度嵌回 Image：

   ```sh
   bash kernel/build-cannon-kbase.sh initrd /path/to/linux /path/to/kbase-out /path/to/new-initramfs
   ```

   用项目现有、已验证的 Cannon boot 打包方式；打包头的 ramdisk_size 同步为实际长度。
   保留原本可启动的 boot 和独立恢复路径。没有可靠回退不要刷。本补丁不改分区，
   不自动刷机。只用真正冷启动；测试内核不要热重绑、卸载模块、主动 suspend 或
   反复暖重启。Kbase 测试启动和原 Panfrost 启动互斥。

## 2. 构建原生 Linux ICD 和离屏测试

先在可以编译的 glibc Linux 环境准备 Meson、Ninja、C/C++ 工具链、Python（Mako、packaging、
PyYAML、PLY）、pkg-config、Clang/LLVM 和 SPIR-V 工具开发包（已用 LLVM 19），
以及 libdrm、expat、zlib 开发包。LLVM 配套需要 OpenCL/Clang 头、libclc、
SPIRV-LLVM-Translator、SPIRV-Tools 与 glslang。测试程序另需 Vulkan 头和 loader 的开发包。
Debian 13 对应的 LLVM 包包括 `llvm-19-dev`、`libclang-19-dev`、
`libclang-common-19-dev`、`libclc-19-dev`、`libllvmspirvlib-19-dev`。
源文件锁定 JimVulkan `mali-panvk` 提交 `f43437501d8cd8c0733327adaf87d818d86ce64b`，
脚本验证归档 SHA-256 后才使用，不安装到系统目录。

ARM64 glibc 本机构建示例（在资源足够的构建机上做，不用在手机上跑整套编译）：

```sh
JOBS=8 bash gpu/native-kbase/build-panvk.sh /path/to/icd-build
sh gpu/native-kbase/build-smoke.sh /path/to/cannon-test-bin
```

如果是 x86_64 Linux，给第一个脚本设置 `CROSS_FILE=/path/to/aarch64-glibc.ini`。
Meson cross file 需指向 ARM64 GCC/G++、ar 和目标发行版 sysroot 的 pkg-config 数据。
保留和手机系统相容的 glibc 与 libdrm；不要把用较新 glibc 链接的文件直接放到更老的系统。
第二个脚本本身只编两个小 C 程序，可在手机的 ARM64 Linux 上执行。
也可预先下载锁定源码归档，作为第一个脚本的第二个参数。不会自动下载 Meson 子项目。

## 3. 手机实测

冷启动 Kbase 测试 boot 后，先看 `dmesg` 里 `cannon-power`、`cannon-mfg`、
`cannon-kbase` 或 `mali` 的首个错误以及 `/dev/mali0`。节点仅 root 可访问，
不要改成全局可写。把 `icd-build/dist` 和两个 ARM64 测试程序放到受信任的 Linux 目录。
系统 Vulkan loader 路径示例：Arch 为 `/usr/lib/libvulkan.so.1`，
Ubuntu ARM64 通常为 `/usr/lib/aarch64-linux-gnu/libvulkan.so.1`。

```sh
sudo bash gpu/native-kbase/run-test.sh /path/to/dist /path/to/cannon-test-bin /path/to/libvulkan.so.1 triangle
```

通过标志为 `PASS_ARM_G57_VULKAN_SHADER_TRIANGLE`：标准 Vulkan pipeline 绘制真实着色器
三角形，等待 fence、读回图像，并检查内外采样像素。ICD 只接受该 Cannon Kbase 冷启动
设备及预期的 JM UK 11.31/DDK/G57，禁用探测性提交；不接受 DRM 设备和软件回退。
若三角形失败，可保留首次失败和内核日志；`smoke` 是独立的清屏读回验收，不可代替
三角形成功。遇到挂起、GPU fault 或重置错误时，保存日志后冷启动回原 boot，不自动重试。

这一版只做原生 Vulkan 离屏，不声称桌面合成、EGL/GLES、Droidloom、
窗口显示或外部 DMA-BUF 已经支持。原 Panfrost 正常启动仍是回退。
