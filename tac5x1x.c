// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * linux/sound/soc/codecs/tac5x1x.c
 *
 * Copyright 2011 Vista Silicon S.L.
 *
 * Author: Kevin Lu <kevin-lu@ti.com>
 *
 * Based on sound/soc/codecs/wm8974 and TI driver for kernel 2.6.27.
 */

#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/init.h>
#include <linux/delay.h>
#include <linux/pm.h>
#include <linux/gpio.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/firmware.h>
#include <linux/cdev.h>
#include <linux/slab.h>
#include <linux/clk.h>
#include <linux/of_clk.h>
#include <linux/regulator/consumer.h>

#include <sound/core.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>
#include <sound/soc-dapm.h>
#include <sound/initval.h>
#include <sound/tlv.h>

#include "tac5x1x.h"

enum tac5x1x_type {
	TAC5X1X = 0,
	TAC5212,
	TAC5112,
	TAC5211,
	TAC5111,
	TAC5412,
	TAC5411,
	TAC5312
};

const struct of_device_id tac5x1x_of_match[] = {
	{ .compatible = "ti,tac5x1x" },
	{ .compatible = "ti,tac5212" },
	{ .compatible = "ti,tac5112" },
	{ .compatible = "ti,tac5211" },
	{ .compatible = "ti,tac5111" },
	{ .compatible = "ti,tac5412" },
	{ .compatible = "ti,tac5411" },
	{ .compatible = "ti,tac5312" },
	{}
};
MODULE_DEVICE_TABLE(of, tac5x1x_of_match);

const struct i2c_device_id tac5x1x_id[] = {
	{ "tac5x1x", TAC5X1X },
	{ "tac5212", TAC5212 },
	{ "tac5112", TAC5112 },
	{ "tac5211", TAC5211 },
	{ "tac5111", TAC5111 },
	{ "tac5412", TAC5412 },
	{ "tac5411", TAC5411 },
	{ "tac5312", TAC5312 },
	{}
};
MODULE_DEVICE_TABLE(i2c, tac5x1x_id);

static const struct regmap_range_cfg tac5x1x_ranges[] = {
	{
		.range_min = 0,
		.range_max = 12 * 128,
		.selector_reg = TAC_PAGE_SELECT,
		.selector_mask = 0xff,
		.selector_shift = 0,
		.window_start = 0,
		.window_len = 128,
	},
};

struct regmap_config tac5x1x_regmap = {
	.max_register = 12 * 128,
	.reg_bits = 8,
	.val_bits = 8,
	.cache_type = REGCACHE_RBTREE,
	.ranges = tac5x1x_ranges,
	.num_ranges = ARRAY_SIZE(tac5x1x_ranges),
};

static const char * const tac5x1x_supply_names[] = {
	"AVDD",
	"IOVDD",
};

#define tac5x1x_NUM_SUPPLIES ARRAY_SIZE(tac5x1x_supply_names)

struct tac5x1x_setup_gpio {
	u32 gpio_func[4];
	int gpio_drv[3];
};

struct tac5x1x_priv {
	struct snd_soc_component *component;
	struct regmap *regmap;
	struct device *dev;
	bool pll_setup;
	int irq;
	int vref_vg;
	int adc_en;
	int dac_en;
	int micbias_en;
	int micbias_vg;
	int agc_en;
	int uad_en;
	int vad_en;
	int uag_en;
	int dac_mute;
	int dac_dig_vol[4];
	int dac_chns;
	u32 sysclk;
	struct mutex mutex;
	// const char *mclk_name;
	enum tac5x1x_type codec_type;
	struct snd_soc_jack *jack;
	struct regulator *supply_avdd;
	struct regulator *supply_iovdd;
	struct tac5x1x_setup_gpio *gpio_setup;
};

#if 0
static int tac5x1x_adc_event(struct snd_soc_dapm_widget *w,
			     struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *component = snd_soc_dapm_to_component(w->dapm);

	/*
	 * Workaround: the datasheet does not mention a required programming
	 * sequence but experiments show the ADC needs to be reset after each
	 * capture to avoid audible artifacts.
	 */
	switch (event) {
	case SND_SOC_DAPM_POST_PMU:
		snd_soc_component_update_bits(component, TAC5X1X_CH_EN, 
			TAC5X1X_CH_EN_ADC_MASK, TAC5X1X_CH_EN_ADC_MASK);
		snd_soc_component_update_bits(component, TAC5X1X_PWR_CFG, 
			TAC5X1X_PWR_CFG_ADC_PDZ, TAC5X1X_PWR_CFG_ADC_PDZ);
	case SND_SOC_DAPM_POST_PMD:
		snd_soc_component_update_bits(component, TAC5X1X_PWR_CFG, 
			TAC5X1X_PWR_CFG_ADC_PDZ, 0);
		snd_soc_component_update_bits(component, TAC5X1X_CH_EN, 
			TAC5X1X_CH_EN_ADC_MASK, 0);
		break;
	}
	return 0;
};
#endif

static int mic_bias_event(struct snd_soc_dapm_widget *w,
	struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_component *component = snd_soc_dapm_to_component(w->dapm);

	switch (event) {
	case SND_SOC_DAPM_POST_PMU:
		/* Change Mic Bias Registor */
		snd_soc_component_update_bits(component, TAC5X1X_PWR_CFG,
				TAC5X1X_PWR_CFG_MICBIAS,
				TAC5X1X_PWR_CFG_MICBIAS);
		dev_info(component->dev, "%s: Mic Bias will be turned ON\n", __func__);
		break;
	case SND_SOC_DAPM_PRE_PMD:
		snd_soc_component_update_bits(component, TAC5X1X_PWR_CFG,
				TAC5X1X_PWR_CFG_MICBIAS,
				0);
		dev_info(component->dev, "%s: Mic Bias will be turned OFF\n",
				__func__);
		break;
	}

	dev_err(component->dev, "%s, go to here, event %d\n", __func__, event);
	return 0;
}

static int tac5x1x_set_GPO1_gpio(struct snd_kcontrol *kcontrol,
	struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *component = snd_kcontrol_chip(kcontrol);
	int val;
	int gpio_check;

	val = snd_soc_component_read(component, TAC5X1X_GPO1);
	gpio_check = ((val & TAC5X1X_GPIOx_CFG_MASK) >> 0);;
	if (gpio_check != TAC5X1X_GPIO_GPO) {
		printk(KERN_ERR "%s: GPO1 is not configure as a GPO output\n",
			__func__);
		return -EINVAL;
	}

	if (ucontrol->value.integer.value[0])
		val = 0;
	else
		val = TAC5X1X_GPO1_VAL;

	ucontrol->value.integer.value[0] = (val >> 0);
	snd_soc_component_update_bits(component, TAC5X1X_GPIOVAL,
		TAC5X1X_GPO1_VAL, val);

	return 1;
};

static int tac5x1x_get_GPIO1_gpio(struct snd_kcontrol *kcontrol,
	struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *component = snd_kcontrol_chip(kcontrol);
	int val;

	val = snd_soc_component_read(component, TAC5X1X_GPIOVAL);
	ucontrol->value.integer.value[0] = ((val & TAC5X1X_GPIO1_MON) >> 0);

	return 0;
};

static int tac5x1x_set_GPIO1_gpio(struct snd_kcontrol *kcontrol,
	struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *component = snd_kcontrol_chip(kcontrol);
	int val;
	int gpio_check;

	val = snd_soc_component_read(component, TAC5X1X_GPIO1);
	gpio_check = ((val & TAC5X1X_GPIOx_CFG_MASK) >> 0);
	if (gpio_check == TAC5X1X_GPIO_DISABLE) {
		dev_info(component->dev, "%s: GPIO1 is not configure as a GPO output\n",
			__func__);
		return -EINVAL;
	}

	if (ucontrol->value.integer.value[0])
		val = 0;
	else
		val = TAC5X1X_GPIO1_VAL;

	ucontrol->value.integer.value[0] = (val >> 0);
	snd_soc_component_update_bits(component, TAC5X1X_GPIOVAL,
		TAC5X1X_GPIO1_VAL, val);

	return 1;
};

static int tac5x1x_get_GPIO2_gpio(struct snd_kcontrol *kcontrol,
	struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *component = snd_kcontrol_chip(kcontrol);
	int val;

	val = snd_soc_component_read(component, TAC5X1X_GPIOVAL);
	ucontrol->value.integer.value[0] = ((val & TAC5X1X_GPIO2_MON) >> 0);

	return 0;
};

