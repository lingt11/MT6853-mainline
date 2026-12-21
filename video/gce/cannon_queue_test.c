// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/dma-mapping.h>
#include <linux/mailbox_controller.h>
#include <linux/mailbox/mtk-cmdq-mailbox.h>
#include <linux/soc/mediatek/mtk-cmdq.h>

static DECLARE_COMPLETION(done);
static int result;
static unsigned int passed;
module_param(passed, uint, 0444);

static void complete_job(struct mbox_client *cl, void *data)
{
	struct cmdq_cb_data *cb = data;

	result = cb->sta;
	complete(&done);
}

static int run_one(struct device *dev, int index)
{
	struct cmdq_client *cl;
	struct cmdq_pkt pkt = {};
	struct device *dma;
	int ret;

	cl = cmdq_mbox_create(dev, index);
	if (IS_ERR(cl))
		return PTR_ERR(cl);
	dma = cl->chan->mbox->dev;
	ret = pm_runtime_resume_and_get(dma);
	if (ret < 0) {
		cmdq_mbox_destroy(cl);
		return ret;
	}
	cl->client.rx_callback = complete_job;
	reinit_completion(&done);
	ret = cmdq_pkt_create(cl, &pkt, PAGE_SIZE);
	if (ret)
		goto out;
	dma_sync_single_for_cpu(dma, pkt.pa_base, pkt.buf_size, DMA_TO_DEVICE);
	ret = cmdq_pkt_eoc(&pkt);
	if (!ret)
		ret = cmdq_pkt_jump_rel(&pkt, CMDQ_INST_SIZE,
					pkt.priv.shift_pa);
	if (!ret) {
		dma_sync_single_for_device(dma, pkt.pa_base, pkt.buf_size,
					   DMA_TO_DEVICE);
		ret = mbox_send_message(cl->chan, &pkt);
		if (ret >= 0) {
			mbox_client_txdone(cl->chan, 0);
			ret = wait_for_completion_timeout(&done, HZ) ?
				      result :
				      -ETIMEDOUT;
		}
	}
	if (ret == -ETIMEDOUT)
		mbox_flush(cl->chan, 10000);
	mbox_free_channel(cl->chan);
	cmdq_pkt_destroy(cl, &pkt);
	kfree(cl);
	pm_runtime_put_sync_suspend(dma);
	return ret;
out:
	pm_runtime_put_sync_suspend(dma);
	cmdq_mbox_destroy(cl);
	return ret;
}

static int test_probe(struct platform_device *pdev)
{
	int i, ret;

	for (i = 0; i < 2; i++) {
		ret = run_one(&pdev->dev, i);
		dev_info(&pdev->dev, "GCE channel %d completion=%d\n",
			 i ? 12 : 7, ret);
		if (ret)
			return ret;
		passed |= BIT(i);
	}
	return 0;
}

static const struct of_device_id test_ids[] = {
	{ .compatible = "xiaomi,cannon-gce-test" },
	{}
};
static struct platform_driver test_driver = {
	.probe = test_probe,
	.driver = { .name = "cannon-queue-test", .of_match_table = test_ids },
};
module_platform_driver(test_driver);
MODULE_DESCRIPTION("Cannon GCE completion-only test");
MODULE_LICENSE("GPL");
