obj-m += cannon-sd.o
$(obj)/cannon-sd.o: $(obj)/sd-blob.h
targets += sd-blob.h sd.dtbo
quiet_cmd_sdblob = SDBLOB $@
      cmd_sdblob = ( tmp=$$(mktemp -d "$@.XXXXXX") && \
        trap 'rm -rf -- "$$tmp"' EXIT && \
        trap 'exit 1' HUP INT TERM && \
        xxd -i -n sd_blob "$<" > "$$tmp/raw" && \
        sed 's@unsigned char sd_blob\[\]@static const unsigned char sd_blob[] __aligned(8)@' "$$tmp/raw" > "$$tmp/out" && \
        mv -fT -- "$$tmp/out" "$@" )
$(obj)/sd-blob.h: $(obj)/sd.dtbo FORCE
	$(call if_changed,sdblob)
quiet_cmd_sdtree = SDDT $@
      cmd_sdtree = ( tmp=$$(mktemp -d "$@.XXXXXX") && \
        trap 'rm -rf -- "$$tmp"' EXIT && \
        trap 'exit 1' HUP INT TERM && \
        $(objtree)/scripts/dtc/dtc -q -I dts -O dtb -o "$$tmp/out" "$<" && \
        mv -fT -- "$$tmp/out" "$@" )
$(obj)/sd.dtbo: $(src)/sd.dts FORCE
	$(call if_changed,sdtree)