static int tac5x1x_set_GPIO2_gpio(struct snd_kcontrol *kcontrol,
	struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *component = snd_kcontrol_chip(kcontrol);
	int val;
	int gpio_check;

	val = snd_soc_component_read(component, TAC5X1X_GPIO2);
	gpio_check = ((val & TAC5X1X_GPIOx_CFG_MASK) >> 0);
	if (gpio_check == TAC5X1X_GPIO_DISABLE) {
		dev_info(component->dev, "%s: GPIO2 is not configure as a GPO output\n",
			__func__);
		return -EINVAL;
	}

	if (ucontrol->value.integer.value[0])
		val = 0;
	else
		val = TAC5X1X_GPIO2_VAL;

	ucontrol->value.integer.value[0] = (val >> 0);
	snd_soc_component_update_bits(component, TAC5X1X_GPIOVAL,
		TAC5X1X_GPIO2_VAL, val);

	return 1;
};

static int tac5x1x_get_GPI1_gpio(struct snd_kcontrol *kcontrol,
	struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *component = snd_kcontrol_chip(kcontrol);
	int val;

	val = snd_soc_component_read(component, TAC5X1X_GPIOVAL);
	ucontrol->value.integer.value[0] = ((val & TAC5X1X_GPI1_MON) >> 0);

	return 0;
};

static const struct snd_kcontrol_new tac5x1x_GPO1[] = {
	SOC_SINGLE_BOOL_EXT("GPO1 GPO", 0, NULL, tac5x1x_set_GPO1_gpio),
};

static const struct snd_kcontrol_new tac5x1x_GPIO1_I[] = {
	SOC_SINGLE_BOOL_EXT("GPIO1 GPI", 0, tac5x1x_get_GPIO1_gpio, NULL),
};

static const struct snd_kcontrol_new tac5x1x_GPIO1_O[] = {
	SOC_SINGLE_BOOL_EXT("GPIO1 GPO", 0, NULL, tac5x1x_set_GPIO1_gpio),
};

static const struct snd_kcontrol_new tac5x1x_GPIO2_I[] = {
	SOC_SINGLE_BOOL_EXT("GPIO2 GPI", 0, tac5x1x_get_GPIO2_gpio, NULL),
};

static const struct snd_kcontrol_new tac5x1x_GPIO2_O[] = {
	SOC_SINGLE_BOOL_EXT("GPIO2 GPO", 0, NULL, tac5x1x_set_GPIO2_gpio),
};

static const struct snd_kcontrol_new tac5x1x_GPI1[] = {
	SOC_SINGLE_BOOL_EXT("GPI1 GPI", 0, tac5x1x_get_GPI1_gpio, NULL),
};

/* Record */
/* ADC Analog/PDM Selection */
static const char * const tac5x1x_input_source_text[] = {"Analog", "PDM"};

static SOC_ENUM_SINGLE_DECL(tac5x1x_in1_source_enum,
			    TAC5X1X_INTF4, 7,
			    tac5x1x_input_source_text);
static SOC_ENUM_SINGLE_DECL(tac5x1x_in2_source_enum,
			    TAC5X1X_INTF4, 6,
			    tac5x1x_input_source_text);

static const struct snd_kcontrol_new tac5x1x_dapm_in1_source_control[] = {
	SOC_DAPM_ENUM("CH1 PDM MUX", tac5x1x_in1_source_enum),
};

static const struct snd_kcontrol_new tac5x1x_dapm_in2_source_control[] = {
	SOC_DAPM_ENUM("CH2 PDM MUX", tac5x1x_in2_source_enum),
};

/* ADC full-scale selection */
static const char * const tac5x1x_adc_fscale_text[] =
	{"1/2/5-VRMS", "2/4/10-VRMS"};

static SOC_ENUM_SINGLE_DECL(tac5x1x_adc1_fscale_enum,
			    TAC5X1X_ADCCH1C0, 1,
			    tac5x1x_adc_fscale_text);
static SOC_ENUM_SINGLE_DECL(tac5x1x_adc2_fscale_enum,
			    TAC5X1X_ADCCH2C0, 1,
			    tac5x1x_adc_fscale_text);

static const struct snd_kcontrol_new tac5x1x_dapm_adc1_fscale_control[] = {
	SOC_DAPM_ENUM("ADC1 FSCALE MUX", tac5x1x_adc1_fscale_enum),
};

static const struct snd_kcontrol_new tac5x1x_dapm_adc2_fscale_control[] = {
	SOC_DAPM_ENUM("ADC2 FSCALE MUX", tac5x1x_adc2_fscale_enum),
};

/* Resistor Selection */
static const char * const resistor_text[] = {
	"5 kOhm", "10 kOhm", "40 kOhm",
};
static SOC_ENUM_SINGLE_DECL(adc1_resistor_enum, TAC5X1X_ADCCH1C0, 4,
			    resistor_text);
static SOC_ENUM_SINGLE_DECL(adc2_resistor_enum, TAC5X1X_ADCCH2C0, 4,
			    resistor_text);
static const struct snd_kcontrol_new adc1_resistor_controls[] = {
	SOC_DAPM_ENUM("CH1 Resistor Select", adc1_resistor_enum),
};
static const struct snd_kcontrol_new adc2_resistor_controls[] = {
	SOC_DAPM_ENUM("CH2 Resistor Select", adc2_resistor_enum),
};

static const char * const pdmclk_text[] = {
	"2.8224 MHz or 3.072 MHz",
	"1.4112 MHz or 1.536 MHz",
	"705.6 kHz or 768 kHz",
	"5.6448 MHz or 6.144 MHz"
};

static SOC_ENUM_SINGLE_DECL(pdmclk_select_enum, TAC5X1X_CNTCLK0, 6,
			    pdmclk_text);

static const struct snd_kcontrol_new pdmclk_div_controls[] = {
	SOC_DAPM_ENUM("PDM Clk Divider Select", pdmclk_select_enum),
};

/* Digital Volume control. From -80 to 47 dB in 0.5 dB steps */
static DECLARE_TLV_DB_SCALE(record_dig_vol_tlv, -8000, 50, 0);//mute设成多少？;

/* Gain Calibration control. From -0.8db to 0.7db dB in 0.1 dB steps */
static DECLARE_TLV_DB_MINMAX(record_gain_cali_tlv, -80, 70);

#if 0
/* DRE Level. From -12 dB to -66 dB in 1 dB steps */
static DECLARE_TLV_DB_SCALE(dre_thresh_tlv, -6600, 100, 0);
/* DRE Max Gain. From 2 dB to 26 dB in 2 dB steps */
static DECLARE_TLV_DB_SCALE(dre_gain_tlv, 200, 200, 0);

/* AGC Level. From -6 dB to -36 dB in 2 dB steps */
static DECLARE_TLV_DB_SCALE(agc_thresh_tlv, -3600, 200, 0);
/* AGC Max Gain. From 3 dB to 42 dB in 3 dB steps */
static DECLARE_TLV_DB_SCALE(agc_gain_tlv, 300, 300, 0);
#endif

/*Playback*/

/* Analog Level control. From -12 to 24 dB in 6 dB steps */
static DECLARE_TLV_DB_SCALE(playback_Analog_level_tlv, -1200, 600, 0);

/* Digital Volume control. From -100 to 27 dB in 0.5 dB steps */
static DECLARE_TLV_DB_SCALE(dac_dig_vol_tlv, -10000, 50, 0);//mute ?

/* Gain Calibration control. From -0.8db to 0.7db dB in 0.1 dB steps */
static DECLARE_TLV_DB_MINMAX(playback_gain_cali_tlv, -80, 70);

/* Output Source Selection */
static const char * const tac5x1x_output_source_text[] = {
	"Disabled",
	"DAC Input",
	"Analog Bypass",
	"DAC + Analog Bypass Mix",
	"DAC -> OUTxP, INxP -> OUTxM",
	"INxM -> OUTxP, DAC -> OUTxM",
};

static SOC_ENUM_SINGLE_DECL(tac5x1x_out1_source_enum,
			TAC5X1X_OUT1CFG0, 5,
			tac5x1x_output_source_text);
static SOC_ENUM_SINGLE_DECL(tac5x1x_out2_source_enum,
			TAC5X1X_OUT2CFG0, 5,
			tac5x1x_output_source_text);

