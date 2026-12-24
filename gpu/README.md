# Cannon GPU 空闲频率

在 MT6853 的 GPU OPP 表中，仅给 390 MHz 的节点添加 `opp-suspend`。Panfrost 运行时挂起通过 devfreq 回到最低档。保持 simple_ondemand 和原有 390–950 MHz 调频范围。未启用实验性的 pd_off，电源域的逻辑状态无法单独证明 MFG 硬件断电。

构建时在最终设备树中保留此属性，并核对 linux,initrd-end 对应实际压缩 ramdisk。设备树由 arm64 的 head.S 内嵌，替换 DTB 后需重新汇编 head.o 并链接 Image。仓库 kernel/ 目录中的基础 DTB 与已集成视频节点的整机设备树用途不同。

在桌面空闲时执行 `sh gpu/check-idle.sh`，脚本只读设备树和 sysfs。可用 `glmark2-es2-wayland --off-screen -s 800x600 -b build:duration=2` 短暂触发渲染后再次检查。持续动画或桌面刷新会阻止运行时挂起。
