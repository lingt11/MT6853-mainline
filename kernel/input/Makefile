obj-m += cannon_touch.o cannon_keys.o
ccflags-y += -I$(srctree)/drivers/pinctrl/mediatek

ccflags-y += -I$(obj)
targets += focaltech_fw.inc
quiet_cmd_cannonfw = FW      $@
      cmd_cannonfw = xxd -i -n focaltech_fw $< > $@.tmp && mv -f $@.tmp $@
$(obj)/focaltech_fw.inc: $(src)/focaltech_ts_fw_xinli.bin FORCE
	$(call if_changed,cannonfw)
$(obj)/cannon_touch.o: $(obj)/focaltech_fw.inc
