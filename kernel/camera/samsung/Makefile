ccflags-y += -I$(srctree)/drivers/media/platform/cannon-camsv
obj-m += cannon-dual-overlay.o cannon-dual-id.o

$(obj)/cannon-dual-overlay.o: $(obj)/probe-blob.h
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
