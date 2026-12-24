/* SPDX-License-Identifier: GPL-2.0-only */
/* MT6360 on Cannon. One explicit request per attachment, no PD or VCONN.
 * All bus operations share state_lock with charging, FLED and SD.
 */
#include <linux/usb/role.h>
#include <linux/reboot.h>

static struct usb_role_switch *otg_sw;
static bool sourcing, stopping;
static unsigned long attach_until, cc_since, check_battery;
static int saved_role, saved_oc, saved_voltage, saved_wdt, selected_cc;
static void otg_poll(struct work_struct *work);
static DECLARE_DELAYED_WORK(otg_work, otg_poll);

static int otg_role(int val)
{
	return transfer_at(0x4e, 0x1a, val) || tcpc_read(0x1a) != val ? -EIO : 0;
}

static bool otg_safe_zero(void)
{
	int p = tcpc_read(0x1e), st = tcpc_read(0x9b), ready = get_reg(0xe0);

	return p == 8 && st >= 0 && (st & BIT(1)) &&
	       ready >= 0 && !(ready & BIT(7));
}

static bool otg_battery_ok(void)
{
	int mv, temp, pct;

	return !fault && !READ_ONCE(thermal_inhibit) &&
	       !sensor(bat, POWER_SUPPLY_PROP_TEMP, &temp) && temp >= 100 && temp < 400 &&
	       !sensor(bat, POWER_SUPPLY_PROP_VOLTAGE_NOW, &mv) && mv >= 3550000 &&
	       !sensor(bat, POWER_SUPPLY_PROP_CAPACITY, &pct) && pct >= 20;
}

/* Retry failed shutdown transactions before releasing the charging guard. */
static int otg_off(void)
{
	int path;

	stopping = true;
	path = get_reg(0x11);
	if (path < 0 || ((path & 1) && fled_write(0x11, path & ~1)))
		return -EIO;
	sourcing = false;
	if (usb_role_switch_set_role(otg_sw, USB_ROLE_DEVICE) ||
	    usb_role_switch_get_role(otg_sw) != USB_ROLE_DEVICE ||
	    otg_role(saved_role) || fled_write(0x1d, saved_wdt) ||
	    fled_write(0x1a, saved_oc) || fled_write(0x15, saved_voltage))
		return -EIO;
	stopping = otg_busy = false;
	selected_cc = 0;
	mod_delayed_work(system_freezable_wq, &tick, 0);
	return 0;
}

static int otg_arm(void)
{
	struct chip_state st;
	int in;

	if (!samples || suspending || !pm_registered || !otg_safe_zero() ||
	    sensor(usb, POWER_SUPPLY_PROP_ONLINE, &in) || in ||
	    sample(&st) || st.id != 0x53 || (st.path & 0x0d) ||
	    (get_reg(0x7e) & 15) || !otg_battery_ok() ||
	    usb_role_switch_get_role(otg_sw) != USB_ROLE_DEVICE)
		return -EBUSY;
	saved_role = tcpc_read(0x1a);
	saved_oc = get_reg(0x1a);
	saved_voltage = get_reg(0x15);
	saved_wdt = st.wdt;
	if (saved_role < 0 || saved_role >= 0x40 || saved_oc < 0 || saved_voltage < 0)
		return -EIO;
	if (st.ctrl & 1) {
		if (change_enable(&st, false))
			return -EIO;
		owned = true;
	}
	otg_busy = true;
	enabled = online = 0;
	status = POWER_SUPPLY_STATUS_DISCHARGING;
	last_tick = 0;
	attach_until = jiffies + 30 * HZ;
	/* Default USB current Rp on both pins. No boost until stable Rd. */
	if (otg_role(0x05)) {
		otg_off();
		return -EIO;
	}
	return 0;
}

