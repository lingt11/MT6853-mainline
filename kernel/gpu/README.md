# Cannon GPU 运行时电源管理

在 MT6853 的 GPU OPP 表中，仅给 390 MHz 的节点添加 `opp-suspend`。Panfrost 运行时挂起通过 devfreq 回到最低档。保持 simple_ondemand 和原有 390–950 MHz 调频范围。

`cannon_bind` 默认启用 `pd_off`。Panfrost 空闲挂起后，驱动确认总线空闲、关闭 BG3D 时钟，按 5、3、2、1、0 的顺序关闭 MFG 电源域。MFG1 先隔离互连。每个域都等待 SRAM 应答并检查两组 SPM 状态。恢复时按相反顺序上电并解除隔离。MFGPLL 和外部供电保持原配置。

总线忙时取消本次断电。关断超时后尝试恢复并禁用后续自动关断。`/sys/module/cannon_bind/parameters/` 下的 `power_downs`、`power_ups` 和 `power_errors` 分别记录运行时关断、上电和异常次数，不含初始化阶段的电源循环。

构建时在最终设备树中保留此属性，并核对 linux,initrd-end 对应实际压缩 ramdisk。设备树由 arm64 的 head.S 内嵌，替换 DTB 后需重新汇编 head.o 并链接 Image。仓库 kernel/ 目录中的基础 DTB 与已集成视频节点的整机设备树用途不同。
