obj-m += cannon-sensor-bus.o i2c-algo-bit.o i2c-gpio.o

$(obj)/cannon-sensor-bus.o: $(obj)/probe-blob.h
targets += probe-blob.h probe.dtbo
quiet_cmd_camblob = CAMBLOB $@
      cmd_camblob = ( tmp=$$(mktemp -d "$@.XXXXXX") && \
        trap 'rm -rf -- "$$tmp"' EXIT && \
        trap 'exit 1' HUP INT TERM && \
        xxd -i -n cam_blob "$<" > "$$tmp/raw" && \
        sed 's@unsigned char cam_blob\[\]@static const unsigned char cam_blob[] __aligned(8)@' "$$tmp/raw" > "$$tmp/out" && \
        mv -fT -- "$$tmp/out" "$@" )
$(obj)/probe-blob.h: $(obj)/probe.dtbo FORCE
	$(call if_changed,camblob)
quiet_cmd_camtree = CAMDT $@
      cmd_camtree = ( tmp=$$(mktemp -d "$@.XXXXXX") && \
        trap 'rm -rf -- "$$tmp"' EXIT && \
        trap 'exit 1' HUP INT TERM && \
        $(objtree)/scripts/dtc/dtc -q -I dts -O dtb -o "$$tmp/out" "$<" && \
        mv -fT -- "$$tmp/out" "$@" )
$(obj)/probe.dtbo: $(src)/probe.dts FORCE
	$(call if_changed,camtree)
ccflags-y += -DCONFIG_IIO_MODULE=1 -DCONFIG_IIO_BUFFER=1 -DCONFIG_IIO_TRIGGER=1
obj-m += industrialio.o industrialio-triggered-buffer.o kfifo_buf.o ak8975.o stk3310.o
industrialio-y := industrialio-core.o industrialio-event.o inkern.o industrialio-buffer.o industrialio-trigger.o
ccflags-y += -DCONFIG_IIO_CONSUMERS_PER_TRIGGER=2
obj-m += bmi270_core.o cannon-imu.o
ifeq ($(CONFIG_SPI_MT65XX),y)
obj-m += cannon-bmi220.o cannon-i2c1.o cannon-hw-bus.o
$(obj)/cannon-hw-bus.o: $(obj)/hardware-blob.h
targets += hardware-blob.h hardware.dtbo
$(obj)/hardware-blob.h: $(obj)/hardware.dtbo FORCE
	$(call if_changed,camblob)
$(obj)/hardware.dtbo: $(src)/hardware.dts FORCE
	$(call if_changed,camtree)
endif