static const struct snd_kcontrol_new tac5x1x_dapm_out1_source_control[] = {
	SOC_DAPM_ENUM("OUT1X MUX", tac5x1x_out1_source_enum),
};

static const struct snd_kcontrol_new tac5x1x_dapm_out2_source_control[] = {
	SOC_DAPM_ENUM("OUT2X MUX", tac5x1x_out2_source_enum),
};

/* Output Drive Selection */
static const char * const tac5x1x_output_driver_text[] = {
	"Line-out",
	"Headphone",
};

static SOC_ENUM_SINGLE_DECL(out1p_driver_enum,
			TAC5X1X_OUT1CFG1, 6,
			tac5x1x_output_driver_text);
// static SOC_ENUM_SINGLE_DECL(out1m_driver_enum,
// 			TAC5X1X_OUT1CFG2, 6,
// 			tac5x1x_output_driver_text);
static SOC_ENUM_SINGLE_DECL(out2p_driver_enum,
			TAC5X1X_OUT2CFG1, 6,
			tac5x1x_output_driver_text);
// static SOC_ENUM_SINGLE_DECL(out2m_driver_enum,
// 			TAC5X1X_OUT2CFG2, 6,
// 			tac5x1x_output_driver_text);

static const struct snd_kcontrol_new tac5x1x_dapm_out1_driver_control[] = {
	SOC_DAPM_ENUM("OUT1 driver MUX", out1p_driver_enum),
};
static const struct snd_kcontrol_new tac5x1x_dapm_out2_driver_control[] = {
	SOC_DAPM_ENUM("OUT2 driver MUX", out2p_driver_enum),
};

/* Decimation Filter Selection */
static const char * const decimation_filter_text[] = {
	"Linear Phase", "Low Latency", "Ultra-low Latency"
};

static SOC_ENUM_SINGLE_DECL(decimation_filter_record_enum, TAC5X1X_DSP0, 6,
			    decimation_filter_text);
static SOC_ENUM_SINGLE_DECL(decimation_filter_playback_enum, TAC5X1X_DSP1, 6,
			    decimation_filter_text);

static const struct snd_kcontrol_new decimation_filter_record_controls[] = {
	SOC_DAPM_ENUM("Record D Filter",
		decimation_filter_record_enum),
};

static const struct snd_kcontrol_new decimation_filter_playback_controls[] = {
	SOC_DAPM_ENUM("Playback D Filter",
		decimation_filter_playback_enum),
};
#if 0
static const char * const lo_cm_text[] = {
	"Full Chip", "1.65V",
};

static SOC_ENUM_SINGLE_DECL(lo_cm_enum, TAC5X1X_CMMODE, 3, lo_cm_text);
#endif

/* Input/Output Channels switch */
static const char * const enable_text[] = {
	 "Disable", "Enable",
};

static SOC_ENUM_SINGLE_DECL(in_ch1_en_enum, TAC5X1X_CH_EN, 7, enable_text);
static SOC_ENUM_SINGLE_DECL(in_ch2_en_enum, TAC5X1X_CH_EN, 6, enable_text);
static SOC_ENUM_SINGLE_DECL(in_ch3_en_enum, TAC5X1X_CH_EN, 5, enable_text);
static SOC_ENUM_SINGLE_DECL(in_ch4_en_enum, TAC5X1X_CH_EN, 4, enable_text);

static SOC_ENUM_SINGLE_DECL(out1p_en_enum, TAC5X1X_CH_EN, 3, enable_text);
static SOC_ENUM_SINGLE_DECL(out1m_en_enum, TAC5X1X_CH_EN, 2, enable_text);
static SOC_ENUM_SINGLE_DECL(out2p_en_enum, TAC5X1X_CH_EN, 1, enable_text);
static SOC_ENUM_SINGLE_DECL(out2m_en_enum, TAC5X1X_CH_EN, 0, enable_text);

#if 1
/* ASI Output Mixer */
static const struct snd_kcontrol_new tac5x1x_dout_mixer_controls[] = {
	SOC_DAPM_SINGLE("DOUT CH1 Switch", TAC5X1X_PASITXCH1, 5, 1, 0),
	SOC_DAPM_SINGLE("DOUT CH2 Switch", TAC5X1X_PASITXCH2, 5, 1, 0),
	SOC_DAPM_SINGLE("DOUT CH3 Switch", TAC5X1X_PASITXCH3, 5, 1, 0),
	SOC_DAPM_SINGLE("DOUT CH4 Switch", TAC5X1X_PASITXCH4, 5, 1, 0),
};

/* ASI Input Mixer */
static const struct snd_kcontrol_new tac5x1x_din_mixer_controls[] = {
	SOC_DAPM_SINGLE("DIN CH1 Switch", TAC5X1X_PASIRXCH1, 5, 1, 0),
	SOC_DAPM_SINGLE("DIN CH2 Switch", TAC5X1X_PASIRXCH2, 5, 1, 0),
	SOC_DAPM_SINGLE("DIN CH3 Switch", TAC5X1X_PASIRXCH3, 5, 1, 0),
	SOC_DAPM_SINGLE("DIN CH4 Switch", TAC5X1X_PASIRXCH4, 5, 1, 0),
};

static const struct snd_kcontrol_new tx_ch1_asi_switch =
	SOC_DAPM_SINGLE("Switch", TAC5X1X_PASITXCH1, 5, 1, 0);
static const struct snd_kcontrol_new tx_ch2_asi_switch =
	SOC_DAPM_SINGLE("Switch", TAC5X1X_PASITXCH2, 5, 1, 0);
static const struct snd_kcontrol_new tx_ch3_asi_switch =
	SOC_DAPM_SINGLE("Switch", TAC5X1X_PASITXCH3, 5, 1, 0);
static const struct snd_kcontrol_new tx_ch4_asi_switch =
	SOC_DAPM_SINGLE("Switch", TAC5X1X_PASITXCH4, 5, 1, 0);

static const struct snd_kcontrol_new rx_ch1_asi_switch =
	SOC_DAPM_SINGLE("Switch", TAC5X1X_PASIRXCH1, 5, 1, 0);
static const struct snd_kcontrol_new rx_ch2_asi_switch =
	SOC_DAPM_SINGLE("Switch", TAC5X1X_PASIRXCH2, 5, 1, 0);
static const struct snd_kcontrol_new rx_ch3_asi_switch =
	SOC_DAPM_SINGLE("Switch", TAC5X1X_PASIRXCH3, 5, 1, 0);
static const struct snd_kcontrol_new rx_ch4_asi_switch =
	SOC_DAPM_SINGLE("Switch", TAC5X1X_PASIRXCH4, 5, 1, 0);

#endif

