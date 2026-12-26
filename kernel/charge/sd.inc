/* SPDX-License-Identifier: GPL-2.0-only */
/* MT6360 LDO3 (VMC) and LDO5 (VMCH). Limit the interface to the stock
 * 3 V operating point. Never reprogram a live rail.
 */
static int sd_detect(bool on)
{
	int val = transfer_at(0x64, 0x0c, -1);

	if (val < 0)
		return val;
	return transfer_at(0x64, 0x0c, on ? val | BIT(6) : val & ~BIT(6));
}

int cannon_sd_rail(unsigned int id, int on);
int cannon_sd_rail(unsigned int id, int on)
{
	u8 ctrl = id == 3 ? 0x05 : 0x0b;
	u8 mask = id == 3 ? 0xff : 0x7f;
	u8 sel = id == 3 ? 0xb0 : 0x30;
	int ret, val, v;

	if (!guard)
		return -ENODEV;
	if ((id != 3 && id != 5) || on < -1 || on > 1)
		return -EINVAL;
	mutex_lock(&state_lock);
	ret = bus_open();
	if (ret)
		goto out;
	ret = transfer_at(0x64, ctrl, -1);
	if (ret < 0)
		goto out;
	val = ret;
	ret = transfer_at(0x64, ctrl + 4, -1);
	if (ret < 0)
		goto out;
	v = ret;
	if ((val & BIT(6)) && (v & mask) != sel) {
		ret = -EBUSY;
		goto out;
	}
	if (on < 0 || !!(val & BIT(6)) == on) {
		ret = !!(val & BIT(6));
		if (on >= 0)
			ret = 0;
		goto out;
	}
	if (on && (v & mask) != sel) {
		ret = transfer_at(0x64, ctrl + 4, (v & ~mask) | sel);
		if (ret)
			goto out;
		ret = transfer_at(0x64, ctrl + 4, -1);
		if (ret < 0 || (ret & mask) != sel) {
			ret = ret < 0 ? ret : -EIO;
			goto out;
		}
	}
	ret = transfer_at(0x64, ctrl, on ? val | BIT(6) : val & ~BIT(6));
	if (!ret && id == 5)
		ret = sd_detect(on);
	if (!ret) {
		usleep_range(3000, 3500);
		ret = transfer_at(0x64, ctrl, -1);
		if (ret >= 0)
			ret = (!!(ret & BIT(6)) == on && (!on || (ret & BIT(2)))) ?
				0 : -EIO;
	}
	if (on && ret) {
		transfer_at(0x64, ctrl, val & ~BIT(6));
		if (id == 5)
			sd_detect(false);
	}
out:
	bus_close();
	mutex_unlock(&state_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(cannon_sd_rail);
