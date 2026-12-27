# Cannon MT6359 电量计

先用相同内核和配置构建 kernel/wifi/pmic 中的 cannon_battery。构建外置扩展时使用该驱动导出的符号版本。在仓库根目录执行

```sh
make -C "$KDIR" ARCH=arm64 LLVM=1 M="$PWD/kernel/gauge" \
  KBUILD_EXTRA_SYMBOLS="$PWD/kernel/wifi/pmic/Module.symvers" modules
```

重新构建并替换同一组 cannon_battery 与 cannon_gauge 模块。先加载 cannon_battery 和 cannon_charge，再加载 cannon_gauge，最后启动 UPower 和 Android。扩展只观察电池，不调整充电策略。

## 算法与限制

- 首次加载按温度、电压、电流和内阻估算剩余电量，之后使用硬件库仑计更新。
- current_avg 是相邻成功采样间的平均电流，充电为正。charge_now 和 charge_counter 都是估计剩余电量。充电器报告 Full 时校准到满电。超过 10 A 等效变化的跳变被丢弃。
- 尚未学习老化容量。charge_full 暂用设计值。

可在加载时通过只读参数 full_uah 指定独立测得的满充容量，单位为微安时，范围 1000000 至 5000000。未提供时按设计容量 5000000 计算。此参数同时用于剩余电量初值、满电校准和百分比换算，设计容量保持不变。没有可靠完整周期测量时请保持默认值。

## Arch 正常重启

将匹配当前内核的 cannon_gauge.ko 和校验清单一起更新到持久模块目录和对应的 gauge.sha256。将 userspace/arch/load-gauge 安装为 /usr/local/lib/cannon-std/load-gauge，将 userspace/arch/save-gauge 安装为 /usr/local/lib/cannon-std/save-gauge，将 userspace/arch/gauge-save.conf 安装为 /etc/systemd/system/cannon-gauge.service.d/save.conf，然后执行 systemctl daemon-reload。原加载顺序不变。

关机时保存电量计状态。下次启动时，驱动仅使用时间和容量匹配的有效记录，否则按开路电压估算。断电期间的耗电无法精确补偿。