static const struct snd_kcontrol_new tac5x1x_snd_controls[] = {
#if 1
	SOC_DOUBLE_R_TLV("OUT1 Analog Level Playback Volume", TAC5X1X_OUT1CFG1,
		TAC5X1X_OUT1CFG2, 3, 6, 1,
		playback_Analog_level_tlv),
	SOC_DOUBLE_R_TLV("OUT2 Analog Level Playback Volume", TAC5X1X_OUT2CFG1,
		TAC5X1X_OUT2CFG2, 3, 6, 1,
		playback_Analog_level_tlv),

	SOC_ENUM("OUT1P Playback Switch", out1p_en_enum),
	SOC_ENUM("OUT1M Playback Switch", out1m_en_enum),
	SOC_ENUM("OUT2P Playback Switch", out2p_en_enum),
	SOC_ENUM("OUT2M Playback Switch", out2m_en_enum),

	SOC_DOUBLE_R_TLV("DAC1 Digital Playback Volume", TAC5X1X_DACCH1A0,
			TAC5X1X_DACCH1B0, 0, 0xff, 0, dac_dig_vol_tlv),
	SOC_DOUBLE_R_TLV("DAC2 Digital Playback Volume", TAC5X1X_DACCH2A0,
			TAC5X1X_DACCH2B0, 0, 0xff, 0, dac_dig_vol_tlv),

	SOC_DOUBLE_R_TLV("DAC1 Gain Calibration Playback Volume", TAC5X1X_DACCH1A1,
			TAC5X1X_DACCH1B1, 4, 0xf, 0, playback_gain_cali_tlv),
	SOC_DOUBLE_R_TLV("DAC2 Gain Calibration Playback Volume", TAC5X1X_DACCH2A0,
			TAC5X1X_DACCH2B0, 4, 0xf, 0, playback_gain_cali_tlv),

	// SOC_ENUM("LO Playback Common Mode Switch", lo_cm_enum),
#endif

	SOC_ENUM("ADC1 Capture Switch", in_ch1_en_enum),
	SOC_ENUM("ADC2 Capture Switch", in_ch2_en_enum),
	SOC_ENUM("ADC3 Capture Switch", in_ch3_en_enum),
	SOC_ENUM("ADC4 Capture Switch", in_ch4_en_enum),

	SOC_SINGLE_TLV("ADC1 Digital Capture Volume", TAC5X1X_ADCCH1C2,
			0, 0xff, 0, record_dig_vol_tlv),
	SOC_SINGLE_TLV("ADC2 Digital Capture Volume", TAC5X1X_ADCCH2C2,
			0, 0xff, 0, record_dig_vol_tlv),
	SOC_SINGLE_TLV("ADC3 Digital Capture Volume", TAC5X1X_ADCCH3C2,
			0, 0xff, 0, record_dig_vol_tlv),
	SOC_SINGLE_TLV("ADC4 Digital Capture Volume", TAC5X1X_ADCCH4C2,
			0, 0xff, 0, record_dig_vol_tlv),

	SOC_SINGLE_TLV("ADC1 Fine Capture Volume", TAC5X1X_ADCCH1C3,
			0, 0xff, 0, record_gain_cali_tlv),
	SOC_SINGLE_TLV("ADC2 Fine Capture Volume", TAC5X1X_ADCCH2C3,
			0, 0xff, 0, record_gain_cali_tlv),
	SOC_SINGLE_TLV("ADC3 Fine Capture Volume", TAC5X1X_ADCCH3C3,
			0, 0xff, 0, record_gain_cali_tlv),
	SOC_SINGLE_TLV("ADC4 Fine Capture Volume", TAC5X1X_ADCCH4C3,
			0, 0xff, 0, record_gain_cali_tlv),

	SOC_SINGLE_RANGE("ADC1 Phase Capture Volume", TAC5X1X_ADCCH1C4,
			2, 0, 63, 0),
	SOC_SINGLE_RANGE("ADC2 Phase Capture Volume", TAC5X1X_ADCCH2C4,
			2, 0, 63, 0),
	SOC_SINGLE_RANGE("ADC3 Phase Capture Volume", TAC5X1X_ADCCH3C4,
			2, 0, 63, 0),
	SOC_SINGLE_RANGE("ADC4 Phase Capture Volume", TAC5X1X_ADCCH4C4,
			2, 0, 63, 0),
};

static const struct snd_soc_dapm_widget tac5x1x_dapm_widgets[] = {

#if 1
	/* DACs */

	SND_SOC_DAPM_AIF_IN("ASI IN", "ASI Playback", 0, SND_SOC_NOPM, 0, 0),

	SND_SOC_DAPM_OUTPUT("OUT1"),
	SND_SOC_DAPM_OUTPUT("OUT2"),
	// SND_SOC_DAPM_OUTPUT("OUT2P"),
	// SND_SOC_DAPM_OUTPUT("OUT2M"),

	SND_SOC_DAPM_PGA("DAC Power", TAC5X1X_PWR_CFG, 6, 0, NULL, 0),

	SND_SOC_DAPM_MUX("OUT1x source", SND_SOC_NOPM, 0, 0,
			tac5x1x_dapm_out1_source_control),
	SND_SOC_DAPM_MUX("OUT2x source", SND_SOC_NOPM, 0, 0,
			tac5x1x_dapm_out2_source_control),

	SND_SOC_DAPM_MUX("OUT1x Driver", SND_SOC_NOPM, 0, 0,
			tac5x1x_dapm_out1_driver_control),
	SND_SOC_DAPM_MUX("OUT2x Driver", SND_SOC_NOPM, 0, 0,
			tac5x1x_dapm_out2_driver_control),

	SND_SOC_DAPM_DAC("Left DAC", "Left Playback", TAC5X1X_CH_EN, 0, 0),
	SND_SOC_DAPM_DAC("Right DAC", "Right Playback", TAC5X1X_CH_EN, 1, 0),

	// SND_SOC_DAPM_DAC("OUT1P_EN", "OUT1P Playback", TAC5X1X_CH_EN, 3, 0),
	// SND_SOC_DAPM_DAC("OUT1M_EN", "OUT1M Playback", TAC5X1X_CH_EN, 2, 0),
	// SND_SOC_DAPM_DAC("OUT2P_EN", "OUT2P Playback", TAC5X1X_CH_EN, 1, 0),
	// SND_SOC_DAPM_DAC("OUT2M_EN", "OUT2M Playback", TAC5X1X_CH_EN, 0, 0),

	SND_SOC_DAPM_SWITCH("ASI_RX_CH1_EN", SND_SOC_NOPM, 0, 0,
		&rx_ch1_asi_switch),
	SND_SOC_DAPM_SWITCH("ASI_RX_CH2_EN", SND_SOC_NOPM, 0, 0,
		&rx_ch2_asi_switch),
	// SND_SOC_DAPM_SWITCH("ASI_RX_CH3_EN", SND_SOC_NOPM, 0, 0,
	// 	&rx_ch3_asi_switch),
	// SND_SOC_DAPM_SWITCH("ASI_RX_CH4_EN", SND_SOC_NOPM, 0, 0,
	// 	&rx_ch4_asi_switch),

	SND_SOC_DAPM_MUX("Playback Decimation Filter", SND_SOC_NOPM, 0, 0,
			decimation_filter_playback_controls),

#endif

#if 1
	/* ADC */
	SND_SOC_DAPM_INPUT("IN1"),
	SND_SOC_DAPM_INPUT("IN2"),
	SND_SOC_DAPM_INPUT("IN3"),
	SND_SOC_DAPM_INPUT("IN4"),

	SND_SOC_DAPM_MUX("IN1 Source Mux", SND_SOC_NOPM, 0, 0,
			tac5x1x_dapm_in1_source_control),
	SND_SOC_DAPM_MUX("IN2 Source Mux", SND_SOC_NOPM, 0, 0,
			tac5x1x_dapm_in2_source_control),

	SND_SOC_DAPM_MUX("ADC1 Full-Scale", SND_SOC_NOPM, 0, 0,
			tac5x1x_dapm_adc1_fscale_control),
	SND_SOC_DAPM_MUX("ADC2 Full-Scale", SND_SOC_NOPM, 0, 0,
			tac5x1x_dapm_adc2_fscale_control),

	SND_SOC_DAPM_PGA("ADC Power", TAC5X1X_PWR_CFG, 7, 0, NULL, 0),
	SND_SOC_DAPM_MICBIAS("Mic Bias", TAC5X1X_PWR_CFG, 5, 0),

	SND_SOC_DAPM_ADC("CH1_ADC_EN", "CH1 Capture", TAC5X1X_CH_EN, 7, 0),
	SND_SOC_DAPM_ADC("CH2_ADC_EN", "CH2 Capture", TAC5X1X_CH_EN, 6, 0),
	SND_SOC_DAPM_ADC("CH3_ADC_EN", "CH3 Capture", TAC5X1X_CH_EN, 5, 0),
	SND_SOC_DAPM_ADC("CH4_ADC_EN", "CH4 Capture", TAC5X1X_CH_EN, 4, 0),

	SND_SOC_DAPM_SWITCH("ASI_TX_CH1_EN", SND_SOC_NOPM, 0, 0, &tx_ch1_asi_switch),
	SND_SOC_DAPM_SWITCH("ASI_TX_CH2_EN", SND_SOC_NOPM, 0, 0, &tx_ch2_asi_switch),
	// SND_SOC_DAPM_SWITCH("ASI_TX_CH3_EN", SND_SOC_NOPM, 0, 0, &tx_ch3_asi_switch),
	// SND_SOC_DAPM_SWITCH("ASI_TX_CH4_EN", SND_SOC_NOPM, 0, 0, &tx_ch4_asi_switch),

	SND_SOC_DAPM_AIF_OUT("AIF OUT", "ASI Capture", 0, SND_SOC_NOPM, 0, 0),

	SND_SOC_DAPM_MUX("ADC1 Analog Mic Resistor", SND_SOC_NOPM, 0, 0,
			adc1_resistor_controls),
	SND_SOC_DAPM_MUX("ADC2 Analog Mic Resistor", SND_SOC_NOPM, 0, 0,
			adc2_resistor_controls),

	// SND_SOC_DAPM_MUX("PDM Clk Div Select", SND_SOC_NOPM, 0, 0,
	// 		pdmclk_div_controls),

	SND_SOC_DAPM_MUX("Record Decimation Filter", SND_SOC_NOPM, 0, 0,
			decimation_filter_record_controls),

#endif
};

