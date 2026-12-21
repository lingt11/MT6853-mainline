#!/bin/bash
set -eu
k=$(realpath "$1")
cd "$(dirname "$0")"
"$k/scripts/dtc/dtc" -q -I dts -O dtb -o gce.dtbo gce.dtso
xxd -i gce.dtbo > gce_blob.h
cp "$k/drivers/soc/mediatek/mtk-cmdq-helper.c" cannon_cmdq.c
# Match MT6853 GCTL 0x70007 and 24 channels. Do not reset global events.
sed -e 's/mediatek,mt8186-gce/mediatek,mt6853-gce/' \
 -e '/static void cmdq_init(struct cmdq \*cmdq)/,/^}/ { /int i;/d; /for (i = 0; i <= CMDQ_MAX_EVENT; i++)/,+1d; }' \
 -e '/for_each_clear_bit(bit, &irq_status, cmdq->pdata->thread_nr)/,/pm_runtime_mark_last_busy/ { /spin_lock_irqsave(\&thread->chan->lock, flags);/i\		if (!thread->chan) continue;
 }' \
 "$k/drivers/mailbox/mtk-cmdq-mailbox.c" > cannon_gce.c
python3 - <<'PY'
from pathlib import Path
p=Path('cannon_gce.c')
s=p.read_text().replace('\n\tclk_bulk_unprepare(cmdq->pdata->gce_num, cmdq->clocks);','')
s=s.replace('static void cmdq_remove(','''static void unprepare_gce(void *data)
{
	struct cmdq *cmdq = data;

	clk_bulk_unprepare(cmdq->pdata->gce_num, cmdq->clocks);
}

static void cmdq_remove(''').replace('WARN_ON(clk_bulk_prepare(cmdq->pdata->gce_num, cmdq->clocks));','''err = clk_bulk_prepare(cmdq->pdata->gce_num, cmdq->clocks);
	if (err)
		return err;
	err = devm_add_action_or_reset(dev, unprepare_gce, cmdq);
	if (err)
		return err;''')
s=s.replace("struct cmdq *cmdq = platform_get_drvdata(pdev);", "")
p.write_text(s)
PY
