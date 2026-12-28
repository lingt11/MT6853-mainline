// SPDX-License-Identifier: GPL-2.0
// MT6853 / MT8192-AFE + MT6359 playback and opt-in capture for Cannon.
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/of.h>
#include <sound/soc.h>
#include <sound/soc-card.h>
#include <sound/jack.h>
#include "mt8192-afe-common.h"
#include "mt8192-afe-clk.h"
#include "mt8192-afe-gpio.h"
#include "mtk-afe-platform-driver.h"

static bool enable_capture = true;
module_param_named(capture, enable_capture, bool, 0444);
MODULE_PARM_DESC(capture, "Expose Cannon UL1 microphone PCM (default on; set capture=0 to hide)");

extern void mt6359_set_mtkaif_protocol(struct snd_soc_component *cmpnt, int protocol);
extern void mt6359_mtkaif_calibration_enable(struct snd_soc_component *cmpnt);
extern void mt6359_mtkaif_calibration_disable(struct snd_soc_component *cmpnt);
extern void mt6359_set_mtkaif_calibration_phase(struct snd_soc_component *cmpnt, int phase1, int phase2, int phase3);

static int cannon_mtkaif_calibration(struct snd_soc_pcm_runtime *rtd)
{
    struct snd_soc_component *cmpnt_afe = snd_soc_rtdcom_lookup(rtd, AFE_PCM_NAME);
    struct snd_soc_component *cmpnt_codec = snd_soc_rtd_to_codec(rtd, 0)->component;
    struct mtk_base_afe *afe = snd_soc_component_get_drvdata(cmpnt_afe);
    struct mt8192_afe_private *afe_priv = afe->platform_priv;
    int phase, test_done_1, test_done_2, test_done_3;
    int cycle_1, cycle_2, cycle_3, prev_cycle_1 = 0, prev_cycle_2 = 0, prev_cycle_3 = 0;
    int chosen_phase_1, chosen_phase_2, chosen_phase_3, counter;
    int mtkaif_calib_ok = true, ret;
    unsigned int monitor;

    ret = pm_runtime_resume_and_get(afe->dev);
    if (ret < 0)
        return ret;
    mt8192_afe_gpio_request(afe->dev, true, MT8192_DAI_ADDA, 1);
    mt8192_afe_gpio_request(afe->dev, true, MT8192_DAI_ADDA, 0);
    mt6359_mtkaif_calibration_enable(cmpnt_codec);

    regmap_update_bits(afe->regmap, AFE_AUD_PAD_TOP, 0xff, 0x38);
    regmap_update_bits(afe->regmap, AFE_AUD_PAD_TOP, 0xff, 0x39);
    regmap_update_bits(afe_priv->topckgen, CKSYS_AUD_TOP_CFG, 0xffff, 0x4);

    afe_priv->mtkaif_calibration_num_phase = 42;
    afe_priv->mtkaif_chosen_phase[0] = -1;
    afe_priv->mtkaif_chosen_phase[1] = -1;
    afe_priv->mtkaif_chosen_phase[2] = -1;

    for (phase = 0; phase <= afe_priv->mtkaif_calibration_num_phase && mtkaif_calib_ok; phase++) {
        mt6359_set_mtkaif_calibration_phase(cmpnt_codec, phase, phase, phase);
        regmap_update_bits(afe_priv->topckgen, CKSYS_AUD_TOP_CFG, 0x1, 0x1);
        test_done_1 = test_done_2 = test_done_3 = 0;
        cycle_1 = cycle_2 = cycle_3 = -1;
        counter = 0;
        while (test_done_1 == 0 || test_done_2 == 0 || test_done_3 == 0) {
            regmap_read(afe_priv->topckgen, CKSYS_AUD_TOP_MON, &monitor);
            test_done_1 = (monitor >> 28) & 0x1;
            test_done_2 = (monitor >> 29) & 0x1;
            test_done_3 = (monitor >> 30) & 0x1;
            if (test_done_1 == 1) cycle_1 = monitor & 0xf;
            if (test_done_2 == 1) cycle_2 = (monitor >> 4) & 0xf;
            if (test_done_3 == 1) cycle_3 = (monitor >> 8) & 0xf;
            if (++counter > 10000) {
                dev_err(afe->dev, "cannon mtkaif calibration failed: monitor 0x%x\n", monitor);
                mtkaif_calib_ok = false;
                break;
            }
        }
        if (phase == 0) { prev_cycle_1 = cycle_1; prev_cycle_2 = cycle_2; prev_cycle_3 = cycle_3; }
        if (cycle_1 != prev_cycle_1 && afe_priv->mtkaif_chosen_phase[0] < 0) {
            afe_priv->mtkaif_chosen_phase[0] = phase - 1;
            afe_priv->mtkaif_phase_cycle[0] = prev_cycle_1;
        }
        if (cycle_2 != prev_cycle_2 && afe_priv->mtkaif_chosen_phase[1] < 0) {
            afe_priv->mtkaif_chosen_phase[1] = phase - 1;
            afe_priv->mtkaif_phase_cycle[1] = prev_cycle_2;
        }
        if (cycle_3 != prev_cycle_3 && afe_priv->mtkaif_chosen_phase[2] < 0) {
            afe_priv->mtkaif_chosen_phase[2] = phase - 1;
            afe_priv->mtkaif_phase_cycle[2] = prev_cycle_3;
        }
        regmap_update_bits(afe_priv->topckgen, CKSYS_AUD_TOP_CFG, 0x1, 0x0);
        if (afe_priv->mtkaif_chosen_phase[0] >= 0 &&
            afe_priv->mtkaif_chosen_phase[1] >= 0 &&
            afe_priv->mtkaif_chosen_phase[2] >= 0)
            break;
    }

    chosen_phase_1 = afe_priv->mtkaif_chosen_phase[0] < 0 ? 0 : afe_priv->mtkaif_chosen_phase[0];
    chosen_phase_2 = afe_priv->mtkaif_chosen_phase[1] < 0 ? 0 : afe_priv->mtkaif_chosen_phase[1];
    chosen_phase_3 = afe_priv->mtkaif_chosen_phase[2] < 0 ? 0 : afe_priv->mtkaif_chosen_phase[2];
    mt6359_set_mtkaif_calibration_phase(cmpnt_codec, chosen_phase_1, chosen_phase_2, chosen_phase_3);
    regmap_update_bits(afe->regmap, AFE_AUD_PAD_TOP, 0xff, 0x38);
    mt6359_mtkaif_calibration_disable(cmpnt_codec);
    mt8192_afe_gpio_request(afe->dev, false, MT8192_DAI_ADDA, 0);
    mt8192_afe_gpio_request(afe->dev, false, MT8192_DAI_ADDA, 1);
    pm_runtime_put(afe->dev);
    dev_info(afe->dev, "cannon mtkaif calibration phases %d/%d/%d\n",
             afe_priv->mtkaif_chosen_phase[0],
             afe_priv->mtkaif_chosen_phase[1],
             afe_priv->mtkaif_chosen_phase[2]);
    return ret;
}

