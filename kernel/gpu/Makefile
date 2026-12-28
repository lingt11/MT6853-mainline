obj-m += cannon_power.o cannon_bind.o

ccflags-y += -I$(obj)
targets += gpu.dtbo gpu.inc
quiet_cmd_cannongpu = GPU     $@
      cmd_cannongpu = $(objtree)/scripts/dtc/dtc -I dts -O dtb -o $@ $<
quiet_cmd_cannonblob = GPUINC  $@
      cmd_cannonblob = xxd -i -n gpu_dtbo $< > $@.tmp && sed '1s/^/static const __aligned(8) /' $@.tmp > $@ && rm -f $@.tmp
$(obj)/gpu.dtbo: $(src)/gpu.dtso FORCE
	$(call if_changed,cannongpu)
$(obj)/gpu.inc: $(obj)/gpu.dtbo FORCE
	$(call if_changed,cannonblob)
$(obj)/cannon_bind.o: $(obj)/gpu.inc
