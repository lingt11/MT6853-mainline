# OV8856 OFILM 独立子设备

常规采集使用[四摄驱动](../)。本模块默认不接入整机媒体图，不可与四摄驱动同时控制同一传感器。

## 接入条件

- 根节点兼容 `xiaomi,cannon`，传感器兼容 `xiaomi,cannon-ov8856-ofilm`，I²C 地址为 `0x36`。确认 Bayer 排列后才可声明 `xiaomi,verified-bayer-order = "bggr"`。
- 提供实际的 `dovdd-supply`、`avdd-supply`、`dvdd-supply`、独占低有效 `reset-gpios` 和 24 MHz 的 `xclk`。禁止独立切换共享供电。
- CSI-2 D-PHY 两端须互相引用，按板级接线配置时钟和数据通道，链路频率为 360 MHz。接收端通过 `get_fwnode_pad` 匹配输入端口。

先建好媒体管线、接收路由和采集缓冲区，再启流。休眠前停止采集。禁止动态卸载模块或解绑父控制器。无法确认停流时应关机并彻底断电，避免重绑或休眠。