static const struct snd_soc_dapm_route tac5x1x_dapm_routes[] = {
	/* Left Output */
	/* Right Output */

	{"ASI_RX_CH1_EN", "Switch", "Left DAC"},
	{"ASI_RX_CH1_EN", "Switch", "Right DAC"},

	{"OUT1x source", "DAC + Analog Bypass Mix", "ASI_RX_CH1_EN"},
	{"OUT2x source", "DAC + Analog Bypass Mix", "ASI_RX_CH2_EN"},

	{"OUT1x source", "DAC -> OUTxP, INxP -> OUTxM", "ASI_RX_CH1_EN"},
	{"OUT2x source", "DAC -> OUTxP, INxP -> OUTxM", "ASI_RX_CH2_EN"},

	{"OUT1x source", "INxM -> OUTxP, DAC -> OUTxM", "ASI_RX_CH1_EN"},
	{"OUT2x source", "INxM -> OUTxP, DAC -> OUTxM", "ASI_RX_CH2_EN"},

	{"OUT1x Driver", "Line-out", "OUT1x source"},
	{"OUT2x Driver", "Line-out", "OUT2x source"},
	{"OUT1x Driver", "Headphone", "OUT1x source"},
	{"OUT2x Driver", "Headphone", "OUT2x source"},

	{"OUT1", NULL, "OUT1x Driver"},
	{"OUT2", NULL, "OUT1x Driver"},
	{"OUT1", NULL, "OUT2x Driver"},
	{"OUT2", NULL, "OUT2x Driver"},

	{"DAC Power", NULL, "ASI IN"},

	{"Playback Decimation Filter", "Linear Phase", "DAC Power"},
	{"Playback Decimation Filter", "Low Latency", "DAC Power"},
	{"Playback Decimation Filter", "Ultra-low Latency", "DAC Power"},

#if 0
	{"OUT1P", NULL, "OUT1P_EN"},
	{"OUT1M", NULL, "OUT1M_EN"},
	{"OUT2P", NULL, "OUT2P_EN"},
	{"OUT2M", NULL, "OUT2M_EN"},

	{"DAC Power", NULL, "OUT1P_EN"},
	{"DAC Power", NULL, "OUT1M_EN"},
	{"DAC Power", NULL, "OUT2P_EN"},
	{"DAC Power", NULL, "OUT2M_EN"},

	{"Playback Decimation Filter", "Linear Phase", "OUT1P_EN"},
	{"Playback Decimation Filter", "Low Latency", "OUT1P_EN"},
	{"Playback Decimation Filter", "Ultra-low Latency", "OUT1P_EN"},

	{"OUT1P_EN", NULL, "OUT1x Driver"},
	{"OUT1M_EN", NULL, "OUT1x Driver"},
	{"OUT2P_EN", NULL, "OUT2x Driver"},
	{"OUT2M_EN", NULL, "OUT2x Driver"},

	{"OUT1x Driver", "Line-out", "OUT1x source"},
	{"OUT2x Driver", "Line-out", "OUT2x source"},
	{"OUT1x Driver", "Headphone", "OUT1x source"},
	{"OUT2x Driver", "Headphone", "OUT2x source"},

	{"OUT1x source", "Analog Bypass", "IN1"},
	{"OUT1x source", "Analog Bypass", "IN2"},
	{"OUT2x source", "Analog Bypass", "IN3"},
	{"OUT2x source", "Analog Bypass", "IN4"},

	{"OUT1x source", "DAC + Analog Bypass Mix", "ASI_RX_CH1_EN"},
	{"OUT1x source", "DAC + Analog Bypass Mix", "IN1"},
	{"OUT2x source", "DAC + Analog Bypass Mix", "ASI_RX_CH2_EN"},
	{"OUT2x source", "DAC + Analog Bypass Mix", "IN2"},

	{"OUT1x source", "DAC -> OUTxP, INxP -> OUTxM", "ASI_RX_CH1_EN"},
	{"OUT1x source", "DAC -> OUTxP, INxP -> OUTxM", "IN1"},
	{"OUT2x source", "DAC -> OUTxP, INxP -> OUTxM", "ASI_RX_CH2_EN"},
	{"OUT2x source", "DAC -> OUTxP, INxP -> OUTxM", "IN2"},

	{"OUT1x source", "INxM -> OUTxP, DAC -> OUTxM", "IN1"},
	{"OUT1x source", "INxM -> OUTxP, DAC -> OUTxM", "ASI_RX_CH1_EN"},
	{"OUT2x source", "INxM -> OUTxP, DAC -> OUTxM", "IN2"},
	{"OUT2x source", "INxM -> OUTxP, DAC -> OUTxM", "ASI_RX_CH2_EN"},

	{"OUT1x source", "DAC Input", "ASI_RX_CH1_EN"},
	{"OUT2x source", "DAC Input", "ASI_RX_CH2_EN"},
	// {"OUT2x source", "DAC Input", "ASI_RX_CH3_EN"},
	// {"OUT2x source", "DAC Input", "ASI_RX_CH4_EN"},

	{"ASI_RX_CH1_EN", "Switch", "ASI"},
	{"ASI_RX_CH2_EN", "Switch", "ASI"},
	{"ASI_RX_CH3_EN", "Switch", "ASI"},
	{"ASI_RX_CH4_EN", "Switch", "ASI"},

#endif

#if 0
	{"PDM Clk Div Select", "2.8224 MHz or 3.072 MHz", "Record Decimation Filter"},
	{"PDM Clk Div Select", "1.4112 MHz or 1.536 MHz", "Record Decimation Filter"},
	{"PDM Clk Div Select", "705.6 kHz or 768 kHz", "Record Decimation Filter"},
	{"PDM Clk Div Select", "5.6448 MHz or 6.144 MHz", "Record Decimation Filter"},

	/* Mic input */

#endif
#if 1
	{"ASI_TX_CH1_EN", "Switch", "IN1"},
	{"ASI_TX_CH2_EN", "Switch", "IN2"},

	{"IN1 Source Mux", "Analog", "ASI_TX_CH1_EN"},
	{"IN2 Source Mux", "Analog", "ASI_TX_CH1_EN"},

	{"IN1 Source Mux", "PDM", "ASI_TX_CH2_EN"},
	{"IN2 Source Mux", "PDM", "ASI_TX_CH2_EN"},

	{"CH1_ADC_EN", NULL, "IN1 Source Mux"},
	{"CH2_ADC_EN", NULL, "IN2 Source Mux"},

	{"ADC1 Analog Mic Resistor", "5 kOhm", "CH1_ADC_EN"},
	{"ADC1 Analog Mic Resistor", "10 kOhm", "CH1_ADC_EN"},
	{"ADC1 Analog Mic Resistor", "40 kOhm", "CH1_ADC_EN"},

	{"ADC2 Analog Mic Resistor", "5 kOhm", "CH2_ADC_EN"},
	{"ADC2 Analog Mic Resistor", "10 kOhm", "CH2_ADC_EN"},
	{"ADC2 Analog Mic Resistor", "40 kOhm", "CH2_ADC_EN"},

	{"ADC1 Full-Scale", "1/2/5-VRMS", "ADC1 Analog Mic Resistor"},
	{"ADC1 Full-Scale", "2/4/10-VRMS", "ADC1 Analog Mic Resistor"},

	{"ADC2 Full-Scale", "1/2/5-VRMS", "ADC2 Analog Mic Resistor"},
	{"ADC2 Full-Scale", "2/4/10-VRMS", "ADC2 Analog Mic Resistor"},

	{"Mic Bias", NULL, "ADC1 Full-Scale"},
	{"Mic Bias", NULL, "ADC2 Full-Scale"},

	{"Record Decimation Filter", "Linear Phase", "Mic Bias"},
	{"Record Decimation Filter", "Low Latency", "Mic Bias"},
	{"Record Decimation Filter", "Ultra-low Latency", "Mic Bias"},

	{"ADC Power", NULL, "Record Decimation Filter"},
	{"AIF OUT", NULL, "ADC Power"},

#endif
};

static const struct reg_default tac5x1x_reg_defaults[] = {
	{TAC5X1X_PGSEL, 0x00},
	{TAC5X1X_INT, 0x10},
	{TAC5X1X_ADCCH1C0, 0x04},
	{TAC5X1X_ADCCH2C0, 0x04},
	{TAC5X1X_OUT1CFG0, 0x20},
	{TAC5X1X_OUT2CFG0, 0x20},
};

