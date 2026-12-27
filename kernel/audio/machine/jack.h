// SPDX-License-Identifier: GPL-2.0-only
/* MT6359P mode 4, EINT0, internal resistor. No mic bias or ADC changes. */
#include <linux/regmap.h>
#include <linux/notifier.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include "mt6359.h"

static bool jack_detect = true;
module_param(jack_detect, bool, 0444);
MODULE_PARM_DESC(jack_detect, "Enable Cannon headphone detection");

struct jack_field {
	u16 reg, mask, value;
};

/* Last step arms the inverter. Preserve unrelated codec fields throughout. */
static const struct jack_field jack_setup[] = {
	{ RG_EINT0EN_ADDR, RG_EINT0EN_MASK_SFT, RG_EINT0EN_MASK_SFT },
	{ RG_ACCDETSPARE_ADDR, BIT(8) | 3, BIT(8) | 3 },
	{ RG_NCP_PDDIS_EN_ADDR, RG_NCP_PDDIS_EN_MASK_SFT, RG_NCP_PDDIS_EN_MASK_SFT },
	{ RG_EINT0CONFIGACCDET_ADDR, RG_EINT0CONFIGACCDET_MASK_SFT, 0 },
	{ ACCDET_EINT_CMPMEN_PWM_THRESH_ADDR, 0x77, 0x41 },
	{ ACCDET_EINT_DEBOUNCE0_ADDR, 0xffff, 0x5335 },
	{ ACCDET_EINT_INVERTER_DEBOUNCE_ADDR, 0xf, 0xe },
	{ ACCDET_DA_STABLE_ADDR, 0x27, 0x27 },
	{ ACCDET_EINT_M_PLUG_IN_NUM_ADDR, ACCDET_EINT_M_PLUG_IN_NUM_MASK_SFT, BIT(12) },
	{ ACCDET_HWMODE_EN_ADDR, 0x107, 0x100 },
	{ ACCDET_EINT_M_DETECT_EN_ADDR, ACCDET_EINT_M_DETECT_EN_MASK_SFT, 0 },
	{ ACCDET_CMP_PWM_EN_ADDR, 0x67, 0x67 },
	{ ACCDET_EINT0_INVERTER_SW_EN_ADDR, ACCDET_EINT0_INVERTER_SW_EN_MASK_SFT,
	  ACCDET_EINT0_INVERTER_SW_EN_MASK_SFT },
};

extern int cannon_accdet_notify(struct notifier_block *nb, bool add);
static bool jack_irq;
static unsigned long jack_events, jack_polls;
module_param(jack_irq, bool, 0444);
module_param(jack_events, ulong, 0444);
module_param(jack_polls, ulong, 0444);

struct cannon_hp {
	struct mutex lock;
	struct notifier_block nb;
	typeof(&cannon_accdet_notify) notify;
	bool enabled, unmasked;
	struct delayed_work poll;
	struct snd_jack *jack;
	struct regmap *map;
	unsigned int saved[ARRAY_SIZE(jack_setup)];
	unsigned int n;
	int last;
	bool present;
};

static void hp_restore(struct cannon_hp *hp)
{
	while (hp->n) {
		const struct jack_field *f = &jack_setup[--hp->n];

		regmap_update_bits(hp->map, f->reg, f->mask, hp->saved[hp->n]);
	}
}

static int hp_change(struct cannon_hp *hp, bool in)
{
	const struct jack_field *f;
	int ret;
	/* Switch inverter, CEN stable, ESD and CONFIGACCDET in sequence. */
	const unsigned int order[] = { ARRAY_SIZE(jack_setup) - 1, 7, 1, 3 };
	const u16 mask[] = { ACCDET_EINT0_INVERTER_SW_EN_MASK_SFT,
			     ACCDET_EINT0_CEN_STABLE_MASK_SFT, BIT(8),
			     RG_EINT0CONFIGACCDET_MASK_SFT };

	for (int i = 0; i < ARRAY_SIZE(order); i++) {
		int j = in ? i : ARRAY_SIZE(order) - i - 1;

		f = &jack_setup[order[j]];
		ret = regmap_update_bits(hp->map, f->reg, mask[j],
					 in ? ~f->value : f->value);
		if (ret)
			return ret;
	}
	return 0;
}

/* Caller serializes the ACCDET clear pulse against the watchdog. */
static int hp_ack(struct cannon_hp *hp)
{
	unsigned int irq;
	unsigned int clear = ACCDET_EINT0_IRQ_CLR_MASK_SFT;
	int ret;

	ret = regmap_read(hp->map, ACCDET_IRQ_ADDR, &irq);
	if (ret)
		return ret;
	if (irq & ACCDET_EINT0_IRQ_MASK_SFT) {
		ret = regmap_update_bits(hp->map, ACCDET_IRQ_ADDR, clear, clear);
		if (ret)
			return ret;
		usleep_range(200, 300);
	}
	if (irq & (ACCDET_EINT0_IRQ_MASK_SFT | clear)) {
		ret = regmap_update_bits(hp->map, ACCDET_IRQ_ADDR, clear, 0);
		if (ret)
			return ret;
	}
	return regmap_write(hp->map, RG_INT_STATUS_ACCDET_EINT0_ADDR,
			    RG_INT_STATUS_ACCDET_EINT0_MASK_SFT);
}

