obj-m += cannon-ir.o
$(obj)/cannon-ir.o: $(obj)/ir-blob.h
targets += ir-blob.h ir.dtbo
quiet_cmd_irblob = IRBLOB $@
      cmd_irblob = ( tmp=$$(mktemp -d "$@.XXXXXX") && \
        trap 'rm -rf -- "$$tmp"' EXIT && \
        trap 'exit 1' HUP INT TERM && \
        xxd -i -n ir_blob "$<" > "$$tmp/raw" && \
        sed 's@unsigned char ir_blob\[\]@static const unsigned char ir_blob[] __aligned(8)@' "$$tmp/raw" > "$$tmp/out" && \
        mv -fT -- "$$tmp/out" "$@" )
$(obj)/ir-blob.h: $(obj)/ir.dtbo FORCE
	$(call if_changed,irblob)
quiet_cmd_irtree = IRDT $@
      cmd_irtree = ( tmp=$$(mktemp -d "$@.XXXXXX") && \
        trap 'rm -rf -- "$$tmp"' EXIT && \
        trap 'exit 1' HUP INT TERM && \
        $(objtree)/scripts/dtc/dtc -q -I dts -O dtb -o "$$tmp/out" "$<" && \
        mv -fT -- "$$tmp/out" "$@" )
$(obj)/ir.dtbo: $(src)/ir.dts FORCE
	$(call if_changed,irtree)