static int tac5x1x_pwr_ctrl(struct snd_soc_component *component, bool power_state)
{
	int pwr_ctrl = 0;
	int active_ctrl = 0;
	int ret = 0;
	struct tac5x1x_priv *tac5x1x = snd_soc_component_get_drvdata(component);

	if (power_state) {
		active_ctrl = TAC5X1X_VREF_SLEEP_ACTIVE_MASK;
		snd_soc_component_update_bits(component, TAC5X1X_VREFCFG,
				TAC5X1X_VREFCFG_MICBIAS_VAL_MASK,
				tac5x1x->micbias_vg << 2);
		snd_soc_component_update_bits(component, TAC5X1X_VREFCFG,
				TAC5X1X_VREFCFG_VREF_FSCALE_MASK,
				tac5x1x->vref_vg);
		
		// if (tac5x1x->adc_en)
		// 	pwr_ctrl |= TAC5X1X_PWR_CFG_ADC_PDZ;
		// if (tac5x1x->dac_en)
		// 	pwr_ctrl |= TAC5X1X_PWR_CFG_DAC_PDZ;
		// if (tac5x1x->micbias_en)
		// 	pwr_ctrl |= TAC5X1X_PWR_CFG_MICBIAS;
		if (tac5x1x->uad_en)
			pwr_ctrl |= TAC5X1X_PWR_CFG_UAD_EN;
		if (tac5x1x->vad_en)
			pwr_ctrl |= TAC5X1X_PWR_CFG_VAD_EN;
		if (tac5x1x->uag_en)
			pwr_ctrl |= TAC5X1X_PWR_CFG_UAG_EN;
	} else {
		active_ctrl = 0x0;
		pwr_ctrl &= 0;
	}

	ret = snd_soc_component_update_bits(component, TAC5X1X_VREF,
		TAC5X1X_VREF_SLEEP_ACTIVE_MASK,
		active_ctrl);
	if (ret < 0) {
		dev_err(tac5x1x->dev, "%s, device active or sleep failed!/n", __func__);
		goto out;
	}

	ret = snd_soc_component_update_bits(component, TAC5X1X_PWR_CFG,
		TAC5X1X_PWR_CFG_UAD_EN |
		TAC5X1X_PWR_CFG_UAG_EN | TAC5X1X_PWR_CFG_VAD_EN,
		pwr_ctrl);
	if (ret < 0)
		dev_err(tac5x1x->dev, "%s, Power control set failed!/n", __func__);
out:
	return ret;
}

static int tac5x1x_set_dai_sysclk(struct snd_soc_dai *codec_dai,
				  int clk_id, u32 freq, int dir)
{
#if 1
	struct snd_soc_component *component = codec_dai->component;
	struct tac5x1x_priv *tac5x1x = snd_soc_component_get_drvdata(component);
	struct clk *mclk;
	struct clk *pll;

	pll = devm_clk_get(component->dev, "pll");
	if (IS_ERR(pll))
		return PTR_ERR(pll);

	mclk = clk_get_parent(pll);
	tac5x1x->sysclk = freq;

	return clk_set_rate(mclk, freq);
#endif
	dev_err(tac5x1x->dev, "%s, go to here\n", __func__);
	return 0;
}

static int tac5x1x_set_dai_fmt(struct snd_soc_dai *codec_dai, u32 fmt)
{
	struct snd_soc_component *component = codec_dai->component;
	struct tac5x1x_priv *tac5x1x = snd_soc_component_get_drvdata(component);
	int iface_reg_1 = 0;
	int iface_reg_2 = 0;
	int iface_reg_3 = 0;
	int ret;

	/* set master/slave audio interface */
	switch (fmt & SND_SOC_DAIFMT_MASTER_MASK) {
	case SND_SOC_DAIFMT_CBM_CFM:
		iface_reg_1 |= TAC5X1X_PASI_MODE_MASK;
		break;
	case SND_SOC_DAIFMT_CBS_CFS:
		break;
	default:
		dev_err(component->dev, "%s: invalid DAI master/slave interface\n",
			__func__);
		return -EINVAL;
	}

	switch (fmt & SND_SOC_DAIFMT_FORMAT_MASK) {
	case SND_SOC_DAIFMT_I2S:
		iface_reg_2 |= TAC5X1X_PASI_FMT_I2S;
		break;
	case SND_SOC_DAIFMT_DSP_A:
		iface_reg_2 |= TAC5X1X_PASI_FMT_TDM;
		iface_reg_3 |= BIT(0); /* add offset 1 */
		break;
	case SND_SOC_DAIFMT_DSP_B:
		iface_reg_2 |= TAC5X1X_PASI_FMT_TDM;
		break;
	case SND_SOC_DAIFMT_LEFT_J:
		iface_reg_2 |= TAC5X1X_PASI_FMT_LJ;
		break;
	default:
		dev_err(component->dev, "%s: invalid DAI interface format\n", __func__);
		return -EINVAL;
	}

	ret = snd_soc_component_update_bits(component, TAC5X1X_CNTCLK2,
				TAC5X1X_PASI_MODE_MASK , iface_reg_1);
	snd_soc_component_update_bits(component, TAC5X1X_PASI0,
				TAC5X1X_PASI_FMT_MASK, iface_reg_2);
	snd_soc_component_update_bits(component, TAC5X1X_PASITX1,
				TAC5X1X_PASITX_OFFSET_MASK, iface_reg_3);
	snd_soc_component_update_bits(component, TAC5X1X_PASIRX0,
				TAC5X1X_PASIRX_OFFSET_MASK, iface_reg_3);
	dev_err(tac5x1x->dev, "%s, go to here\n", __func__);
	return 0;
}

static int tac5x1x_setup_clocks(struct snd_soc_component *component,
				u32 sample_rate, u32 channels,
				u32 bit_depth)
{
	struct tac5x1x_priv *tac5x1x = snd_soc_component_get_drvdata(component);
	//todo
	dev_err(tac5x1x->dev, "%s, go to here\n", __func__);
	return -EINVAL;
}

static int tac5x1x_hw_params(struct snd_pcm_substream *substream,
				 struct snd_pcm_hw_params *params,
				 struct snd_soc_dai *dai)
{
	struct snd_soc_component *component = dai->component;
	struct tac5x1x_priv *tac5x1x = snd_soc_component_get_drvdata(component);
	int sample_rate = 0;
	int word_length = 0;
	int ret;
	// int dacsetup_reg = 0;

	tac5x1x->pll_setup = false;
	switch (params_rate(params)) {
	case 44100:
		sample_rate |= TAC5X1X_PASI_RATE_44100;
		break;
	case 48000:
		sample_rate |= TAC5X1X_PASI_RATE_48000;
		break;
	default:
		/* manualy config pll */
		tac5x1x->pll_setup = true;
		break;
	}

	switch (params_physical_width(params)) {
	case 16:
		word_length |= TAC5X1X_WORD_LEN_16BITS;
		break;
	case 20:
		word_length |= TAC5X1X_WORD_LEN_20BITS;
		break;
	case 24:
		word_length |= TAC5X1X_WORD_LEN_24BITS;
		break;
	case 32:
		word_length |= TAC5X1X_WORD_LEN_32BITS;
		break;
	default:
		dev_err(tac5x1x->dev, "%s, set word length failed\n", __func__);
		return -EINVAL;
	}

	snd_soc_component_update_bits(component, TAC5X1X_CNTCLK2,
				TAC5X1X_ASI_RATE_MASK, sample_rate);
	snd_soc_component_update_bits(component, TAC5X1X_PASI0,
				TAC5X1X_PASI_DATALEN_MASK, word_length);

	if (tac5x1x->pll_setup)
		tac5x1x_setup_clocks(component, params_rate(params),
			     params_channels(params),
			     params_physical_width(params));

	tac5x1x->adc_en = 1;
	tac5x1x->dac_en = 1;

	tac5x1x_pwr_ctrl(component, true);

	dev_err(tac5x1x->dev, "%s, go to here\n", __func__);
	return 0;
}

#if 0
static int tac5x1x_dac_mute(struct snd_soc_dai *dai, int mute, int direction)
{
	struct snd_soc_component *component = dai->component;
	struct tac5x1x_priv *tac5x1x = snd_soc_component_get_drvdata(component);
	int ret = 0;

	mutex_lock(&tac5x1x->mutex);

	/* todo */

	mutex_unlock(&tac5x1x->mutex);

	return ret;
}
#endif

