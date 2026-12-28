/* SPDX-License-Identifier: GPL-2.0-only */
/* Only the serialized V4L2 read path binds these drivers.
 * This releases the CAM power domain and the coherent buffer between reads.
 */
#include "session.h"
static bool bound;
static DEFINE_MUTEX(binding_lock);

int SESSION_FN(bool enable)
{
	int ret = 0;

	mutex_lock(&binding_lock);
	if (enable == bound) {
		ret = -EBUSY;
	} else if (enable) {
		ret = platform_driver_register(&SESSION_DRIVER);
		if (!ret) {
			/* Driver registration alone can succeed after a failed probe.
			 * Never start a stream without its actual supplier. */
			struct device *supplier = driver_find_device(&SESSION_DRIVER.driver,
								     NULL, NULL, device_match_any);

			if (!supplier) {
				platform_driver_unregister(&SESSION_DRIVER);
				ret = -ENODEV;
			} else {
				bound = true;
				put_device(supplier);
			}
		}
	} else {
		platform_driver_unregister(&SESSION_DRIVER);
		bound = false;
	}
	mutex_unlock(&binding_lock);
	return ret;
}