#include "jack.h"
static int cannon_init(struct snd_soc_pcm_runtime *rtd)
{
    int ret;
    struct snd_soc_component *cmpnt_afe = snd_soc_rtdcom_lookup(rtd, AFE_PCM_NAME);
    struct snd_soc_component *cmpnt_codec = snd_soc_rtd_to_codec(rtd, 0)->component;
    struct mtk_base_afe *afe;
    struct mt8192_afe_private *afe_priv;

    if (!cmpnt_afe || !cmpnt_codec)
        return -ENODEV;
    afe = snd_soc_component_get_drvdata(cmpnt_afe);
    if (!afe || !afe->platform_priv)
        return -ENODEV;
    afe_priv = afe->platform_priv;
    mt6359_set_mtkaif_protocol(cmpnt_codec, 2);
    afe_priv->mtkaif_protocol = 2;
    ret = cannon_mtkaif_calibration(rtd);
    if (!ret)
        hp_start(rtd);
    return ret;
}

static struct snd_soc_dai_link_component cannon_cpu_dl1 = {
    .name = "11210000.syscon:audio-controller",
    .dai_name = "DL1",
};
static struct snd_soc_dai_link_component cannon_cpu_ul1 = {
    .name = "11210000.syscon:audio-controller",
    .dai_name = "UL1",
};
static struct snd_soc_dai_link_component cannon_ul3 = {
    .name = "11210000.syscon:audio-controller",
    .dai_name = "UL3",
};
static struct snd_soc_dai_link_component cannon_conn = {
    .name = "11210000.syscon:audio-controller",
    .dai_name = "CONNSYS_I2S",
};
static struct snd_soc_dai_link_component cannon_cpu_adda = {
    .name = "11210000.syscon:audio-controller",
    .dai_name = "ADDA",
};
static struct snd_soc_dai_link_component cannon_platform = {
    .name = "11210000.syscon:audio-controller",
};
static struct snd_soc_dai_link_component cannon_i2s3 = {
    .name = "11210000.syscon:audio-controller",
    .dai_name = "I2S3",
};
static struct snd_soc_dai_link_component cannon_dummy = {
    .name = "snd-soc-dummy",
    .dai_name = "snd-soc-dummy-dai",
};
static struct snd_soc_dai_link_component cannon_codec = {
    .name = "mt6359-sound",
    .dai_name = "mt6359-snd-codec-aif1",
};

