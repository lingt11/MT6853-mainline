# Cannon 红外发射

原厂设备树的 irtx_pwm 使用 PWM2，输出不反相，默认将 GPIO139 拉低。这里用 Linux gpio-ir-tx 直接驱动同一引脚，rc-core 提供 LIRC 发送接口。仅支持发送。内核软件生成载波，发送期间会暂时关闭执行核的本地中断，避免持续发送长序列。

按 kernel/cannon.config 构建内核及模块，再从仓库根目录执行

```sh
make -C "$KDIR" ARCH=arm64 LLVM=1 M="$PWD/ir" modules
```

若现有内核没有编入 RC_CORE，可以使用 `KDIR=/path/to/built-linux ir/build-extra.sh /tmp/cannon-ir` 从同一源码树构建整组外置模块。不要与其他构建的 RC 模块混装。

将内核自己的 rc-core、gpio-ir-tx 和七个协议模块连同 cannon-ir.ko 安装到匹配的 Arch 模块树，运行 depmod。将 cannon-ir.conf 安装为 /etc/modules-load.d/cannon-ir.conf。覆盖层要求 pinctrl@10005000 的 phandle 为 0x1e，不匹配时拒绝加载。如改用静态设备树，在根节点声明 compatible 为 gpio-ir-tx 的 ir-transmitter，使用 gpios = <&pio 139 0>，并从加载列表移除 cannon-ir。

用 root 执行 `ir-ctl -d /dev/lirc0 --features` 可查看能力。原始文件每行使用 pulse 或 space 加微秒数。仅使用已知设备的遥控码，避免持续点亮发射管。

真机已确认 GPIO 占用、短脉冲提交、发送后低电平及协议模块加载。光学载波精度、有效距离及家电响应仍需外部接收端确认。
