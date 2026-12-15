# Cannon 蓝牙 HCI

- `stp_chrdev_bt.c`：MTK STP Bluetooth HCI 字符设备驱动，导出 `hci0`。
- `cannon-bluetooth`：等待 WMT/STP 就绪，加载 HCI/BlueZ 模块，启动 system dbus 与 bluetoothd。
- 手机 rootfs 中模块位于 `/usr/local/lib/cannon-bt/`，由 `/usr/local/sbin/cannon-boot` 调用。
- 音频 A2DP 用户态见 `audio/` 与 `audio/README.md`。