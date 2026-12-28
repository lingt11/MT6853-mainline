// SPDX-License-Identifier: GPL-2.0-only
/* Redmi cannon V11 only: PMIF SWINF2 has no other active kernel client. */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/of.h>
#include <linux/power_supply.h>
#include <linux/delay.h>
#include <linux/mutex.h>

static DEFINE_MUTEX(lock);
static void __iomem *pm;
static struct device *parent;
static struct power_supply *bat, *usb;
static bool publish = true;
module_param(publish, bool, 0400);

/* Serialized by lock after probe. Only drain our own timed-out SWINF2 read. */
static bool pending_read;

static int idle(void)
{
	u32 v;
	int ret;

	if (pending_read) {
		ret = readl_poll_timeout(pm+0xca8, v,
					 (v & 14) == 12 || (v & 0x800e) == 0x8000,
					 10, 2000);
		if (ret)
			return ret;
		if ((v & 14) == 12)
			writel(1, pm+0xca4);
		pending_read = false;
	}
	return readl_poll_timeout(pm+0xca8, v, (v & 0x800e) == 0x8000, 10, 2000);
}

static int rd(u16 reg)
{
	u32 v;
	int ret = idle();

	if (ret)
		return ret;
	writel(reg, pm+0xc80);
	if (readl_poll_timeout(pm+0xca8, v, (v & 14) == 12, 10, 2000)) {
		pending_read = true;
		return -ETIMEDOUT;
	}
	v = readl(pm+0xc94) & 0xffff;
	writel(1, pm+0xca4);
	return v;
}

#include "regmap.inc"
#include "irq.inc"

static int adc(int ch)
{
	int i, v;
	if (ch != 0 && ch != 3 && ch != 11)
		return -EINVAL;
	if (idle())
		return -EBUSY;
	/* Only AUXADC_RQST0, one-shot measurement. */
	writel(BIT(ch), pm+0xc84);
	writel(BIT(29) | 0x1108, pm+0xc80);
	usleep_range(1500, 2000);
	for (i = 0; i < 60; i++) {
		v = rd(0x1088 + 2*ch);
		if (v < 0)
			return v;
		if (v & BIT(15))
			return v & (ch ? 4095 : 32767);
		usleep_range(100, 200);
	}
	return -ETIMEDOUT;
}

static int temp10(int ntc, int ref)
{
	static const int ohm[] = {4251000,3005000,2149000,1554000,1135000,
		837800,624100,469100,355600,271800,209400,162500,127000,100000,
		79230,63180,50680,40900,33190,27090,22220};
	int i, r;
	if (ref < 2276 || ref > 2731 || ntc <= 0 || ntc >= ref)
		return INT_MIN;
	r = 100000 * ntc / (ref - ntc);
	if (r > ohm[0])
		return INT_MIN;
	for (i = 1; i < ARRAY_SIZE(ohm); i++)
		if (r >= ohm[i])
			return -400 + 50*(i-1) + (ohm[i-1]-r)*50/(ohm[i-1]-ohm[i]);
	return INT_MIN;
}
/* FGADC_CON1: only sample/clear latch. Never set counter reset bits. */
static int latch(u16 bits)
{
	if ((bits & ~0x39) || idle())
		return -EBUSY;
	writel(bits, pm+0xc84);
	writel(BIT(29) | 0xd0a, pm+0xc80);
	return idle();
}

static int wait_latch(bool ready)
{
	int i, v;
	for (i=0; i<40; i++) {
		v=rd(0xd0a);
		if (v<0) return v;
		if (!!(v & BIT(15)) == ready) return 0;
		usleep_range(50,100);
	}
	return -ETIMEDOUT;
}

static int sample_current(int *ua, s32 *car)
{
	int base=rd(0xd0a), v, raw=-1, err, release;
	int lo = 0, hi = 0;

	if (base<0 || (base & ~0x30)) return -EBUSY;
	v=rd(0xd08);
	if (v<0 || !(v&1)) return -ENODATA;
	err=latch(base|1);
	if (!err) err=wait_latch(true);
	if (!err) raw=rd(0xd8a);
	if (!err && raw >= 0 && car) {
		/* MT6359P vendor gauge reads both CAR words while latched. */
		lo = rd(0xd16);
		hi = rd(0xd18);
	}
	release=latch(base|9);
	release|=latch(base|8);
	release|=wait_latch(false);
	release|=latch(base);
	if (release || err || raw < 0 || lo < 0 || hi < 0)
		return -EIO;
	if (car)
		*car = (s32)((u32)hi << 16 | lo);
	if (raw>32767) raw-=65535;
	/* This board has 5 mOhm shunt and CAR_TUNE_VALUE=100. */
	*ua=div_s64((s64)raw*610352,1000);
	return 0;
}

