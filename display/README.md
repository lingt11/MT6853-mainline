# Cannon 内屏接管

内屏由主线 `CONFIG_DRM_MEDIATEK`（`mediatek-drm`）直接接管，不再使用 SimpleDRM 和 `cannon_display.ko`。

- 内核改动在 `kernel/cannon.patch`：mmsys 路由与 mutex、`clk-mt6853-mm` 门控时钟、OVL/OVL_2L/RDMA、DSI（MT6853 VM-command 与 quirks）、MIPI D-PHY `phy-mtk-mipi-dsi-mt6853`、`panel-j22-43-03-0b-vdo` 面板驱动、MT6853 SMI common/LARB、M4U IOMMU、DIS 电源域以及 `pinctrl-mt6853`。
- 板级 DTS 见 `kernel/cannon-linux-v27.dts`：mmsys/mutex/ovl/rdma/mipi_tx/dsi/panel/disp_pwm、`smi_common`/`larb0`/`larb1`/`iommu0`、`pio`、`disp_pm`（含 `DISP_SEL` 与 SMI 时钟）及显示节点 `iommus`/`power-domains`。
- 配置见 `kernel/cannon.config`：`CONFIG_DRM_MEDIATEK=y`、`CONFIG_DRM_PANEL_J22_43_03_0B_VDO=y`、`CONFIG_PHY_MTK_MIPI_DSI=y`、`CONFIG_COMMON_CLK_MT6853_MMSYS=y`、`CONFIG_PINCTRL_MT6853=y`、`CONFIG_MTK_IOMMU=y`、`CONFIG_MTK_SMI=y`、`CONFIG_DRM_SIMPLEDRM` 关闭、`CONFIG_DRM_FBDEV_EMULATION=y`。
- 用户态配套：`backlight/cannon_bl.c` 额外导出 `cannon_lm36273_bias_conf()` / `cannon_lm36273_bias_enable()`；`rtc/cannon_rtc.c` 增加 `reboot bootloader` 的 RTC_PDN1 fastboot 标记。

## 真机验证

在 v27 基线的本地构建上刷入，启动后 `mediatek-drm` 绑定 OVL/OVL_2L/RDMA/DSI，`/dev/dri/card0` 为 `mediatek-drm`，`/proc/fb` 为 `mediatekdrmfb`，connector `DSI-1` 为 1080×2340 enabled，deniald 正常提交并进入桌面。电源键灭屏（DPMS off）后再唤醒，桌面可正常恢复。

实现要点：

- DSI 链路固定 1200 Mbps（对应 vendor 面板参数 `pll_clk = 600`），避免按像素时钟推导的 1107 Mbps 导致水平消隐不足。
- MT6853 VM-command 路径：视频模式下通过 `DSI_VM_CMD_CON`/`DSI_VM_CMD_DATA*` 发送命令，清除 `VM_CMD_DONE` 后触发 `VM_CMD_START`，等待完成位回到 0 再清 `VM_CMD_START`（与 vendor host-transfer/GCE2 顺序一致）。
- 面板首次启动由驱动自行初始化（不再依赖 LK）：`prepare` 配置并开启 LM36273 bias、执行 reset 时序，`enable` 发送面板 DCS 初始化（`0xFF 0x10` 等 >=0xB0 命令用 `mipi_dsi_generic_write`，其余用 DCS write）；灭屏 `unprepare` 发送 sleep-in 并关闭 bias，唤醒重新走同一初始化路径。
- 面板 ESD 检测：每 5 秒通过 `mipi_dsi_dcs_read` 读 DCS `0x0A`，期望 `0x9C`；读到异常（如注入 sleep-in 后为 `0x0C`）时自动执行 power-off、bias/reset 与 DCS 初始化恢复。
- SMI/IOMMU：MT6853 SMI common + LARB0/LARB1、`mediatek,mt6853-m4u`；显示缓冲通过 IOMMU IOVA 访问，不再依赖物理连续 CMA。
- 电源域：`disp_pm` 提供 MT6853 DIS 域（5 步 vendor bus-protect 掩码）；power-domain 节点必须列出 `DISP_SEL`、`SMI_INFRA`、`SMI_COMMON`、`SMI_GALS`、`SMI_IOMMU` 时钟，否则 SMI 设备 runtime suspend 会关闭显示总线时钟导致黑屏。
- pinctrl：vendor `pinctrl-mt6853` 适配主线 paris API，提供 212 个 GPIO；面板 reset/bias 引脚（GPIO86/137/138）在 DTS 中设置为 GPIO 功能。
- PHY 在 lane 控制上清 `SW_CTL_EN` 并配置 `LPTX_PRE_OE`，与 vendor `exit_ulps` 的顺序一致。
- 软件重启到 fastboot：`mtk_wdt` 在 reboot_notifier 中写 `WDT_NONRST_REG2` bit2，`cannon_rtc` 写 MT6359P `RTC_PDN1` bit13 并触发 `WRTGR(0x5c2)`；`reboot bootloader` 可自动进入 fastboot。

## 已知限制

- ESD 读回在检查时会短暂切换 DSI 到命令模式再恢复视频输出（每 5 秒一次），异常时执行完整面板重置初始化。已验证视频模式 VM-command FIFO 路径不支持可靠的读回（直接读返回旧 RX 值，等待忙/LPRX 会超时或扰动视频，vendor 的 ESD 读路径同样会停 VDO），因此保留 vendor 等价的停视频读取路径。
- 启动早期 mtk-drm 接管前，LK framebuffer 的旧 larb0 扫描会在 0.235s 左右产生约 10 条 IOMMU fault；不影响显示，安全地从根上消除需要更早停 LK 显示或预映射旧 IOVA，暂未处理。
- `pinctrl-mt6853` 的 `output-high`/`output-low` 经 `PIN_CONFIG_LEVEL` 已可工作；未实现 vendor 的 race-free/EH 等高级 pinconf 特性。
- GPU 频率使用完整 390–950 MHz OPP 表与 simple_ondemand 调频；950 MHz 下 2 分钟 GLES 压力测试稳定。`cannon_bind` 会关闭默认的运行时自动断电（`pd_off=false`）以避免空闲后重新上电卡死，并保留上电前复位与 `HW_ISSUE_TTRX_3076` GPU fault reset。

## 旧文件

`cannon_display.c`（注册 simple-framebuffer 给 simpledrm）和 `cannon_scan.c`（只读寄存器诊断）保留作历史/诊断用途，不再加载。`kms.py`、`show.py` 中的 fb 名称和 KMS 节点已更新为 `mediatekdrmfb` / `card0`。
