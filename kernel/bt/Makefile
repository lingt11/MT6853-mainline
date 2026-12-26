obj-m := stp_chrdev_bt.o
VENDOR_SRC ?= $(src)/../../vendor12

ccflags-y += -DWMT_CREATE_NODE_DYNAMIC=1 -DMTK_BT_HCI=1 -DMTK_WCN_WMT_STP_EXP_SYMBOL_ABSTRACT=1 -DWMT_IDC_SUPPORT=0
ccflags-y += -I$(VENDOR_SRC)/drivers/misc/mediatek/connectivity/common/common_main/include
ccflags-y += -I$(VENDOR_SRC)/drivers/misc/mediatek/connectivity/common/common_main/linux/include
ccflags-y += -I$(VENDOR_SRC)/drivers/misc/mediatek/connectivity/common/common_main/core/include
ccflags-y += -I$(VENDOR_SRC)/drivers/misc/mediatek/connectivity/common/common_main/linux/pri/include
ccflags-y += -I$(VENDOR_SRC)/drivers/misc/mediatek/connectivity/common/common_main/platform/include
ccflags-y += -I$(VENDOR_SRC)/drivers/misc/mediatek/connectivity/common/include
ccflags-y += -I$(VENDOR_SRC)/drivers/misc/mediatek/include/mt-plat
