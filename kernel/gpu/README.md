# Cannon GPU 运行时电源管理

GPU 固定节点从 mfg-pd 同时取得时钟和电源域。先由 cannon_power 完成上电，再由 cannon_bind 注册 MFG 时钟和电源域，随后 Panfrost 完成探测。设备树与两个模块须配套更新。

在 MT6853 的 GPU OPP 表中，仅给 390 MHz 的节点添加 `opp-suspend`。Panfrost 运行时挂起通过 devfreq 回到最低档。保持 simple_ondemand 和原有 390–950 MHz 调频范围。

`cannon_bind` 默认开启 `pd_off`。总线空闲时按需关闭 GPU 电源域，持续空闲时释放时钟和供电。

在最终设备树中保留 `opp-suspend`，按[内核构建说明](../)更新内嵌设备树。