static int tac5x1x_set_bias_level(struct snd_soc_component *component,
				  enum snd_soc_bias_level level)
{
	struct tac5x1x_priv *tac5x1x = snd_soc_component_get_drvdata(component);
	int ret = 0;

	switch (level) {
	case SND_SOC_BIAS_ON:
		ret = tac5x1x_pwr_ctrl(component, true);
		if (ret < 0)
			dev_err(tac5x1x->dev, "%s, power up failed!/n", __func__);
		break;
	case SND_SOC_BIAS_PREPARE:
		break;
	case SND_SOC_BIAS_STANDBY:
		break;
	case SND_SOC_BIAS_OFF:
		ret = tac5x1x_pwr_ctrl(component, false);
		if (ret < 0)
			dev_err(tac5x1x->dev, "%s, power down failed!/n", __func__);
		break;
	}
out:
	return ret;
}

static const struct snd_soc_dai_ops tac5x1x_ops = {
	.hw_params = tac5x1x_hw_params,
	// .mute_stream = tac5x1x_dac_mute,
	.set_fmt = tac5x1x_set_dai_fmt,
	.set_sysclk = tac5x1x_set_dai_sysclk,
	.no_capture_mute = 1,
};

static struct snd_soc_dai_driver tac5x1x_dai = {
	.name = "tac5x1x-hifi",
	.playback = {
			 .stream_name = "Playback",
			 .channels_min = 1,
			 .channels_max = 4,
			 .rates = TAC5X1X_RATES,
			 .formats = TAC5X1X_FORMATS,},
	.capture = {
			.stream_name = "Capture",
			.channels_min = 1,
			.channels_max = 4,
			.rates = TAC5X1X_RATES,
			.formats = TAC5X1X_FORMATS,},
	.ops = &tac5x1x_ops,
	.symmetric_rate = 1,
};

static void tac5x1x_setup_gpios(struct snd_soc_component *component)
{
	struct tac5x1x_priv *tac5x1x = snd_soc_component_get_drvdata(component);

	/* setup GPIO functions */
	/* GPIO1 */
	if (tac5x1x->gpio_setup->gpio_func[0] <= TAC5X1X_GPIO_DAISY_OUT &&
		tac5x1x->gpio_setup->gpio_drv[0] <= TAC5X1X_GPIO_DRV_HIZAH) {
		snd_soc_component_update_bits(component, TAC5X1X_GPIO1,
			TAC5X1X_GPIOx_CFG_MASK,
			tac5x1x->gpio_setup->gpio_func[0] << 4);
		snd_soc_component_update_bits(component, TAC5X1X_GPIO1,
			TAC5X1X_GPIOx_DRV_MASK,
			tac5x1x->gpio_setup->gpio_drv[0]);
		if (tac5x1x->gpio_setup->gpio_func[0] == TAC5X1X_GPIO_GPI)
			snd_soc_add_component_controls(component, tac5x1x_GPIO1_I,
				ARRAY_SIZE(tac5x1x_GPIO1_I));
		else if (tac5x1x->gpio_setup->gpio_func[0] == TAC5X1X_GPIO_GPO)
			snd_soc_add_component_controls(component, tac5x1x_GPIO1_O,
				ARRAY_SIZE(tac5x1x_GPIO1_O));
	}
	/* GPIO2 */
	if (tac5x1x->gpio_setup->gpio_func[1] <= TAC5X1X_GPIO_DAISY_OUT &&
		tac5x1x->gpio_setup->gpio_drv[1] <= TAC5X1X_GPIO_DRV_HIZAH) {
		snd_soc_component_update_bits(component, TAC5X1X_GPIO2,
			TAC5X1X_GPIOx_CFG_MASK,
			tac5x1x->gpio_setup->gpio_func[1] << 4);
		snd_soc_component_update_bits(component, TAC5X1X_GPIO2,
			TAC5X1X_GPIOx_DRV_MASK,
			tac5x1x->gpio_setup->gpio_drv[1]);
		if (tac5x1x->gpio_setup->gpio_func[1] == TAC5X1X_GPIO_GPI)
			snd_soc_add_component_controls(component, tac5x1x_GPIO2_I,
				ARRAY_SIZE(tac5x1x_GPIO2_I));
		else if (tac5x1x->gpio_setup->gpio_func[1] == TAC5X1X_GPIO_GPO)
			snd_soc_add_component_controls(component, tac5x1x_GPIO2_O,
				ARRAY_SIZE(tac5x1x_GPIO2_O));
	}
	/* GPO1 */
	if (tac5x1x->gpio_setup->gpio_func[2] <= TAC5X1X_GPIO_DAISY_OUT &&
		tac5x1x->gpio_setup->gpio_drv[2] <= TAC5X1X_GPIO_DRV_HIZAH) {
		snd_soc_component_update_bits(component, TAC5X1X_GPIO2,
			TAC5X1X_GPIOx_CFG_MASK,
			tac5x1x->gpio_setup->gpio_func[2] << 4);
		snd_soc_component_update_bits(component, TAC5X1X_GPIO2,
			TAC5X1X_GPIOx_DRV_MASK,
			tac5x1x->gpio_setup->gpio_drv[2]);
		if (tac5x1x->gpio_setup->gpio_func[2] == TAC5X1X_GPIO_GPO)
			snd_soc_add_component_controls(component, tac5x1x_GPO1,
				ARRAY_SIZE(tac5x1x_GPO1));
	}
	/* GPI1 */
	if (tac5x1x->gpio_setup->gpio_func[3]) {
		snd_soc_component_update_bits(component, TAC5X1X_GPI1,
			TAC5X1X_GPI1_CFG_MASK, TAC5X1X_GPI1_CFG_MASK);
		snd_soc_add_component_controls(component, tac5x1x_GPI1,
			ARRAY_SIZE(tac5x1x_GPI1));
	}
}

static int tac5x1x_reset(struct snd_soc_component *component)
{
	int ret = 0;
	int index, reg, val;

	ret = snd_soc_component_write(component, TAC5X1X_RESET, 1);
	if (ret < 0)
		goto out;
	/* 8.4.2: wait >= 10 ms after entering sleep mode. */
	usleep_range(10000, 100000);

	for (index = 0; index < ARRAY_SIZE(tac5x1x_reg_defaults); index++) {
		ret = snd_soc_component_write(component,
			tac5x1x_reg_defaults[index].reg,
			tac5x1x_reg_defaults[index].def);
		if (ret < 0)
			goto out;
	}

out:
	return ret;
}

static int tac5x1x_add_controls(struct snd_soc_component *component)
{
	return 0;
}

static int tac5x1x_add_widgets(struct snd_soc_component *component)
{
	return 0;
}

static int tac5x1x_component_probe(struct snd_soc_component *component)
{
	struct tac5x1x_priv *tac5x1x = snd_soc_component_get_drvdata(component);
	int ret;

	// ret = tac5x1x_add_controls(component);
	// if (ret < 0)
	// 	return ret;

	// ret = tac5x1x_add_widgets(component);
	// if (ret < 0)
	// 	return ret;

	ret = tac5x1x_reset(component);
	if (ret < 0) {
		dev_err(tac5x1x->dev, "%s, device reset failed\n", __func__);
		goto out;
	}

	if (tac5x1x->gpio_setup)
		tac5x1x_setup_gpios(component);

#ifdef TAC5X1X_FIRMWARE
//todo
	ret = request_firmware_nowait(THIS_MODULE, FW_ACTION_UEVENT,
		TAC5X1X_FIRMWARE, tac5x1x->dev, GFP_KERNEL, tac5x1x,
		NULL);
	if (ret < 0)
		dev_err(tas_priv->dev, "request_firmware_nowait err:0x%08x\n",
			ret);
#endif

	// tac5x1x->dac_dig_vol[0] =
	// 	snd_soc_component_read(component, TAC5X1X_DACCH1A0);
	// tac5x1x->dac_dig_vol[1] =
	// 	snd_soc_component_read(component, TAC5X1X_DACCH1B0);
	// tac5x1x->dac_dig_vol[2] =
	// 	snd_soc_component_read(component, TAC5X1X_DACCH2A0);
	// tac5x1x->dac_dig_vol[3] =
	// 	snd_soc_component_read(component, TAC5X1X_DACCH2B0);

out:
	return ret;
}

