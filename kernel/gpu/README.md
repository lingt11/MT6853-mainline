# Cannon GPU 运行时电源管理

在 MT6853 的 GPU OPP 表中，仅给 390 MHz 的节点添加 `opp-suspend`。Panfrost 运行时挂起通过 devfreq 回到最低档。保持 simple_ondemand 和原有 390–950 MHz 调频范围。

`cannon_bind` 默认启用 `pd_off`。Panfrost 空闲挂起后，驱动确认总线空闲、关闭 BG3D 时钟，按 5、3、2、1、0 的顺序关闭 MFG 电源域。MFG1 先隔离互连。每个域都等待 SRAM 应答并检查两组 SPM 状态。恢复时按相反顺序上电并解除隔离。

MFG 域关闭一秒后，驱动确认 GPU 处于 390 MHz、FHCTL 未接管 PLL，再切换到参考时钟，通过 Linux 时钟框架释放 MFGPLL 引用。只有 PLL 已实际断电、MT6359P 供电模式和最低档电压均匹配时，才依次关闭 VPROC1 和 VSRAM_MD。唤醒时先恢复 SRAM，再恢复 GPU 核心供电，核对电压并恢复 PLL 后才给 MFG 域上电。短暂空闲只关闭 MFG 域。

模块参数 `pll_released` 表示已释放驱动持有的 PLL 引用，`rails_off` 表示两路 PMIC 状态均确认关闭。`idle_cycles` 记录完成深度空闲关断的次数，`idle_fault` 表示已因异常停止进一步深度关断。

总线忙时取消本次断电。关断超时后尝试恢复并禁用后续自动关断。`/sys/module/cannon_bind/parameters/` 下的 `power_downs`、`power_ups` 和 `power_errors` 分别记录运行时关断、上电和异常次数，不含初始化阶段的电源循环。

构建时在最终设备树中保留此属性，并核对 linux,initrd-end 对应实际压缩 ramdisk。设备树由 arm64 的 head.S 内嵌，替换 DTB 后需重新汇编 head.o 并链接 Image。仓库 kernel/ 目录中的基础 DTB 与已集成视频节点的整机设备树用途不同。
