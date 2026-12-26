# 实验启动镜像模块

仅供 Kbase 冷启动分支使用，普通 Panfrost DRM 路线无需这些修改。使用同一输出树构建全部模块。initramfs 的 modules/lib/modules/7.4.0-rc6 目录中放置 kernel、extra、depmod 索引和本目录两个可执行加载脚本。在 extra 中运行以下命令。

```sh
sha256sum cannon_gauge.ko >../gauge.sha256
sha256sum rng-core.ko cannon_trng.ko >../rng.sha256
```

从仓库根运行 `python3 kernel/check-kbase-modules.py "$KOUT/Module.symvers" "$INITRAMFS_DIR"`。脚本核对符号 CRC，不能代替模块签名或真机验证。启动时使用临时内存文件系统覆盖 Arch 的模块及 /cannon13 目录，保留现有启动入口。不要叠加旧 arch/modules.patch。用于硬件提交前确认实验系统固件搜索路径能找到原厂 valhall-1691526.wa，本仓库未分发该固件。当前新内核只做编译和打包检查，已通过真机验收的是之前的 #151。