static int otg_on(void)
{
	int path = get_reg(0x11);

	if (path < 0 || (path & 0x0d) || (get_reg(0x12) & 1) ||
	    !otg_safe_zero() || !otg_battery_ok() ||
	    usb_role_switch_set_role(otg_sw, USB_ROLE_HOST) ||
	    usb_role_switch_get_role(otg_sw) != USB_ROLE_HOST)
		return -EIO;
	/* 4425 + 23 * 25 mV, original 500 mA OC selector and watchdog. */
	if (fled_write(0x15, (saved_voltage & 3) | (23 << 2)) ||
	    fled_write(0x1a, saved_oc & ~7) ||
	    fled_write(0x1d, saved_wdt | BIT(7)) ||
	    tcpc_read(0x1a) != 5 || tcpc_read(0x1d) != selected_cc ||
	    get_reg(0x11) != path || !otg_safe_zero() ||
	    fled_write(0x11, path | 1))
		return -EIO;
	sourcing = true;
	check_battery = jiffies;
	return 0;
}

static void otg_poll(struct work_struct *work)
{
	int cc, path;

	mutex_lock(&state_lock);
	if (!otg_busy)
		goto out;
	if (bus_open()) {
		stopping = true;
		goto close;
	}
	cc = tcpc_read(0x1d);
	if (stopping || cc < 0 || tcpc_read(0x1a) != 5)
		goto off;
	if (sourcing) {
		path = get_reg(0x11);
		if (cc != selected_cc || path < 0 || !(path & 1) ||
		    usb_role_switch_get_role(otg_sw) != USB_ROLE_HOST)
			goto off;
		if (time_after_eq(jiffies, check_battery)) {
			if (!otg_battery_ok())
				goto off;
			check_battery = jiffies + HZ;
		}
	} else {
		if (time_after_eq(jiffies, attach_until) || !otg_safe_zero() ||
		    (cc != 0 && cc != 2 && cc != 8))
			goto off;
		if (cc != selected_cc) {
			selected_cc = cc;
			cc_since = jiffies;
		} else if (cc && time_after_eq(jiffies, cc_since + msecs_to_jiffies(120)) &&
			   otg_on()) {
			goto off;
		}
	}
	goto close;
off:
	otg_off();
close:
	bus_close();
	if (otg_busy)
		mod_delayed_work(system_highpri_wq, &otg_work, msecs_to_jiffies(25));
out:
	mutex_unlock(&state_lock);
}

static ssize_t otg_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	int n;

	mutex_lock(&state_lock);
	n = sysfs_emit(buf, "%s\n", stopping ? "stopping" : sourcing ? "host" :
		       otg_busy ? "waiting" : "device");
	mutex_unlock(&state_lock);
	return n;
}

static int otg_request(bool on)
{
	int ret = 0;

	mutex_lock(&state_lock);
	if (on != otg_busy) {
		if (!on)
			stopping = true;
		ret = bus_open();
		if (!ret)
			ret = on ? otg_arm() : otg_off();
		bus_close();
		if (otg_busy)
			mod_delayed_work(system_highpri_wq, &otg_work, msecs_to_jiffies(25));
	}
	mutex_unlock(&state_lock);
	return ret;
}

static ssize_t otg_store(struct device *dev, struct device_attribute *attr,
			 const char *buf, size_t count)
{
	bool on;
	int ret = kstrtobool(buf, &on);

	if (!ret)
		ret = otg_request(on);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(otg);

static int otg_shutdown(struct notifier_block *nb, unsigned long event, void *unused)
{
	for (int i = 0; i < 4; i++)
		if (!otg_request(false))
			return NOTIFY_OK;
	pr_err("cannon: cannot confirm OTG shutdown\n");
	return NOTIFY_BAD;
}
static struct notifier_block otg_nb = { .notifier_call = otg_shutdown };

static void start_otg(void)
{
	struct device_node *np = of_find_node_by_path("/usb@11201000");

	if (!np)
		return;
	otg_sw = usb_role_switch_find_by_fwnode(of_fwnode_handle(np));
	of_node_put(np);
	if (!otg_sw)
		return;
	if (!register_reboot_notifier(&otg_nb)) {
		if (!device_create_file(parent, &dev_attr_otg))
			return;
		unregister_reboot_notifier(&otg_nb);
	}
	usb_role_switch_put(otg_sw);
	otg_sw = NULL;
}

static void stop_otg(void)
{
	if (!otg_sw)
		return;
	device_remove_file(parent, &dev_attr_otg);
	unregister_reboot_notifier(&otg_nb);
	otg_shutdown(NULL, 0, NULL);
	cancel_delayed_work_sync(&otg_work);
	usb_role_switch_put(otg_sw);
}