static int get(struct power_supply *psy, enum power_supply_property prop,
	       union power_supply_propval *val)
{
	int v, t, ref, ua, err = 0;
	mutex_lock(&lock);
	switch (prop) {
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		err=sample_current(&val->intval, NULL);
		break;
	case POWER_SUPPLY_PROP_POWER_NOW:
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		v = adc(0);
		if (v < 13000 || v > 24500)
			err = -ENODATA;
		else {
			int uv = (u64)v * 6300000 >> 15;

			if (prop == POWER_SUPPLY_PROP_VOLTAGE_NOW)
				val->intval = uv;
			else {
				/* Net battery power in uW, positive into the cell. */
				err = sample_current(&ua, NULL);
				if (!err)
					val->intval = div_s64((s64)uv * ua, 1000000);
			}
		}
		break;
	case POWER_SUPPLY_PROP_ONLINE:
		v = rd(0xa88);
		if (v < 0)
			err = v;
		else
			val->intval = v & 1;
		break;
	case POWER_SUPPLY_PROP_TEMP:
		t = adc(3);
		ref = adc(11);
		val->intval = temp10(t, ref);
		if (val->intval == INT_MIN)
			err = -ENODATA;
		break;
	default:
		err = -EINVAL;
	}
	mutex_unlock(&lock);
	return err;
}
static const enum power_supply_property bp[] = {
	POWER_SUPPLY_PROP_VOLTAGE_NOW, POWER_SUPPLY_PROP_TEMP, POWER_SUPPLY_PROP_CURRENT_NOW,
	POWER_SUPPLY_PROP_POWER_NOW
};
static const enum power_supply_property usb_props[] = { POWER_SUPPLY_PROP_ONLINE };
static const struct power_supply_desc bdesc = {
	.name="battery", .type=POWER_SUPPLY_TYPE_BATTERY, .get_property=get,
	.properties=bp, .num_properties=ARRAY_SIZE(bp)
};
static const struct power_supply_desc udesc = {
	.name="usb", .type=POWER_SUPPLY_TYPE_USB, .get_property=get,
	.usb_types = BIT(POWER_SUPPLY_USB_TYPE_UNKNOWN) | BIT(POWER_SUPPLY_USB_TYPE_SDP) |
		     BIT(POWER_SUPPLY_USB_TYPE_DCP) | BIT(POWER_SUPPLY_USB_TYPE_CDP),
	.properties=usb_props, .num_properties=ARRAY_SIZE(usb_props)
};
static void cleanup(void)
{
	stop_irq();
	if (!IS_ERR_OR_NULL(usb)) power_supply_unregister(usb);
	if (!IS_ERR_OR_NULL(bat)) power_supply_unregister(bat);
	if (!IS_ERR_OR_NULL(pmic_map)) regmap_exit(pmic_map);
	if (!IS_ERR_OR_NULL(parent)) root_device_unregister(parent);
	if (pm) iounmap(pm);
}
static void conn_snapshot(void);
static int register_vcn(void);
static int register_dvfs(void);
static int __init start(struct platform_device *pdev)
{
	int v,t,r,c,err=-ENODEV;
	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	pm=ioremap(0x10026000,4096);
	if (!pm) return -ENOMEM;
	if (rd(8) != 0x5930) goto fail;
	conn_snapshot();
	pr_info("cannon-battery: FG_CON0=%x FG_CON1=%x\n",rd(0xd08),rd(0xd0a));
	v=adc(0);
	t=adc(3);
	r=adc(11);
	c=rd(0xa88);
	pr_info("cannon-battery: adc0=%d adc3=%d adc11=%d chr=%d temp10=%d\n",
		v,t,r,c,temp10(t,r));
	if (!publish) {
		pmic_map = regmap_init(NULL, NULL, NULL, &pmic_cfg);
		if (IS_ERR(pmic_map)) { err = PTR_ERR(pmic_map); goto fail; }
		return 0;
	}
	if (v<13000 || v>24500 || c<0) goto fail;
	parent=root_device_register("cannon_battery");
	if (IS_ERR(parent)) { err=PTR_ERR(parent); goto fail; }
	pmic_map = regmap_init(parent, NULL, NULL, &pmic_cfg);
	if (IS_ERR(pmic_map)) { err = PTR_ERR(pmic_map); goto fail; }
	bat=power_supply_register(parent,&bdesc,NULL);
	if (IS_ERR(bat)) { err=PTR_ERR(bat); goto fail; }
	usb=power_supply_register(parent,&udesc,NULL);
	if (IS_ERR(usb)) { err=PTR_ERR(usb); goto fail; }
	err = register_vcn();
	if (err) goto fail;
	err = register_dvfs();
	if (err) goto fail;
	if (setup_irq())
		pr_info("cannon-pmic: defer EINT118 to first consumer\n");
	return 0;
fail:
	cleanup();
	return err;
}
static void cannon_remove(struct platform_device *pdev)
{
	cleanup();
}

