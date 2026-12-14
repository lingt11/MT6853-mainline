# Redmi Note 9 5G · MT6853 mainline

[下载 v16 实验构建](https://github.com/lingt11/MT6853-mainline/releases/tag/v16) · Xiaomi cannon · arm64 · Linux 7.4.0-rc6 #18

**仅供原测试机使用。** v16 整包尚未刷机验证。内存盘按固定 UUID 查找既有 Alpine 根分区和 home 分区，温度驱动包含测试机专用的六路 LVTS 校准数据。其他设备须先适配分区、校准和启动环境。镜像不含 Alpine 根文件系统、个人 SSH 密钥或 Wi-Fi 配置。请保留原 boot 及恢复途径。

## 验证范围

- [内屏显示](display/README.md) 已在 v13 真机在线验证。v16 启动时尝试接管 LK 保留的 1080×2340 显示图层，支持 Panfrost 渲染和 DMA-BUF 共享。依赖原有背光和显示时序。

- v13 真机已启动 Alpine 3.20.3，八核、UFS、Panfrost Mali-G57 MC3、USB ACM 和 Wi-Fi 已运行。底层文件系统只读，根目录使用临时叠加层。
- UAC2 已在设备端完成播放和采集准备，未验证主机双向传输。Wi-Fi 存在重复包和偶发丢包，EMI 权限尚未独立确认。联网依赖现有系统里的厂商固件、wmtloader、mtk_launcher 和 wpa_supplicant 配置。
- v16 集成实验性充电管理与 CPU 温度、频率监测。已在 v13 在线验证停充和温度读取，自动恢复充电及完整温控保护未经验证。未启用 CPUFreq、系统休眠。

## 构建文件

下载 Release 中的三个二进制文件和 SHA256SUMS 后，在同一目录运行 `sha256sum -c SHA256SUMS`。cannon-v16.img 是 Android boot 镜像，Image.gz 和 ram16.gz 分别是从镜像提取的内核和内存盘。可用 `python3 extract.py cannon-v16.img` 再次提取，会覆盖当前目录同名文件。

## 源码与依赖

本仓库保存板级改动和配置。完整内核、厂商树和 Alpine 用户空间需另备。

- 在上游 Linux 7.4-rc6 源码根目录用 `patch -p1 < "$REPO/kernel/cannon.patch"` 应用补丁。REPO 为本仓库绝对路径。复制 kernel/cannon.config 为 .config，复制 kernel/cannon-linux.dtb 到内核根目录。运行 `make ARCH=arm64 LLVM=1 olddefconfig` 和 `make ARCH=arm64 LLVM=1 Image.gz modules`。
- gpu 包含 GPU 供电及绑定模块。charge 和 soc 为外部模块，使用匹配的内核构建树及 Module.symvers。wifi 由 dsh 的移植成果整理，基于 [AOSP-on-Cannon 厂商树](https://github.com/AOSP-on-Cannon/kernel_xiaomi_cannon/tree/575094594b964272449ad3f33b56359f574426ce)。按 wifi/build.sh 的目录约定准备工作区，先在厂商树应用 wifi/port.patch。
- ramdisk 包含启动脚本。修改内存盘大小时须同步更新设备树的 linux,initrd-end 和 boot 头。仓库未提供完整的一键打包流程。
