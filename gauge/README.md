# Cannon MT6359 电量计

先用相同内核和配置构建 wifi/pmic 中的 cannon_battery。构建外置扩展时使用该驱动导出的符号版本。在仓库根目录执行

```sh
make -C "$KDIR" ARCH=arm64 LLVM=1 M="$PWD/gauge" \
  KBUILD_EXTRA_SYMBOLS="$PWD/wifi/pmic/Module.symvers" modules
```

重新构建并替换同一组 cannon_battery 与 cannon_gauge 模块；旧 cannon_battery 不导出新的原子快照符号。先加载 cannon_battery 和 cannon_charge，再加载 cannon_gauge，最后启动 UPower 和 Android。扩展只观察电池，不调整充电策略。

## 算法与限制

- 首次加载使用原厂 battery0 的五档温度表。按温度和电压插值，用实时电流与内阻补偿端电压。表中电量按 50410 个 0.1 mAh 单位归一化，设计容量取 5000000 µAh。
- 每 15 秒由父驱动使用原有的 FGADC 锁存，在同一把锁和同一次锁存内读取电流及 CAR 低字 0xd16、高字 0xd18 后再释放。采用原厂 5 mΩ 和 CAR_TUNE_VALUE 100 对应的 85 nAh/计数，保留不足 1 µAh 的余数。
- current_avg 是相邻成功采样间的平均电流，充电为正。charge_now 和 charge_counter 都是估计剩余电量。充电器报告 Full 时校准到满电。超过 10 A 等效变化的跳变被丢弃。
- 尚未学习老化容量。charge_full 暂用设计值。长期误差、放电和低温表现需完整周期实测。

可在加载时通过只读参数 full_uah 指定已经实测的满充容量，单位为微安时，范围 1000000 至 5000000。未提供时按设计容量 5000000 计算。此参数同时用于剩余电量初值、满电校准和百分比换算，设计容量保持不变。没有可靠完整周期测量时请保持默认值。

## Arch 正常重启

将匹配当前内核的 cannon_gauge.ko 和校验清单一起更新到持久模块目录和对应的 gauge.sha256。将 arch/load-gauge 安装到启动时绑定的加载脚本源路径，将 arch/save-gauge 安装为 /usr/local/lib/cannon-std/save-gauge，将 arch/gauge-save.conf 安装为 /etc/systemd/system/cannon-gauge.service.d/save.conf，然后执行 systemctl daemon-reload。原加载顺序不变。

服务退出时从 root 只读的 snapshot 读取同一采样周期的剩余电量、CAR 和容量，连同启动标识及 RTC 秒数原子写入 /var/lib/cannon-gauge/last。采样超过 16 秒拒绝导出。下次加载只消费一次，要求不同启动、RTC 间隔 0 至 180 秒、容量匹配。无记录或读写失败时使用原 OCV 估算。

重启可能清零 CAR。驱动在启动后 60 秒内同时比较连续计数与从零开始的变化，若从零计算的变化更小且在 5 A 估算边界内，则采用从零计数。与 OCV 相差超过设计或配置容量 10% 时丢弃恢复值。此判断属于估算，无法补偿断电期间未计量的耗电。不会修改充电阈值。

可查看 /sys/module/cannon_gauge/parameters/ 下的 restored 和 counter_reset。后者表示本次采用了从零计数的分支。主机回归测试执行 python3 gauge/test-resume.py。
