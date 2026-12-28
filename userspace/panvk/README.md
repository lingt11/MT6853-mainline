# Steam 私有 PanVK 驱动

旧版 `libvulkan_cannon_drm.so` 依赖 `libdisplay-info.so.3`。Arch 升级到
`.so.4` 后，Steam 游戏可能在创建 DXGI factory 时退出。

用桌面用户运行，需安装 `binutils`、`libarchive` 和 `patchelf`。先退出游戏。

```sh
./fix-display-info "$HOME/cannon-drm-x11"
```

脚本优先复用驱动目录中校验通过的兼容库。首次安装默认从 pacman 缓存提取，
也可把 Arch Linux ARM 的 `libdisplay-info-0.3.0-1-aarch64.pkg.tar.xz`
路径作为第二个参数。提取的库必须匹配已验签版本的 SHA-256。

脚本只改私有驱动的 DT_NEEDED，使用 Steam 容器可见的绝对路径。
系统升级和清理 pacman 缓存都不影响已安装的兼容库。替换旧 ABI 驱动后
重新运行即可。若驱动目录移动，请从原始驱动重新安装。新驱动原生依赖
`.so.4` 时无需此修复。私有兼容库不会随系统更新。
