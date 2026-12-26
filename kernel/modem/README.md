# Cannon 基带启动交接

## 内核接口

主线内核使用内嵌设备树。原始 LK 设备树仅在 arm64 早期内存导入时可用，随后清零。通过该阶段的 cannon_md_info 读取专用标签区，核对当次启动的基带记录。用 `journalctl -kb -g cannon-md` 查看摘要。

内核仅解析 LK 交接记录，无法从记录判断基带运行状态、镜像认证结果或 SIM 注册状态。

解析依据为 AOSP-on-Cannon/kernel_xiaomi_cannon 提交 575094594b964272449ad3f33b56359f574426ce 中的 drivers/misc/mediatek/ccci_util/ccci_util_lib_fo.c。/chosen 的 ccci,modem_info_v2 是小端结构，reserved-memory 的 reg 使用设备树大端编码。

| 类型 | 起始地址 | 大小 | 处理 |
| --- | --- | --- | --- |
| ccci_tag_mem | 0xbff60000 | 0x10000 | 只读取声明长度，限制 4096 字节，用后清零临时副本 |
| ap_md_nc_smem | 0x8e000000 | 0x300000 | 仅匹配描述 |
| ap_md_c_smem | 0x88000000 | 0x4960000 | 仅匹配描述 |

仅适用于上述布局，三块均须由 LK 声明 no-map 且不与内核普通 RAM 重叠。检查失败不影响其他硬件启动。驱动未操作基带供电、复位、寄存器、射频或共享缓冲。

## 后续依赖

- 按原厂 MT6853 eccci 平台定义核对 CCIF 通道、时钟、中断、复位与 MD1 启动状态。原厂 mddriver 的 mdhif_type 为 0x06。
- 核对 nc_smem_info_ext 和 md1_bank4_cache_layout 的每个子区边界、对齐和归属，再为控制面提供有界的布局描述。
- 实现 CCCI 握手和状态管理后再接入 DPMAIF 与 Linux WWAN。现有内核尚未启用 CONFIG_WWAN，不能直接用 PCIe t7xx 驱动接管片上基带。

## MT6297 子区检查

内核仅在上述交接检查通过后生成 root 只读的 `/proc/cannon_md_layout`。每行依次为十进制区域编号、十六进制 AP 偏移、MD 偏移及长度。缓存区按原厂 get_md_cache_region_info 的有效偏移显示，两列均取 md_offset。长度为零的项不占用空间。未发布物理指针或共享区数据。

表头 errors 位 0 至 5 分别表示表长或数量异常、未知编号、越界、未按四字节对齐、重复编号、同表内重叠。零值仅代表这张 LK 表的检查通过。

LK 声明的 SECURITY_SMEM 与 MT6297 静态布局推算的 CCISM_MCU 和 CCISM_MCU_EXP 存在交叉。在确定实际区域所有权之前，不应清零共享区或写入队列。
