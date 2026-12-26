// SPDX-License-Identifier: GPL-2.0-only
/* MT6359P mode 4, EINT0, internal resistor. No mic bias or ADC changes. */
#include <linux/regmap.h>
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

struct cannon_hp {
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

static void hp_poll(struct work_struct *work)
{
	struct cannon_hp *hp = container_of(to_delayed_work(work), struct cannon_hp, poll);
	unsigned int v, irq;
	int state;

	if (regmap_read(hp->map, ACCDET_EINT0_MEM_IN_ADDR, &v) ||
	    regmap_read(hp->map, ACCDET_IRQ_ADDR, &irq))
		goto again;
	if (irq & ACCDET_EINT0_IRQ_MASK_SFT) {
		unsigned int clear = ACCDET_EINT0_IRQ_CLR_MASK_SFT;

		if (regmap_update_bits(hp->map, ACCDET_IRQ_ADDR, clear, clear))
			goto again;
		usleep_range(200, 300);
		if (regmap_update_bits(hp->map, ACCDET_IRQ_ADDR, clear, 0))
			goto again;
		regmap_write(hp->map, RG_INT_STATUS_ACCDET_EINT0_ADDR,
			     RG_INT_STATUS_ACCDET_EINT0_MASK_SFT);
	}
	state = (v >> ACCDET_EINT0_MEM_IN_SFT) & ACCDET_EINT0_MEM_IN_MASK;
	/* Reject intermediate states. Two matching samples debounce contact bounce. */
	if (state == hp->last && (state == 0 || state == 3) &&
	    hp->present != (state == 0)) {
		if (!hp_change(hp, state == 0)) {
			hp->present = state == 0;
			snd_jack_report(hp->jack, hp->present ? SND_JACK_HEADPHONE : 0);
		}
	}
	hp->last = state;
again:
	queue_delayed_work(system_freezable_wq, &hp->poll, msecs_to_jiffies(250));
}

static void hp_start(struct snd_soc_pcm_runtime *rtd);
static void hp_stop(struct snd_soc_pcm_runtime *rtd);