static int cannon_i2s3_hw_params(struct snd_pcm_substream *substream,
                                  struct snd_pcm_hw_params *params)
{
    struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
    struct snd_soc_dai *cpu_dai = snd_soc_rtd_to_cpu(rtd, 0);
    unsigned int rate = params_rate(params);
    return snd_soc_dai_set_sysclk(cpu_dai, 0, rate * 128, SND_SOC_CLOCK_OUT);
}

static const struct snd_soc_ops cannon_i2s3_ops = {
    .hw_params = cannon_i2s3_hw_params,
};

static struct snd_soc_dai_link cannon_dai_links[] = {
    {
        .name = "Playback_1",
        .stream_name = "Playback_1",
        .trigger = { SND_SOC_DPCM_TRIGGER_PRE, SND_SOC_DPCM_TRIGGER_PRE },
        .dynamic = 1,
        .playback_only = 1,
        .cpus = &cannon_cpu_dl1,
        .num_cpus = 1,
        .codecs = &snd_soc_dummy_dlc,
        .num_codecs = 1,
        .platforms = &cannon_platform,
        .num_platforms = 1,
    },
    {
        .name = "Primary Codec",
        .stream_name = "Primary Playback",
        .no_pcm = 1,
        .ignore_suspend = 1,
        .init = cannon_init,
        .exit = hp_stop,
        .cpus = &cannon_cpu_adda,
        .num_cpus = 1,
        .codecs = &cannon_codec,
        .num_codecs = 1,
        .platforms = &cannon_platform,
        .num_platforms = 1,
    },
    {
        .name = "I2S3",
        .stream_name = "I2S3",
        .no_pcm = 1,
        .playback_only = 1,
        .ignore_suspend = 1,
        .ops = &cannon_i2s3_ops,
        .cpus = &cannon_i2s3,
        .num_cpus = 1,
        .codecs = &cannon_dummy,
        .num_codecs = 1,
        .platforms = &cannon_platform,
        .num_platforms = 1,
    },
    {
        /* MT8192 UL1_CH1/2 ADDA_UL_CHn controls select the MTKAIF uplink.
         * The board's physical AIN/DMIC routing stays a DAPM choice.
         */
        .name = "Capture_1",
        .stream_name = "Capture_1",
        .trigger = { SND_SOC_DPCM_TRIGGER_PRE, SND_SOC_DPCM_TRIGGER_PRE },
        .dynamic = 1,
        .capture_only = 1,
        .cpus = &cannon_cpu_ul1,
        .num_cpus = 1,
        .codecs = &snd_soc_dummy_dlc,
        .num_codecs = 1,
        .platforms = &cannon_platform,
        .num_platforms = 1,
    },
    {
        .name = "FM I2S",
        .stream_name = "FM I2S",
        .no_pcm = 1,
        .capture_only = 1,
        .cpus = &cannon_conn,
        .num_cpus = 1,
        .codecs = &snd_soc_dummy_dlc,
        .num_codecs = 1,
        .platforms = &cannon_platform,
        .num_platforms = 1,
    },
    {
        .name = "FM Radio",
        .stream_name = "FM Radio",
        .trigger = { SND_SOC_DPCM_TRIGGER_PRE, SND_SOC_DPCM_TRIGGER_PRE },
        .dynamic = 1,
        .capture_only = 1,
        .cpus = &cannon_ul3,
        .num_cpus = 1,
        .codecs = &snd_soc_dummy_dlc,
        .num_codecs = 1,
        .platforms = &cannon_platform,
        .num_platforms = 1,
    },
};

/* The card is registered before its I2C amplifiers on Cannon. Remember
 * DAPM requests until the amplifier module is ready, including late probe.
 */
static DEFINE_MUTEX(route_lock);
static bool wanted[2];
static int (*amp_switch)(unsigned int, bool);

