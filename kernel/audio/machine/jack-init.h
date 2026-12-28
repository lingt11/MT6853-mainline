// SPDX-License-Identifier: GPL-2.0-only
#include <linux/mfd/mt6397/core.h>
static void hp_start(struct snd_soc_pcm_runtime *rtd)
{
	struct cannon_card_state *s = snd_soc_card_get_drvdata(rtd->card);
	struct cannon_hp *hp = &s->hp;
	struct device *codec = snd_soc_rtd_to_codec(rtd, 0)->component->dev;
	struct mt6397_chip *chip;
	unsigned int v;
	int ret;

	if (!jack_detect || rtd->card->num_aux_devs ||
	    !of_machine_is_compatible("xiaomi,cannon"))
		return;
	if (!codec->parent || !of_device_is_compatible(codec->parent->of_node,
						      "cannon,mt6359-audio"))
		return;
	chip = dev_get_drvdata(codec->parent);
	if (!chip)
		return;
	hp->map = chip->regmap;
	if (!hp->map || regmap_read(hp->map, ACCDET_SW_EN_ADDR, &v) || v)
		return;
	for (int i = 0; i < ARRAY_SIZE(jack_setup); i++) {
		const struct jack_field *f = &jack_setup[i];

		ret = regmap_read(hp->map, f->reg, &hp->saved[i]);
		if (ret)
			goto fail;
		hp->n++;
		ret = regmap_update_bits(hp->map, f->reg, f->mask, f->value);
		if (ret)
			goto fail;
	}
	ret = snd_jack_new(rtd->card->snd_card, "Headphone", SND_JACK_HEADPHONE,
			   &hp->jack, true, false);
	if (ret)
		goto fail;
	hp->last = -1;
	hp->present = false;
	mutex_init(&hp->lock);
	INIT_DELAYED_WORK(&hp->poll, hp_poll);
	hp_enable_irq(hp);
	queue_delayed_work(system_freezable_wq, &hp->poll, msecs_to_jiffies(250));
	return;
fail:
	hp_restore(hp);
	dev_warn(codec, "headphone detector unavailable: %d\n", ret);
}

static void hp_stop(struct snd_soc_pcm_runtime *rtd)
{
	struct cannon_card_state *s = snd_soc_card_get_drvdata(rtd->card);

	if (s->hp.n) {
		hp_disable_irq(&s->hp);
		cancel_delayed_work_sync(&s->hp.poll);
		hp_restore(&s->hp);
	}
}
