# Arch 配套文件

#146 的实机 boot 依赖根文件系统中的独立模块目录。先准备好目录和挂载目标，再把 `modules.patch` 应用到仓库根目录下的 `ramdisk/init` 并重新打包。缺少挂载目标会中断启动。保留上一版 boot 和它的模块目录以便回退。

1. 将匹配当前内核配置的完整模块树及 depmod 索引放到 `/usr/lib/cannon-146/modules/`。该目录下直接包含 kernel、extra、modules.dep 等。实机共 43 个模块，其中 rng-core 和 cannon_trng 由 Arch 加载。
2. 将 load-gauge 和 load-rng 安装到 `/usr/lib/cannon-146/`，保留可执行权限。用本次编译的模块生成校验文件。

```sh
cd /usr/lib/cannon-146/modules/extra
sha256sum cannon_gauge.ko > ../../gauge.sha256
sha256sum rng-core.ko cannon_trng.ko > ../../rng.sha256
```

3. 确认根目录中已存在挂载目标目录 `/usr/lib/modules/7.4.0-rc6` 和两个目标文件 `/usr/local/lib/cannon-std/load-gauge`、`/usr/local/lib/cannon-rng144/load`。启动补丁会将对应目录和脚本绑定到这些位置。需要使用这些脚本的 systemd 服务由现有 Arch 系统提供。

## 可选 USB 调频设置

将 usb-irq 以可执行权限安装到 `/usr/lib/cannon-146/usb-irq`，把 cannon-usb-irq.service 安装到 /etc/systemd/system 后启用。需要 util-linux 的 uclampset。脚本按设备名查找 USB 中断线程，只将该线程的最低利用率请求设为 0，保留实时调度策略和优先级。

实机亮屏、电脑端 USB 采集运行、播放停止时，USB 中断约每秒 1000 次。调整前后分别采样 30 秒和 16 秒，小核最高频率驻留占比从 53.8% 降至 0.3%。后台负载未固定。8 秒静音播放测试通过。该设置已在线验证，尚未再次重启验证。