int cannon_amp_attach(int (*set)(unsigned int, bool));
int cannon_amp_attach(int (*set)(unsigned int, bool))
{
    int ret = 0;

    mutex_lock(&route_lock);
    if (set && amp_switch) {
        ret = -EBUSY;
        goto out;
    }
    amp_switch = set;
    if (set) {
        for (unsigned int i = 0; i < ARRAY_SIZE(wanted); i++) {
            if (!wanted[i])
                continue;
            ret = set(i, true);
            if (ret) {
                amp_switch = NULL;
                break;
            }
        }
    }
out:
    mutex_unlock(&route_lock);
    return ret;
}
EXPORT_SYMBOL_GPL(cannon_amp_attach);

static int amp_event(struct snd_soc_dapm_widget *w,
                     struct snd_kcontrol *k, int event)
{
    unsigned int id = !strcmp(w->name, "Ext_Receiver_Amp");
    bool on = event == SND_SOC_DAPM_POST_PMU;
    int ret = 0;

    mutex_lock(&route_lock);
    wanted[id] = on;
    if (amp_switch)
        ret = amp_switch(id, on);
    mutex_unlock(&route_lock);
    return ret;
}

static const struct snd_soc_dapm_widget cannon_widgets[] = {
    SND_SOC_DAPM_HP("Headphone Jack", NULL),
    SND_SOC_DAPM_SPK("Ext_Speaker_Amp", amp_event),
    SND_SOC_DAPM_SPK("Ext_Receiver_Amp", amp_event),
};

static const struct snd_soc_dapm_route cannon_routes[] = {
    { "Headphone Jack", NULL, "Headphone L" },
    { "Headphone Jack", NULL, "Headphone R" },
    { "ADDA Playback", NULL, "DL1" },
    { "Ext_Speaker_Amp", NULL, "Headphone L Ext Spk Amp" },
    { "Ext_Speaker_Amp", NULL, "LINEOUT L" },
    { "Ext_Speaker_Amp", NULL, "I2S3" },
    { "Ext_Receiver_Amp", NULL, "Headphone R Ext Spk Amp" },
    { "Ext_Receiver_Amp", NULL, "Receiver" },
};

extern int cannon_receiver_mode(int mode);

static int amp_mode(int mode)
{
    int (*set)(int) = symbol_get(cannon_receiver_mode);
    int ret;

    if (!set)
        return -ENODEV;
    ret = set(mode);
    symbol_put(cannon_receiver_mode);
    return ret;
}

static int receiver_get(struct snd_kcontrol *k, struct snd_ctl_elem_value *v)
{
    int ret = amp_mode(-1);

    v->value.integer.value[0] = ret > 0;
    return ret < 0 ? ret : 0;
}

static int receiver_put(struct snd_kcontrol *k, struct snd_ctl_elem_value *v)
{
    return amp_mode(!!v->value.integer.value[0]);
}

static const struct snd_kcontrol_new cannon_controls[] = {
    SOC_SINGLE_BOOL_EXT("Receiver Mode", 0, receiver_get, receiver_put),
    SOC_DAPM_PIN_SWITCH("Ext_Speaker_Amp"),
    SOC_DAPM_PIN_SWITCH("Ext_Receiver_Amp"),
};

struct cannon_card_state {
    struct snd_soc_card card;
    struct snd_soc_dai_link links[ARRAY_SIZE(cannon_dai_links)];
    struct snd_soc_aux_dev accdet;
    struct snd_soc_jack jack;
    struct cannon_hp hp;
};

#include "jack-init.h"
static int cannon_accdet_init(struct snd_soc_component *component)
{
    struct cannon_card_state *state = snd_soc_card_get_drvdata(component->card);
    int ret;

    ret = snd_soc_card_jack_new(component->card, "3.5 mm Headset",
                               SND_JACK_HEADSET | SND_JACK_BTN_0 | SND_JACK_BTN_1 |
                               SND_JACK_BTN_2 | SND_JACK_BTN_3, &state->jack);
    if (ret)
        return ret;
    return snd_soc_component_set_jack(component, &state->jack, NULL);
}

static const struct snd_soc_card cannon_card_template = {
    .name = "cannon-mt6359",
    .owner = THIS_MODULE,
    .dai_link = cannon_dai_links,
    .num_links = ARRAY_SIZE(cannon_dai_links) - 1,
    .controls = cannon_controls,
    .num_controls = ARRAY_SIZE(cannon_controls),
    .dapm_widgets = cannon_widgets,
    .num_dapm_widgets = ARRAY_SIZE(cannon_widgets),
    .dapm_routes = cannon_routes,
    .num_dapm_routes = ARRAY_SIZE(cannon_routes),
};

static void cannon_put_node(void *data)
{
	of_node_put(data);
}