static const struct of_device_id cannon_match[] = {
	{ .compatible = "xiaomi,cannon-pmic" }, {}
};
MODULE_DEVICE_TABLE(of, cannon_match);

static struct platform_driver cannon_driver = {
	.driver = {
		.name = "cannon-pmic",
		.of_match_table = cannon_match,
		.suppress_bind_attrs = true,
	},
	.remove = cannon_remove,
};
module_platform_driver_probe(cannon_driver, start);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MT6359P ADC telemetry");

/* Use the same SWINF2 lock as the ADC and fuel gauge. */
static int write_conn(u16 addr, u16 data)
{
	int ret = idle();

	if (ret)
		return ret;
	writel(data, pm + 0xc84);
	writel(BIT(29) | addr, pm + 0xc80);
	return idle();
}

static int conn_bits(u16 addr, u16 mask, u16 data)
{
	int old = rd(addr), ret;

	if (old < 0)
		return old;
	if ((old & mask) == data)
		return 0;
	ret = write_conn(addr, (old & ~mask) | data);
	if (ret)
		return ret;
	ret = rd(addr);
	if (ret < 0)
		return ret;
	return (ret & mask) == data ? 0 : -EIO;
}

int cannon_pmic_read16(u16 reg);
int cannon_pmic_write16(u16 addr, u16 data);
int cannon_pmic_read_current_car(int *ua, s32 *car);
int cannon_pmic_read_current_car(int *ua, s32 *car)
{
	int ret;

	mutex_lock(&lock);
	ret = sample_current(ua, car);
	mutex_unlock(&lock);
	return ret;
}
EXPORT_SYMBOL_GPL(cannon_pmic_read_current_car);

int cannon_pmic_read16(u16 reg)
{
	unsigned int val;
	int ret = regmap_read(pmic_map, reg, &val);

	return ret ? ret : (int)val;
}
EXPORT_SYMBOL_GPL(cannon_pmic_read16);

int cannon_pmic_write16(u16 addr, u16 data)
{
	return regmap_write(pmic_map, addr, data);
}
EXPORT_SYMBOL_GPL(cannon_pmic_write16);

static int conn_lp(u16 mode_reg, u16 en_reg, int user, int mode, u8 en, u8 cfg)
{
	int ret = 0;

	if ((user != 0 && (user < 4 || user > 7)) || (unsigned int)mode > 1 ||
	    en > 1 || cfg > 1)
		return -EINVAL;
	mutex_lock(&lock);
	if (!user)
		ret = conn_bits(mode_reg, BIT(10), mode << 10);
	if (!ret)
		ret = conn_bits(en_reg, BIT(user), en << user);
	if (!ret)
		ret = conn_bits(en_reg + 6, BIT(user), cfg << user);
	mutex_unlock(&lock);
	if (ret)
		pr_err_ratelimited("cannon: VCN LP %x failed %d\n", en_reg, ret);
	return ret;
}