#ifdef CONFIG_PM
static int tac5x1x_soc_suspend(struct snd_soc_component *component)
{
	struct tac5x1x_priv *tac5x1x = snd_soc_component_get_drvdata(component);
	regulator_disable(tac5x1x->supply_avdd);
	regulator_disable(tac5x1x->supply_iovdd);
	return 0;
}

static int tac5x1x_soc_resume(struct snd_soc_component *component)
{
	struct tac5x1x_priv *tac5x1x = snd_soc_component_get_drvdata(component);
	regulator_enable(tac5x1x->supply_avdd);
	regulator_enable(tac5x1x->supply_iovdd);
	return 0;
}
#else
#define tac5x1x_soc_suspend	NULL
#define tac5x1x_soc_resume	NULL
#endif /* CONFIG_PM */

static const struct snd_soc_component_driver soc_component_dev_tac5x1x = {
	.probe				= tac5x1x_component_probe,
	.set_bias_level		= tac5x1x_set_bias_level,
	.suspend			= tac5x1x_soc_suspend,
	.resume				= tac5x1x_soc_resume,
	.controls			= tac5x1x_snd_controls,
	.num_controls		= ARRAY_SIZE(tac5x1x_snd_controls),
	.dapm_widgets		= tac5x1x_dapm_widgets,
	.num_dapm_widgets	= ARRAY_SIZE(tac5x1x_dapm_widgets),
	.dapm_routes		= tac5x1x_dapm_routes,
	.num_dapm_routes	= ARRAY_SIZE(tac5x1x_dapm_routes),
	.suspend_bias_off	= 1,
	.idle_bias_on		= 1,
	.use_pmdown_time	= 1,
	.endianness			= 1,
};

static int tac5x1x_parse_dt(struct tac5x1x_priv *tac5x1x,
		struct device_node *np)
{
	struct tac5x1x_setup_gpio *tac5x1x_setup;
	int vref_value = TAC5X1X_VERF_2_5V;
	int micbias_value = TAC5X1X_MICBIAS_VREF;

	// int ret;

	tac5x1x_setup = devm_kzalloc(tac5x1x->dev, sizeof(*tac5x1x_setup),
							GFP_KERNEL);
	if (!tac5x1x_setup)
		return -ENOMEM;

	// ret = of_property_match_string(np, "clock-names", "mclk");
	// aic32x4->mclk_name = of_clk_get_parent_name(np, ret);
	// tac5x1x->micpga_routing = 0;

	fwnode_property_read_u32(tac5x1x->dev->fwnode, "vref",
				 &vref_value);
	fwnode_property_read_u32(tac5x1x->dev->fwnode, "micbias-vg",
				 &micbias_value);

	if (micbias_value == TAC5X1X_MICBIAS_AVDD) {
		tac5x1x->micbias_vg = micbias_value;
		tac5x1x->vref_vg = 0;
		tac5x1x->micbias_en = true;
	} else {
		switch (vref_value) {
		case TAC5X1X_VERF_2_75V:
		case TAC5X1X_VERF_2_5V:
			switch (micbias_value) {
			case TAC5X1X_MICBIAS_VREF:
			case TAC5X1X_MICBIAS_0_5VREF:
				tac5x1x->micbias_vg = micbias_value;
				break;
			default:
				dev_err(tac5x1x->dev, "Bad tac5x1x-micbias-vg value %d\n",
					micbias_value);
				tac5x1x->micbias_vg = TAC5X1X_MICBIAS_AVDD;
				break;
			}
			tac5x1x->vref_vg = vref_value;
			tac5x1x->micbias_en = true;
			break;
		case TAC5X1X_VERF_1_375V:
			if (micbias_value == TAC5X1X_MICBIAS_VREF)
				tac5x1x->micbias_vg = micbias_value;

			else {
				dev_err(tac5x1x->dev, "Bad tac5x1x-micbias-vg value %d\n",
					micbias_value);
				tac5x1x->micbias_vg = TAC5X1X_MICBIAS_AVDD;
			}
			tac5x1x->micbias_en = true;
			tac5x1x->vref_vg = vref_value;
			break;
		default:
			dev_err(tac5x1x->dev, "Bad tac5x1x-vref-vg value %d\n",
				vref_value);
			tac5x1x->vref_vg = TAC5X1X_VERF_2_5V;
			tac5x1x->micbias_vg = TAC5X1X_MICBIAS_AVDD;
			tac5x1x->micbias_en = true;
			break;
		}
	}

	if (fwnode_property_read_u32_array(tac5x1x->dev->fwnode, "gpios-func",
		tac5x1x_setup->gpio_func, 4) >= 0)
			tac5x1x->gpio_setup = tac5x1x_setup;
	dev_err(tac5x1x->dev, "%s,%d,%d,%d,%d\n", __func__,
		tac5x1x_setup->gpio_func[0],
		tac5x1x_setup->gpio_func[1],
		tac5x1x_setup->gpio_func[2],
		tac5x1x_setup->gpio_func[3]);
	return 0;
}

static void tac5x1x_disable_regulators(struct tac5x1x_priv *tac5x1x)
{
	if (!IS_ERR(tac5x1x->supply_iovdd))
		regulator_disable(tac5x1x->supply_iovdd);

	if (!IS_ERR(tac5x1x->supply_avdd))
		regulator_disable(tac5x1x->supply_avdd);
}

static int tac5x1x_setup_regulators(struct device *dev,
		struct tac5x1x_priv *tac5x1x)
{
	int ret = 0;

	tac5x1x->supply_iovdd = devm_regulator_get(dev, "iovdd");
	tac5x1x->supply_avdd = devm_regulator_get(dev, "avdd");

	/* Check if the regulator requirements are fulfilled */

	if (IS_ERR(tac5x1x->supply_iovdd)) {
		dev_err(dev, "Missing supply 'iovdd'\n");
		return PTR_ERR(tac5x1x->supply_iovdd);
	}

	if (IS_ERR(tac5x1x->supply_avdd)) {
		dev_err(dev, "Missing supply 'avdd'\n");
		return PTR_ERR(tac5x1x->supply_avdd);
	}

	ret = regulator_enable(tac5x1x->supply_iovdd);
	if (ret) {
		dev_err(dev, "Failed to enable regulator iovdd\n");
		goto error_supply;
	}

	ret = regulator_enable(tac5x1x->supply_avdd);
	if (ret) {
		dev_err(dev, "Failed to enable regulator avdd\n");
		goto error_supply;
	}

	return 0;

error_supply:
	regulator_disable(tac5x1x->supply_avdd);
	regulator_disable(tac5x1x->supply_iovdd);
	return ret;
}

int tac5x1x_probe(struct device *dev, struct regmap *regmap)
{
	struct tac5x1x_priv *tac5x1x;
	struct device_node *np = dev->of_node;
	int ret;

	if (IS_ERR(regmap))
		return PTR_ERR(regmap);

	tac5x1x = devm_kzalloc(dev, sizeof(struct tac5x1x_priv),
				   GFP_KERNEL);
	if (tac5x1x == NULL)
		return -ENOMEM;

	tac5x1x->dev = dev;
	dev_set_drvdata(dev, tac5x1x);

	if (np) {
		ret = tac5x1x_parse_dt(tac5x1x, np);
		if (ret) {
			dev_err(dev, "Failed to parse DT node\n");
			return ret;
		}
	} else
		dev_err(dev, "%s: Fail to get device node\n", __func__);

	ret = tac5x1x_setup_regulators(dev, tac5x1x);
	if (ret) {
		dev_err(dev, "Failed to setup regulators\n");
		return ret;
	}

	ret = devm_snd_soc_register_component(dev,
			&soc_component_dev_tac5x1x, &tac5x1x_dai, 1);
	if (ret) {
		dev_err(dev, "Failed to register component\n");
		goto err_disable_regulators;
	}

	return 0;

err_disable_regulators:
	tac5x1x_disable_regulators(tac5x1x);

	return ret;
}
EXPORT_SYMBOL(tac5x1x_probe);

int tac5x1x_remove(struct device *dev)
{
	struct tac5x1x_priv *tac5x1x = dev_get_drvdata(dev);

	tac5x1x_disable_regulators(tac5x1x);

	return 0;
}
EXPORT_SYMBOL(tac5x1x_remove);

MODULE_DESCRIPTION("ASoC tac5x1x codec driver");
MODULE_AUTHOR("Kevin Lu <kevin-lu@ti.com>");
MODULE_LICENSE("GPL");