static int cannon_capture_control(struct snd_soc_card *card, const char *name,
				  bool is_enum, unsigned int value)
{
	struct snd_kcontrol *kctl;
	struct snd_ctl_elem_value u;
	int ret;

	kctl = snd_soc_card_get_kcontrol(card, name);
	if (!kctl)
		return -ENOENT;
	memset(&u, 0, sizeof(u));
	if (is_enum)
		u.value.enumerated.item[0] = value;
	else
		u.value.integer.value[0] = value;
	ret = kctl->put(kctl, &u);
	if (ret < 0)
		dev_warn(card->dev, "capture control %s=%u failed: %d\n",
			 name, value, ret);
	return ret;
}

static void cannon_configure_capture(struct snd_soc_card *card)
{
	/* Internal microphone is AIN3; expose a usable route with capture=1. */
	cannon_capture_control(card, "ADDA_UL_Mux", true, 0);
	cannon_capture_control(card, "UL_SRC_MUX", true, 0);
	cannon_capture_control(card, "AIF Out Mux", true, 0);
	cannon_capture_control(card, "MISO0_MUX", true, 0);
	cannon_capture_control(card, "MISO1_MUX", true, 1);
	cannon_capture_control(card, "PGA_L_Mux", true, 1);
	cannon_capture_control(card, "PGA_R_Mux", true, 2);
	cannon_capture_control(card, "ADC_L_Mux", true, 2);
	cannon_capture_control(card, "ADC_R_Mux", true, 2);
	cannon_capture_control(card, "UL1_CH1 ADDA_UL_CH1", false, 0);
	cannon_capture_control(card, "UL1_CH1 ADDA_UL_CH2", false, 1);
	cannon_capture_control(card, "UL1_CH2 ADDA_UL_CH2", false, 1);
	cannon_capture_control(card, "PGA1 Volume", false, 3);
	cannon_capture_control(card, "PGA2 Volume", false, 3);
}

static int cannon_snd_probe(struct platform_device *pdev)
{
    struct device *dev = &pdev->dev;
    struct cannon_card_state *state;
    struct device_node *accdet;
    int ret;

    state = devm_kzalloc(dev, sizeof(*state), GFP_KERNEL);
    if (!state)
        return -ENOMEM;
    state->card = cannon_card_template;
    memcpy(state->links, cannon_dai_links, sizeof(state->links));
    state->card.dev = dev;
    state->card.dai_link = state->links;
    state->card.num_links = enable_capture ? ARRAY_SIZE(state->links) : 3;
    state->links[1].playback_only = !enable_capture;
    snd_soc_card_set_drvdata(&state->card, state);

    if (of_property_present(dev->of_node, "xiaomi,accdet")) {
        accdet = of_parse_phandle(dev->of_node, "xiaomi,accdet", 0);
        if (!accdet)
            return -EINVAL;
        ret = devm_add_action_or_reset(dev, cannon_put_node, accdet);
        if (ret)
            return ret;
        if (!of_device_is_available(accdet) ||
            !of_device_is_compatible(accdet, "xiaomi,cannon-mt6359p-accdet"))
            return -ENODEV;
        state->accdet.dlc.of_node = accdet;
        state->accdet.init = cannon_accdet_init;
        state->card.aux_dev = &state->accdet;
        state->card.num_aux_devs = 1;
    }

	ret = devm_snd_soc_register_card(dev, &state->card);
	if (ret)
		return ret;
	if (enable_capture) {
		cannon_configure_capture(&state->card);
		/* FM capture is the CONNSYS source of UL3, independent of UL1. */
		cannon_capture_control(&state->card, "UL3_CH1 CONNSYS_I2S_CH1", false, 1);
		cannon_capture_control(&state->card, "UL3_CH2 CONNSYS_I2S_CH2", false, 1);
	}
	return 0;
}

static const struct of_device_id cannon_snd_of_match[] = {
    { .compatible = "cannon,mt6853-mt6359-sound" },
    { },
};
MODULE_DEVICE_TABLE(of, cannon_snd_of_match);

static struct platform_driver cannon_snd_driver = {
    .probe = cannon_snd_probe,
    .driver = {
        .name = "cannon-mt6853-mt6359",
        .of_match_table = cannon_snd_of_match,
    },
};
module_platform_driver(cannon_snd_driver);
MODULE_DESCRIPTION("Cannon MT6853 MT8192-AFE + MT6359 sound card");
MODULE_LICENSE("GPL");
MODULE_SOFTDEP("pre: snd-soc-core snd-soc-mtk-common snd-soc-mt8192-afe snd-soc-mt6359 cannon_mt6359_mfd post: cannon_audio_pinmux cannon_audio_amp");
