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

## MT6297 子区检查

内核仅在上述交接检查通过后生成 root 只读的 `/proc/cannon_md_layout`。每行依次为十进制区域编号、十六进制 AP 偏移、MD 偏移及长度。缓存区按原厂 get_md_cache_region_info 的有效偏移显示，两列均取 md_offset。长度为零的项不占用空间。未发布物理指针或共享区数据。

表头 errors 位 0 至 5 分别表示表长或数量异常、未知编号、越界、未按四字节对齐、重复编号、同表内重叠。零值仅代表这张 LK 表的检查通过。

在仓库根目录运行 `python3 modem/check-layout.py modem/cannon.layout` 复核本机记录，可在末尾追加本地 4.14 boot 路径比对驱动静态表。手机上以 root 运行脚本时可省略参数。检查到交叉或输入无效时返回非零。工具没有写入或授权操作，不能据此直接启动基带。

本机两张表分别有 4 和 5 项。按原厂 mt6853/ccci_config.h 的 MD_GENERATION=6297、CCCI_USE_DFD_OFFSET_0 和 ccci_modem.c 的排列方式推算，运行时数据候选偏移为 [0xbb800, 0xbc800)。本机 4.14.336 镜像匹配 18 个静态条目和结束标记。LK 非缓存条目 34 对应 mtk_ccci_common.h 的 SECURITY_SMEM，范围为 [0x100000, 0x200000)。推算的 CCISM_MCU 与它交叉 [0x100000, 0x18a400)，CCISM_MCU_EXP 与它交叉 [0x18a400, 0x1a8800)。

以上是两种描述的交叉，尚无原系统运行时证据表明它们同时使用同一段内存。核实原厂实际生效的布局和区域所有权前，不应照搬初始化清零、队列映射或握手写操作。不要自行平移队列。
