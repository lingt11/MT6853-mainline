obj-m := gnss.o cannon_wmt_gnss.o
gnss-y := gnss_core_vendorbuild.o
ccflags-y += -DMTK_WCN_WMT_STP_EXP_SYMBOL_ABSTRACT=1 -DWMT_IDC_SUPPORT=0
conn := $(VENDOR_SRC)/drivers/misc/mediatek/connectivity/common
wmt := $(conn)/common_main
ccflags-y += -I$(wmt)/include -I$(wmt)/linux/include -I$(wmt)/core/include
ccflags-y += -I$(wmt)/linux/pri/include -I$(wmt)/platform/include -I$(conn)/include
ccflags-y += -I$(VENDOR_SRC)/drivers/misc/mediatek/include/mt-plat