#define VCN_API(name, rail) \
int name(int user, int mode, unsigned char en, unsigned char cfg); \
int name(int user, int mode, unsigned char en, unsigned char cfg) \
{ \
	return conn_lp(PMIC_RG_LDO_##rail##_OP_MODE_ADDR, \
		MT6359_LDO_##rail##_OP_EN, user, mode, en, cfg); \
} \
EXPORT_SYMBOL_GPL(name)

VCN_API(connectivity_export_pmic_ldo_vcn13_lp, VCN13);
VCN_API(connectivity_export_pmic_ldo_vcn18_lp, VCN18);
VCN_API(connectivity_export_pmic_ldo_vcn33_1_lp, VCN33_1);
VCN_API(connectivity_export_pmic_ldo_vcn33_2_lp, VCN33_2);

void connectivity_export_pmic_set_register_value(int flag, unsigned int value);
void connectivity_export_pmic_set_register_value(int flag, unsigned int value)
{
	int ret = -EINVAL;

	mutex_lock(&lock);
	switch (flag) {
#define LP_FIELD(id) case id: if (value <= 1) ret = conn_bits(id##_ADDR, BIT(1), value << 1); break
	LP_FIELD(PMIC_RG_LDO_VCN13_LP);
	LP_FIELD(PMIC_RG_LDO_VCN18_LP);
	LP_FIELD(PMIC_RG_LDO_VCN33_1_LP);
	LP_FIELD(PMIC_RG_LDO_VCN33_2_LP);
#undef LP_FIELD
	case PMIC_RG_VCN13_VOCAL:
		if (!value || value == 2)
			ret = conn_bits(PMIC_RG_VCN13_VOCAL_ADDR,
				PMIC_RG_VCN13_VOCAL_MASK << PMIC_RG_VCN13_VOCAL_SHIFT,
				value << PMIC_RG_VCN13_VOCAL_SHIFT);
		break;
	case PMIC_RG_BUCK_VS2_VOTER_EN_SET:
	case PMIC_RG_BUCK_VS2_VOTER_EN_CLR:
		if (value == BIT(4))
			ret = write_conn(flag == PMIC_RG_BUCK_VS2_VOTER_EN_SET ?
				PMIC_RG_BUCK_VS2_VOTER_EN_SET_ADDR :
				PMIC_RG_BUCK_VS2_VOTER_EN_CLR_ADDR, value);
		break;
	}
	mutex_unlock(&lock);
	if (ret)
		pr_err_ratelimited("cannon: VCN field %d failed %d\n", flag, ret);
}
EXPORT_SYMBOL_GPL(connectivity_export_pmic_set_register_value);

static void conn_snapshot(void)
{
	void __iomem *infra, *spm;
	int val;
#define SAMPLE(id) do { val = rd(PMIC_RG_LDO_##id##_ADDR); \
	pr_info("cannon-vcn: " #id "=%d\n", val < 0 ? val : \
	((val >> PMIC_RG_LDO_##id##_SHIFT) & 1)); } while (0)
	mutex_lock(&lock);
	SAMPLE(VCN13_EN);
	SAMPLE(VCN18_EN);
	SAMPLE(VCN33_1_EN_0);
	SAMPLE(VCN33_1_EN_1);
	SAMPLE(VCN33_2_EN_1);
	mutex_unlock(&lock);
#undef SAMPLE
	infra = ioremap(0x10001000, 4096);
	spm = ioremap(0x10006000, 4096);
	if (infra && spm)
		pr_info("cannon-vcn: ccif4_ap_gate=%u conn_status=%u/%u\n",
			!!(readl(infra + 0xc8) & BIT(28)),
			!!(readl(spm + 0x16c) & BIT(1)),
			!!(readl(spm + 0x170) & BIT(1)));
	if (infra)
		iounmap(infra);
	if (spm)
		iounmap(spm);
}

#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
struct vcn {
	const char *name;
	u16 en, shift, sel;
	const unsigned int *uv;
	unsigned int n;
	struct regulator_desc desc;
	struct regulator_consumer_supply consumer;
	struct regulator_init_data data;
};
static const unsigned int uv13[] = {900000,1000000,0,1200000,1300000};
static const unsigned int uv18[] = {1800000};
static const unsigned int uv33[] = {[9]=2800000,[13]=3300000,[14]=3400000,[15]=3500000};
#define RAIL(n, field, selreg, table) { n, PMIC_RG_LDO_##field##_ADDR, \
	PMIC_RG_LDO_##field##_SHIFT, selreg, table, ARRAY_SIZE(table) }
static struct vcn rails[] = {
	RAIL("vcn13", VCN13_EN, PMIC_RG_VCN13_VOSEL_ADDR, uv13),
	RAIL("vcn18", VCN18_EN, 0, uv18),
	RAIL("vcn33_1_bt", VCN33_1_EN_0, PMIC_RG_VCN33_1_VOSEL_ADDR, uv33),
	RAIL("vcn33_1_wifi", VCN33_1_EN_1, PMIC_RG_VCN33_1_VOSEL_ADDR, uv33),
	RAIL("vcn33_2_wifi", VCN33_2_EN_1, PMIC_RG_VCN33_2_VOSEL_ADDR, uv33),
};
static int vcn_state(struct regulator_dev *r)
{
	struct vcn *v = rdev_get_drvdata(r);
	int s;

	mutex_lock(&lock);
	s = rd(v->en);
	mutex_unlock(&lock);
	return s < 0 ? s : !!(s & BIT(v->shift));
}
static int vcn_switch(struct regulator_dev *r, bool on)
{
	struct vcn *v = rdev_get_drvdata(r);
	int ret;

	mutex_lock(&lock);
	if (on && v->sel) {
		int val = rd(v->sel);
		if (val < 0) {
			ret = val;
			goto done;
		}
		val = (val >> 8) & 15;
		if (v->uv == uv13 ? val != 4 :
		    (val != 13 && !(v == &rails[4] && val == 9))) {
			ret = -ERANGE;
			goto done;
		}
	}
	ret = conn_bits(v->en, BIT(v->shift), on ? BIT(v->shift) : 0);
done:
	mutex_unlock(&lock);
	return ret;
}
static int vcn_enable(struct regulator_dev *r) { return vcn_switch(r, true); }
static int vcn_disable(struct regulator_dev *r) { return vcn_switch(r, false); }
static int vcn_sel(struct regulator_dev *r)
{
	struct vcn *v = rdev_get_drvdata(r);
	int val;

	if (!v->sel)
		return 0;
	mutex_lock(&lock);
	val = rd(v->sel);
	mutex_unlock(&lock);
	return val < 0 ? val : (val >> 8) & 15;
}
static int vcn_set(struct regulator_dev *r, unsigned int s)
{
	struct vcn *v = rdev_get_drvdata(r);
	int ret;

	if (s >= v->n || !v->uv[s])
		return -EINVAL;
	if (!v->sel)
		return 0;
	if ((v->uv == uv13 && s != 4) ||
	    (v->uv == uv33 && s != 13 && !(v == &rails[4] && s == 9)))
		return -ERANGE;
	mutex_lock(&lock);
	ret = conn_bits(v->sel, 0xf00, s << 8);
	mutex_unlock(&lock);
	return ret;
}
static const struct regulator_ops rail_ops = {
	.enable = vcn_enable, .disable = vcn_disable, .is_enabled = vcn_state,
	.get_voltage_sel = vcn_sel, .set_voltage_sel = vcn_set,
	.list_voltage = regulator_list_voltage_table,
};
static int register_vcn(void)
{
	int i;
	for (i = 0; i < ARRAY_SIZE(rails); i++) {
		struct vcn *v = &rails[i];
		struct regulator_config cfg = {.dev=parent, .driver_data=v, .init_data=&v->data};
		struct regulator_dev *r;

		v->desc = (struct regulator_desc) {
			.name=v->name, .id=i, .type=REGULATOR_VOLTAGE, .owner=THIS_MODULE,
			.ops=&rail_ops, .volt_table=v->uv, .n_voltages=v->n, .enable_time=240,
		};
		v->consumer.dev_name = "18002000.consys";
		v->consumer.supply = v->name;
		v->data.consumer_supplies = &v->consumer;
		v->data.num_consumer_supplies = 1;
		v->data.constraints.valid_ops_mask = REGULATOR_CHANGE_STATUS | REGULATOR_CHANGE_VOLTAGE;
		v->data.constraints.min_uV = v->uv==uv13 ? 1300000 : v->uv==uv18 ? 1800000 :
			v == &rails[4] ? 2800000 : 3300000;
		v->data.constraints.max_uV = v->uv==uv33 ? 3300000 : v->data.constraints.min_uV;
		r = devm_regulator_register(parent, &v->desc, &cfg);
		if (IS_ERR(r))
			return PTR_ERR(r);
		pr_info("cannon-rail: %s enabled=%d selector=%d\n", v->name, vcn_state(r), vcn_sel(r));
	}
	return 0;
}

#include "dvfs.inc"