static int hp_event(struct notifier_block *nb, unsigned long top, void *data)
{
	struct cannon_hp *hp = container_of(nb, struct cannon_hp, nb);
	unsigned int status;

	if (!top) {
		WRITE_ONCE(jack_irq, false);
		mod_delayed_work(system_freezable_wq, &hp->poll, 0);
		return NOTIFY_OK;
	}
	mutex_lock(&hp->lock);
	if (regmap_read(hp->map, RG_INT_STATUS_ACCDET_EINT0_ADDR, &status) ||
	    !(status & RG_INT_STATUS_ACCDET_EINT0_MASK_SFT)) {
		mutex_unlock(&hp->lock);
		return NOTIFY_DONE;
	}
	jack_events++;
	if (hp_ack(hp))
		WRITE_ONCE(jack_irq, false);
	mod_delayed_work(system_freezable_wq, &hp->poll, 0);
	mutex_unlock(&hp->lock);
	return NOTIFY_OK;
}

static void hp_poll(struct work_struct *work)
{
	struct cannon_hp *hp = container_of(to_delayed_work(work), struct cannon_hp, poll);
	unsigned int v, irq, delay = 250;
	int state;

	mutex_lock(&hp->lock);
	jack_polls++;
	if (regmap_read(hp->map, ACCDET_EINT0_MEM_IN_ADDR, &v) ||
	    regmap_read(hp->map, ACCDET_IRQ_ADDR, &irq))
		goto again;
	if ((irq & (ACCDET_EINT0_IRQ_MASK_SFT | ACCDET_EINT0_IRQ_CLR_MASK_SFT)) &&
	    hp_ack(hp))
		goto again;

	state = (v >> ACCDET_EINT0_MEM_IN_SFT) & ACCDET_EINT0_MEM_IN_MASK;
	if (state != hp->last) {
		hp->last = state;
		delay = 50;
		goto again;
	}
	if (state != 0 && state != 3)
		goto again;
	if (hp->present != (state == 0)) {
		if (hp_change(hp, state == 0))
			goto again;
		hp->present = state == 0;
		snd_jack_report(hp->jack, hp->present ? SND_JACK_HEADPHONE : 0);
	}
	if (READ_ONCE(jack_irq))
		delay = 2000;
again:
	queue_delayed_work(system_freezable_wq, &hp->poll, msecs_to_jiffies(delay));
	mutex_unlock(&hp->lock);
}

static void hp_disable_irq(struct cannon_hp *hp)
{
	if (!hp->notify)
		return;
	if (hp->enabled)
		regmap_write(hp->map, MT6359_AUD_TOP_INT_CON0_CLR, BIT(6));
	if (hp->unmasked)
		regmap_write(hp->map, MT6359_AUD_TOP_INT_MASK_CON0_SET, BIT(6));
	hp->notify(&hp->nb, false);
	symbol_put(cannon_accdet_notify);
	hp->notify = NULL;
	hp->enabled = hp->unmasked = false;
	WRITE_ONCE(jack_irq, false);
}

static void hp_enable_irq(struct cannon_hp *hp)
{
	unsigned int mask, ctrl;

	if (regmap_read(hp->map, MT6359_AUD_TOP_INT_CON0, &ctrl) ||
	    regmap_read(hp->map, MT6359_AUD_TOP_INT_MASK_CON0, &mask) ||
	    hp_ack(hp))
		return;
	hp->nb.notifier_call = hp_event;
	hp->notify = symbol_get(cannon_accdet_notify);
	if (!hp->notify)
		return;
	WRITE_ONCE(jack_irq, true);
	if (hp->notify(&hp->nb, true)) {
		WRITE_ONCE(jack_irq, false);
		symbol_put(cannon_accdet_notify);
		hp->notify = NULL;
		return;
	}
	if (!(ctrl & BIT(6))) {
		hp->enabled = true;
		if (regmap_write(hp->map, MT6359_AUD_TOP_INT_CON0_SET, BIT(6)))
			goto fail;
	}
	if (mask & BIT(6)) {
		hp->unmasked = true;
		if (regmap_write(hp->map, MT6359_AUD_TOP_INT_MASK_CON0_CLR, BIT(6)))
			goto fail;
	}
	if (regmap_read(hp->map, MT6359_AUD_TOP_INT_CON0, &ctrl) ||
	    regmap_read(hp->map, MT6359_AUD_TOP_INT_MASK_CON0, &mask) ||
	    !(ctrl & BIT(6)) || (mask & BIT(6)))
		goto fail;
	return;
fail:
	hp_disable_irq(hp);
}

static void hp_start(struct snd_soc_pcm_runtime *rtd);
static void hp_stop(struct snd_soc_pcm_runtime *rtd);
