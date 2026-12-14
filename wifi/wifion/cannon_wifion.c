// SPDX-License-Identifier: GPL-2.0-only
/* Power on the WMT WIFI function so the registered wlan probe callback runs. */
#include <linux/module.h>

extern int mtk_wcn_wmt_func_on(unsigned int type);

static int __init wifion_init(void)
{
	int ret = mtk_wcn_wmt_func_on(3);

	pr_err("cannon-wifion: func_on(WIFI)=%d\n", ret);
	return 0;
}

static void __exit wifion_exit(void) {}
module_init(wifion_init);
module_exit(wifion_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("cannon wmt wifi func on");