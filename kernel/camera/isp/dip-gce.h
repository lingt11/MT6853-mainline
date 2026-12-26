// SPDX-License-Identifier: GPL-2.0-only
#include <linux/completion.h>
#include <linux/mailbox_controller.h>
#include <linux/mailbox/mtk-cmdq-mailbox.h>
#include <linux/soc/mediatek/mtk-cmdq.h>

struct dip_queue {
	struct completion done;
	int status;
};
