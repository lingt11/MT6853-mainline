# Cannon 基带启动交接

## 已验证范围

主线内核使用内嵌设备树。原始 LK 设备树仅在 arm64 早期内存导入时可用，随后清零。通过该阶段的 cannon_md_info 读取专用标签区，核对当次启动的基带记录。用 `journalctl -kb -g cannon-md` 查看摘要。

本机实测为 `LK tags=20 bytes=2728 single=1 md1=1 nc=1 cache=1`。四个标志分别表示镜像记录数为一、第一条记录的 MD ID 为零且无错误并具有非零长度、非缓存共享区描述匹配、缓存共享区描述匹配。它们不能证明基带正在运行、镜像通过认证或 SIM 已注册。

解析依据为 AOSP-on-Cannon/kernel_xiaomi_cannon 提交 575094594b964272449ad3f33b56359f574426ce 中的 drivers/misc/mediatek/ccci_util/ccci_util_lib_fo.c。/chosen 的 ccci,modem_info_v2 是小端结构，reserved-memory 的 reg 使用设备树大端编码。

| 类型 | 起始地址 | 大小 | 处理 |
| --- | --- | --- | --- |
| ccci_tag_mem | 0xbff60000 | 0x10000 | 只读取声明长度，限制 4096 字节，用后清零临时副本 |
| ap_md_nc_smem | 0x8e000000 | 0x300000 | 仅匹配描述 |
| ap_md_c_smem | 0x88000000 | 0x4960000 | 仅匹配描述 |

仅适用于上述布局，三块均须由 LK 声明 no-map 且不与内核普通 RAM 重叠。检查失败不影响其他硬件启动。驱动未操作基带供电、复位、寄存器、射频或共享缓冲。

## 后续依赖

- 按原厂 MT6853 eccci 平台定义核对 CCIF 通道、时钟、中断、复位与 MD1 启动状态。原厂 mddriver 的 mdhif_type 为 0x06。
- 验证 nc_smem_info_ext 和 md1_bank4_cache_layout 的每个子区边界、对齐和归属，再为控制面提供有界的布局描述。
- 实现 CCCI 握手和状态管理后再接入 DPMAIF 与 Linux WWAN。现有内核尚未启用 CONFIG_WWAN，不能直接用 PCIe t7xx 驱动接管片上基带。
